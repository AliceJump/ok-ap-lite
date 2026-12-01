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
    constexpr bool visibleInMenu() const { return label[0] != L'_'; }
};

inline constexpr OptionSpec starOptionSpecs[] = {
    {OptionId::Green, L"检测绿色", 0, 1, L"Green"},
    {OptionId::Yellow, L"检测黄色", 0, 1, L"Yellow"},
    {OptionId::Red, L"检测红色", 0, 1, L"Red"},
    {OptionId::RequireArc, L"要求环形", 0, 1, L"RequireArc"},
    {OptionId::MinArea, L"_最小面积", 20, 15744, L"MinArea"},
    {OptionId::HitFrames, L"_连续命中帧数", 1, 9999, L"HitFrames"},
    {OptionId::CooldownMs, L"_点击冷却(秒)", 0, 600000, L"CooldownMs"},
    {OptionId::HoldMs, L"_按下时长(秒)", 0, 600000, L"HoldMs"},
    {OptionId::AfterMs, L"_点击后等待(秒)", 0, 600000, L"AfterMs"},
    {OptionId::ClickLog, L"记录点击日志", 0, 1, L"ClickLog"},
    {OptionId::DebugBoxes, L"画调试框", 0, 1, L"DebugBoxes"},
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

} // namespace lite
