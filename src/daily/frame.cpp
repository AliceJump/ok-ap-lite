#include "frame.h"
#include "device/login_image.h"
#include <algorithm>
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
