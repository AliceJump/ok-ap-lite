#pragma once
#include <array>
#include <cstddef>

namespace lite {

enum class OptionId : int {
    Green = 301, Yellow, Red, RequireArc, MinArea, HitFrames,
    CooldownMs, HoldMs, AfterMs, ClickLog, DebugBoxes
};

struct OptionSpec {
    OptionId id;
    const wchar_t* label;
    int min, max;
    const wchar_t* key;
    const wchar_t* description{};
    constexpr bool visibleInMenu() const { return label[0] != L'_'; }
};

inline constexpr OptionSpec starOptionSpecs[] = {
    {OptionId::Green, L"检测绿色", 0, 1, L"Green", L"识别绿色的高概率可射击提示。三种颜色全关时，会检测全部颜色。"},
    {OptionId::Yellow, L"检测黄色", 0, 1, L"Yellow", L"识别金黄色的中等概率可射击提示。三种颜色全关时，会检测全部颜色。"},
    {OptionId::Red, L"检测红色", 0, 1, L"Red", L"识别橙红色的低概率可射击提示。三种颜色全关时，会检测全部颜色。"},
    {OptionId::RequireArc, L"要求环形", 0, 1, L"RequireArc", L"只识别圆环或弧形的彩色光效。关闭后仍优先识别光圈，也可匹配实心色块。"},
    {OptionId::MinArea, L"_最小面积", 20, 15744, L"MinArea"},
    {OptionId::HitFrames, L"_连续命中帧数", 1, 9999, L"HitFrames"},
    {OptionId::CooldownMs, L"_点击冷却(秒)", 0, 600000, L"CooldownMs"},
    {OptionId::HoldMs, L"_按下时长(秒)", 0, 600000, L"HoldMs"},
    {OptionId::AfterMs, L"_点击后等待(秒)", 0, 600000, L"AfterMs"},
    {OptionId::ClickLog, L"记录点击日志", 0, 1, L"ClickLog", L"每次星结点击成功后，将时间、目标颜色、形状和坐标写入 star-link.log。"},
    {OptionId::DebugBoxes, L"画调试框", 0, 1, L"DebugBoxes", L"在星结界面用蓝框标出检测范围，用绿框标出识别到的目标。"},
};

// Use the same underscore rule as ok-script's task form. The INI key and
// millisecond representation stay independent of the original task labels.
constexpr std::size_t visibleOptionCount() {
    std::size_t count = 0;
    for (const auto& spec : starOptionSpecs) if (spec.visibleInMenu()) ++count;
    return count;
}
inline constexpr auto visibleStarOptions = [] {
    std::array<OptionId, visibleOptionCount()> result{};
    std::size_t index = 0;
    for (const auto& spec : starOptionSpecs)
        if (spec.visibleInMenu()) result[index++] = spec.id;
    return result;
}();

inline constexpr const OptionSpec* optionSpec(OptionId id) {
    for (const auto& spec : starOptionSpecs)
        if (spec.id == id) return &spec;
    return nullptr;
}

struct StarOptions {
    bool green = true, yellow = true, red = true, requireArc = true;
    int minArea = 60, hitFrames = 1, cooldownMs = 350, holdMs = 10, afterMs = 0;
    bool clickLog = false, debugBoxes = false;

    int get(OptionId id) const;
    bool set(OptionId id, int value);
};

struct TaskSwitches {
    bool dialogs{}, star{}, pickup{}, sprint{};
    constexpr bool visual() const { return dialogs || star || pickup; }
    constexpr bool any() const { return visual() || sprint; }
};

} // namespace lite
