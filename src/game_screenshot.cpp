#include "game_screenshot.h"
#include "local_files.h"
#include "native_png.h"
#include "daily/json.h"
#include <algorithm>
#include <cmath>
#include <limits>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace lite {
namespace {
namespace fs = std::filesystem;
using daily::json::Value;
Value number(long long n) {
    Value v;
    v.type = Value::Type::number;
    v.scalar = std::to_wstring(n);
    return v;
}
Value confidence(double val) {
    const int n = static_cast<int>(std::lround(std::clamp(std::isfinite(val) ? val : 0., 0., 1.) * 100000));
    auto v = number(n / 100000);
    if (n % 100000)
        v.scalar += L"." + std::to_wstring(100000 + n % 100000).substr(1);
    return v;
}
std::wstring label(const std::string& feature) {
    static constexpr const char* ids[]{"account_switch",
                                       "active_check",
                                       "active_daily_check",
                                       "active_daily_claim_task",
                                       "active_daily_exclamation_mark",
                                       "active_weekly_check",
                                       "active_weekly_claim_task",
                                       "active_weekly_exclamation_mark",
                                       "auto_combat_check",
                                       "auto_combat_setting",
                                       "big_month_card_button_claim_all",
                                       "big_month_card_check",
                                       "big_month_card_levelup_popup",
                                       "big_month_card_reward_check",
                                       "big_month_card_task_check",
                                       "char_button",
                                       "claim_popup",
                                       "close_button",
                                       "combat_button_return",
                                       "commission_button_start_commission",
                                       "commission_check",
                                       "commission_daily_boss_check",
                                       "commission_daily_equipment_check",
                                       "commission_daily_material_check",
                                       "confirm_button",
                                       "confirm_button_2",
                                       "confirm_button_3",
                                       "dialog_remember_check",
                                       "dialog_remember_uncheck",
                                       "food_little_bobo",
                                       "home_building_check",
                                       "home_building_claim",
                                       "home_building_crafting_table",
                                       "home_building_pot",
                                       "home_claim_cross",
                                       "home_kibo_manage",
                                       "home_levelup_popup",
                                       "home_ranch_claim",
                                       "home_restaurant_check",
                                       "interact_collect",
                                       "interact_collect_key",
                                       "interact_logging",
                                       "interact_mining",
                                       "login_in",
                                       "login_out",
                                       "mail_button_claim_all",
                                       "mail_claimed_popup",
                                       "menu_backpack",
                                       "pot_category_all_activated",
                                       "shop_check",
                                       "shop_click_1_check",
                                       "shop_click_2_check",
                                       "shop_limited_tab_icon",
                                       "skip_confirm",
                                       "skip_dialog",
                                       "star_link_icon",
                                       "treasure_icon",
                                       "treasure_key_icon",
                                       "tutorial_arrow_right",
                                       "tutorial_close",
                                       "ocr",
                                       "region",
                                       "point",
                                       "target", "treasure_roi", "treasure_band", "rej_area", "rej_too_wide",
                                       "rej_too_short", "rej_not_vertical", "rej_on_edge", "menu_more"};
    for (auto s : ids)
        if (feature == s)
            return files::fromUtf8(feature);
    return L"region"; // diagnostics may contain raw OCR / account text
}
std::string sidecar(std::wstring_view file, const std::vector<ScreenshotBox>& boxes, int width, int height) {
    auto root = Value::object(), array = Value::array();
    root.members[L"format"] = number(1);
    root.members[L"image"] = Value::text(std::wstring(file));
    for (const auto& source : boxes) {
        auto r = source.rect;
        if (r.w <= 0 || r.h <= 0 || r.x < 0 || r.y < 0 || r.w > width - r.x || r.h > height - r.y)
            continue;
        auto box = Value::object();
        const auto name = label(source.feature);
        box.members[L"name"] = Value::text(name);
        box.members[L"x"] = number(r.x);
        box.members[L"y"] = number(r.y);
        box.members[L"width"] = number(r.w);
        box.members[L"height"] = number(r.h);
        const double c = std::clamp(std::isfinite(source.confidence) ? source.confidence : 0., 0., 1.);
        box.members[L"confidence"] = confidence(c);
        box.members[L"text"] =
            Value::text(c > 0 ? name + L"_" + std::to_wstring(static_cast<int>(std::nearbyint(c * 100))) : name);
        auto rgba = Value::array();
        for (int channel : source.color)
            rgba.values.push_back(number(std::clamp(channel, 0, 255)));
        box.members[L"color"] = std::move(rgba);
        array.values.push_back(std::move(box));
    }
    root.members[L"boxes"] = std::move(array);
    return files::utf8(daily::json::stringify(root));
}
} // namespace
std::vector<ScreenshotBox> physicalScreenshotBoxes(const std::vector<ScreenshotBox>& reference, int width, int height) {
    std::vector<ScreenshotBox> result;
    for (const auto& source : reference) {
        const Rect r=source.rect;
        if (r.x<0 || r.y<0 || r.w<=0 || r.h<=0 || std::int64_t(r.x)+r.w>1920 || std::int64_t(r.y)+r.h>1080)
            continue;
        auto scale=[](int value,int extent,int base) {return static_cast<int>((std::int64_t(value)*extent+base/2)/base);};
        const int x=scale(r.x,width,1920), y=scale(r.y,height,1080);
        auto box=source;
        box.rect={x,y,scale(r.x+r.w,width,1920)-x,scale(r.y+r.h,height,1080)-y};
        if (box.rect.w>0 && box.rect.h>0)result.push_back(std::move(box));
    }
    return result;
}

Rect screenshotUidMask(int width, int height) {
    const int w = static_cast<int>((.1553 - .0849) * width), h = static_cast<int>((.9972 - .9750) * height);
    return {static_cast<int>(.0849 * width), height - h, w, h};
}
std::array<Rect,3> screenshotPrivacyMasks(int w,int h,bool loginScreen) {
    return {screenshotUidMask(w,h),loginScreen?Rect{w/5,h/8,3*w/5,3*h/4}:Rect{},
            loginScreen?Rect{0,0,w/3,h/6}:Rect{}};
}
bool saveGamePng(const fs::path& path, const Image& frame, bool loginScreen,
                 const std::vector<ScreenshotBox>& boxes) {
    const int w = frame.rect.w, h = frame.rect.h;
    if (!frame || path.filename().empty() || frame.rect.x || frame.rect.y || w <= 0 || h <= 0 ||
        frame.stride < w || static_cast<size_t>(w) > std::numeric_limits<size_t>::max() / sizeof(unsigned) / h)
        return false;
    std::error_code ec;
    if (!path.parent_path().empty())
        fs::create_directories(path.parent_path(), ec);
    if (ec || fs::exists(path, ec) || ec)
        return false;
    auto base = path.stem().wstring();
    const std::wstring suffix = L"_original";
    if (base.size() >= suffix.size() && base.compare(base.size() - suffix.size(), suffix.size(), suffix) == 0)
        base.resize(base.size() - suffix.size());
    auto meta = path.parent_path() / (base + L"_boxes.json");
    if (!boxes.empty() && (fs::exists(meta, ec) || ec))
        return false;
    std::vector<unsigned> rgb(size_t(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            rgb[size_t(y) * w + x] = frame.pixels[size_t(y) * frame.stride + x] | 0xff000000u;
    auto mask = [&](Rect r) {
        for (int y = r.y; y < r.y + r.h; ++y)
            std::fill_n(rgb.data() + size_t(y) * w + r.x, r.w, 0xff000000u);
    };
    for(auto area:screenshotPrivacyMasks(w,h,loginScreen))mask(area);
    const auto key = files::uniqueId();
    if (key.empty())
        return false;
    const auto pngTmp = path.parent_path() / (key + ".png.tmp"),
               metaTmp = path.parent_path() / (key + ".json.tmp");
    NativePng png;
    bool written = png.write(pngTmp, rgb.data(), w, h, w);
    if (written && !boxes.empty())
        written = files::write(metaTmp, sidecar(path.filename().wstring(), boxes, w, h), false);
    bool installed = written && MoveFileExW(pngTmp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH);
    if (installed && !boxes.empty() && !MoveFileExW(metaTmp.c_str(), meta.c_str(), MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(path.c_str());
        installed = false;
    }
    fs::remove(pngTmp, ec);
    fs::remove(metaTmp, ec);
    return installed;
}
} // namespace lite
