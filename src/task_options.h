#pragma once
#include <array>
#include <cstddef>

namespace lite {

enum class OptionId : int {
    Green = 301, Yellow, Red, RequireArc, MinArea, HitFrames,
    CooldownMs, HoldMs, AfterMs,
    SprintCharacters = 320, SprintInterval, SwitchInterval,
    Rhythm = 330, InputDelay, Treasure, TreasureDebug, CharacterLibrary = 345
};

enum class TaskGroup { none, starLink, sprint, minigame, combat };

struct OptionSpec {
    OptionId id;
    const wchar_t* label;
    int min, max;
    const wchar_t* key;
    const wchar_t* description{};
    int step = 1;
    constexpr bool visibleInMenu() const { return label[0] != L'_'; }
    constexpr bool isToggle() const { return min == 0 && max == 1; }
};

inline constexpr OptionSpec starOptionSpecs[] = {
    {OptionId::Green, L"检测绿色", 0, 1, L"Green", L"识别绿色的高概率可射击提示。三种颜色全关时，会检测全部颜色。"},
    {OptionId::Yellow, L"检测黄色", 0, 1, L"Yellow", L"识别金黄色的中等概率可射击提示。三种颜色全关时，会检测全部颜色。"},
    {OptionId::Red, L"检测红色", 0, 1, L"Red", L"识别橙红色的低概率可射击提示。三种颜色全关时，会检测全部颜色。"},
    {OptionId::RequireArc, L"_要求环形", 0, 1, L"RequireArc"},
    {OptionId::MinArea, L"_最小面积", 20, 15744, L"MinArea"},
    {OptionId::HitFrames, L"_连续命中帧数", 1, 9999, L"HitFrames"},
    {OptionId::CooldownMs, L"_点击冷却(秒)", 0, 600000, L"CooldownMs"},
    {OptionId::HoldMs, L"_按下时长(秒)", 0, 600000, L"HoldMs"},
    {OptionId::AfterMs, L"_点击后等待(秒)", 0, 600000, L"AfterMs"},
};

inline constexpr OptionSpec sprintOptionSpecs[] = {
    {OptionId::SprintCharacters, L"快速奔跑角色数量", 1, 3, L"CharacterCount", L"1 人时只冲刺，2–3 人时按队伍顺序切人冲刺。"},
    {OptionId::SprintInterval, L"Shift 连按间隔 (ms)", 50, 10000, L"SprintIntervalMs", L"连续两次冲刺按键的目标间隔（毫秒）。", 10},
    {OptionId::SwitchInterval, L"切换角色间隔 (ms)", 300, 10000, L"SwitchIntervalMs", L"连续两次切换角色的目标间隔（毫秒），单人时不生效。", 10},
};

inline constexpr OptionSpec minigameOptionSpecs[] = {
    {OptionId::Rhythm, L"音游", 0, 1, L"Rhythm", L"识别音游轨道，按蓝、红、紫色音符自动敲击或长按 A、D。"},
    {OptionId::InputDelay, L"输入延迟 (ms)", 0, 150, L"InputDelayMs", L"提前发送音游按键，补偿从采集画面到游戏收到输入的延迟。"},
    {OptionId::Treasure, L"宝箱开锁", 0, 1, L"Treasure", L"检测到开锁界面时，在钥匙对准亮色条带时点击。"},
    {OptionId::TreasureDebug, L"画调试框", 0, 1, L"TreasureDebug", L"在开锁界面标出钥匙和目标条带。"},
};

inline constexpr OptionSpec characterLibraryRow{OptionId::CharacterLibrary, L"角色管理", 0, 0, L"",
    L"采集队伍头像，为识别到的角色绑定战斗策略。"};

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
    if (id == OptionId::CharacterLibrary) return &characterLibraryRow;
    for (const auto& spec : starOptionSpecs)
        if (spec.id == id) return &spec;
    for (const auto& spec : sprintOptionSpecs)
        if (spec.id == id) return &spec;
    for (const auto& spec : minigameOptionSpecs)
        if (spec.id == id) return &spec;
    return nullptr;
}

struct StarOptions {
    bool green = true, yellow = true, red = true, requireArc = true;
    int minArea = 60, hitFrames = 1, cooldownMs = 350, holdMs = 10, afterMs = 0;

    int get(OptionId id) const;
    bool set(OptionId id, int value);
};

struct SprintOptions {
    int characterCount = 2;
    int sprintIntervalMs = 150;
    int switchIntervalMs = 1000;
};

struct MinigameOptions {
    bool rhythm{}, treasure{}, treasureDebug = true;
    int inputDelayMs = 50;
};

struct TaskOptions {
    StarOptions star;
    SprintOptions sprint;
    MinigameOptions minigames;

    int get(OptionId id) const;
    bool set(OptionId id, int value);
};

// Computed only for menus. Hidden tuning values stay available in the INI,
// and dependent controls follow the selected gameplay switch.
struct OptionList {
    std::array<OptionId, 12> ids{};
    std::size_t count{};
    const OptionId* begin() const { return ids.data(); }
    const OptionId* end() const { return begin() + count; }
    OptionId operator[](std::size_t i) const { return ids[i]; }
    bool contains(OptionId id) const {
        for (auto value : *this) if (value == id) return true;
        return false;
    }
    bool operator==(const OptionList& other) const { return count == other.count && ids == other.ids; }
};

inline OptionList optionsFor(TaskGroup group, const TaskOptions& options) {
    OptionList list;
    auto append = [&](OptionId id) { list.ids[list.count++] = id; };
    if (group == TaskGroup::combat) append(OptionId::CharacterLibrary);
    else if (group == TaskGroup::starLink) {
        for (auto id : visibleStarOptions) append(id);
    } else if (group == TaskGroup::sprint) {
        for (const auto& spec : sprintOptionSpecs) append(spec.id);
    } else if (group == TaskGroup::minigame) {
        for (const auto& spec : minigameOptionSpecs) {
            if (spec.id == OptionId::InputDelay && !options.minigames.rhythm) continue;
            if (spec.id == OptionId::TreasureDebug && !options.minigames.treasure) continue;
            append(spec.id);
        }
    }
    return list;
}

struct TaskSwitches {
    bool dialogs{}, star{}, pickup{}, sprint{}, minigame{}, combat{};
    constexpr bool visual() const { return dialogs || star || pickup || minigame || combat; }
    constexpr bool any() const { return visual() || sprint; }
};

} // namespace lite
