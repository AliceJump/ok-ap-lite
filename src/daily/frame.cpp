#include "frame.h"
#include "device/login_image.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace lite::daily {
bool NativeFrame::maskSnapshotLogin(const Image& image) { return device::maskLoginPanel(image); }

Image NativeFrame::read(Rect area) {
    if (!image_ || area.w <= 0 || area.h <= 0) return {};
    const int left=std::max(image_.rect.x,area.x), top=std::max(image_.rect.y,area.y);
    const int right=std::min(image_.rect.x+image_.rect.w,area.x+area.w);
    const int bottom=std::min(image_.rect.y+image_.rect.h,area.y+area.h);
    if (left>=right || top>=bottom) return {};
    return {image_.pixels+(top-image_.rect.y)*image_.stride+left-image_.rect.x,
            image_.stride,{left,top,right-left,bottom-top}};
}

std::optional<Rect> NativeFrame::geometry(const char* feature) {
    const auto fn=module_.symbol<int(*)(const char*,Rect*)>("okap_daily_geometry");
    Rect out{};
    if (fn && fn(feature,&out)) return out;
    return {};
}

std::optional<Rect> NativeFrame::find(const char* feature,Rect area,Filter filter,double threshold) {
    if(feature && std::strcmp(feature,"account_switch")==0 && !area.w && !area.h &&
       filter==Filter::color && threshold==.8)return device::findAccountSwitch(*this);
    if (!area.w && !area.h) {
        const auto box=geometry(feature);
        if (!box) return {};
        area={box->x-4,box->y-2,box->w+8,box->h+4};
    }
    const auto region=read(area);
    const auto fn=module_.symbol<int(*)(const char*,const Image*,int,double,Rect*)>("okap_daily_match");
    Rect out{};
    if (region && fn && fn(feature,&region,static_cast<int>(filter),threshold,&out)) return out;
    return {};
}

std::vector<TextHit> NativeFrame::ocr(Rect area) {
    return readText(area,false);
}
std::vector<TextHit> NativeFrame::ocrExact(Rect area) {
    return readText(area,true);
}
std::vector<TextHit> NativeFrame::ocrEnlarged(Rect area) {
    const auto region = read(area);
    if (!region || region.rect.w <= 0 || region.rect.h <= 0) return {};
    const int sw = region.rect.w, sh = region.rect.h;
    const int dw = sw * 2, dh = sh * 2;
    std::vector<std::uint32_t> scaled(static_cast<std::size_t>(dw) * dh);
    auto ch = [](std::uint32_t p, int s) { return static_cast<int>((p >> s) & 255u); };
    for (int y = 0; y < dh; ++y) {
        const double sy = (y + 0.5) * 0.5 - 0.5;
        const int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, sh - 1);
        const int y1 = std::min(sh - 1, y0 + 1);
        const double wy = std::clamp(sy - y0, 0.0, 1.0);
        for (int x = 0; x < dw; ++x) {
            const double sx = (x + 0.5) * 0.5 - 0.5;
            const int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, sw - 1);
            const int x1 = std::min(sw - 1, x0 + 1);
            const double wx = std::clamp(sx - x0, 0.0, 1.0);
            const auto p00 = region.pixels[static_cast<std::size_t>(y0) * region.stride + x0];
            const auto p10 = region.pixels[static_cast<std::size_t>(y0) * region.stride + x1];
            const auto p01 = region.pixels[static_cast<std::size_t>(y1) * region.stride + x0];
            const auto p11 = region.pixels[static_cast<std::size_t>(y1) * region.stride + x1];
            auto lerp = [&](int shift) -> std::uint32_t {
                const double top = ch(p00, shift) * (1.0 - wx) + ch(p10, shift) * wx;
                const double bot = ch(p01, shift) * (1.0 - wx) + ch(p11, shift) * wx;
                return static_cast<std::uint32_t>(std::clamp(static_cast<int>(std::lround(top * (1.0 - wy) + bot * wy)), 0, 255));
            };
            scaled[static_cast<std::size_t>(y) * dw + x] = 0xff000000u | (lerp(16) << 16) | (lerp(8) << 8) | lerp(0);
        }
    }
    const Image enlarged{scaled.data(), dw, {region.rect.x, region.rect.y, dw, dh}};
    auto result = ocr_.read(enlarged, language_);
    if (result.status == OcrStatus::pending) throw OcrPending{};
    if (result.status == OcrStatus::unavailable) throw OcrUnavailable{};
    std::vector<TextHit> hits;
    hits.reserve(result.lines.size());
    for (auto& line : result.lines) {
        const Rect b{region.rect.x + (line.box.x - region.rect.x) / 2,
                     region.rect.y + (line.box.y - region.rect.y) / 2,
                     std::max(1, line.box.w / 2),
                     std::max(1, line.box.h / 2)};
        hits.push_back({std::move(line.text), line.confidence, b});
    }
    return hits;
}
std::vector<TextHit> NativeFrame::readText(Rect area,bool exact) {
    const auto region=read(area);
    if (!region) return {};
    if (exact && (region.rect.x!=area.x || region.rect.y!=area.y ||
                  region.rect.w!=area.w || region.rect.h!=area.h)) return {};
    auto result=exact ? ocr_.readExact(region,language_) : ocr_.read(region,language_);
    if (result.status==OcrStatus::pending) throw OcrPending{};
    if (result.status==OcrStatus::unavailable) throw OcrUnavailable{};
    std::vector<TextHit> hits;
    for (auto& line : result.lines) hits.push_back({std::move(line.text),line.confidence,line.box});
    return hits;
}

bool NativeFrame::loading() {
    const Image band=read({0,927,1920,44});
    const auto fn=module_.symbol<int(*)(const Image*)>("okap_daily_loading");
    return fn && band && fn(&band);
}
} // namespace lite::daily
