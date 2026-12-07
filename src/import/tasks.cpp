#include "detail.h"
#include "settings_merge.h"
#include "../unit_interval.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <locale.h>

namespace lite::upstream {
namespace {
const wchar_t* const collectionKeys[]{L"拾取", L"挖矿", L"砍树"};
bool enabled(const Value* v) {
    return v && v->type == Type::boolean && v->scalar == L"true";
}
bool boolean(const Value* v) {
    return v && v->type == Type::boolean;
}
Value collection(Input& input) {
    auto result = input.task(L"AutoPickupTask");
    if (result.type != Type::object ||
        (result.at(L"_enabled") && std::all_of(std::begin(collectionKeys), std::end(collectionKeys),
                                               [&](auto key) { return result.at(key); })))
        return result;
    const bool hasNew = std::any_of(std::begin(collectionKeys), std::end(collectionKeys), [&](auto key) {
        return result.at(key) || result.at(std::wstring(key) + L"黑名单");
    });
    std::map<std::wstring, bool> old;
    if (!hasNew && boolean(result.at(L"_enabled")))
        old[L"拾取"] = enabled(result.at(L"_enabled"));
    for (auto [file, key] : {std::pair{L"AutoMiningTask", L"挖矿"}, {L"AutoLoggingTask", L"砍树"}}) {
        const auto previous = input.task(file);
        if (boolean(previous.at(L"_enabled")))
            old[key] = enabled(previous.at(L"_enabled"));
    }
    if (!old.empty()) {
        for (auto key : collectionKeys) {
            auto it = old.find(key);
            result.members.try_emplace(
                key, Value::boolean(it != old.end() ? it->second : hasNew && key == collectionKeys[0]));
        }
        if (!hasNew || !result.at(L"_enabled"))
            result.members[L"_enabled"] =
                Value::boolean(std::any_of(std::begin(collectionKeys), std::end(collectionKeys),
                                           [&](auto key) { return enabled(result.at(key)); }));
    }
    return result;
}
Value minigames(Input& input) {
    auto target = input.task(L"AutoMinigameTask");
    if (target.type != Type::object)
        return target;
    struct Legacy {
        const wchar_t* prefix;
        OptionId game;
        std::vector<OptionId> options;
    };
    const Legacy games[]{
        {L"AutoJenga", OptionId::Jenga, {OptionId::JengaLead, OptionId::JengaFall, OptionId::JengaDrift}},
        {L"AutoRhythm", OptionId::Rhythm, {OptionId::InputDelay}},
        {L"TreasureUnlock",
         OptionId::Treasure,
         {OptionId::TreasureStable, OptionId::TreasureTolerance, OptionId::TreasureCalibration,
          OptionId::TreasureDisappear, OptionId::TreasureDisappearTimeout, OptionId::TreasurePresence,
          OptionId::TreasureCompletion, OptionId::TreasureRetries, OptionId::TreasureKeyTimeout,
          OptionId::TreasureRunTimeout, OptionId::TreasureInterval, OptionId::TreasureDebug}}};
    for (const auto& game : games) {
        auto key = optionSpec(game.game)->label;
        if (target.at(key) && std::all_of(game.options.begin(), game.options.end(),
                                          [&](auto id) { return target.at(optionSpec(id)->label); }))
            continue;
        const std::wstring prefix(game.prefix);
        auto old = input.task(prefix + L"Task");
        if (old.type != Type::object)
            continue;
        if (!old.at(L"_enabled")) {
            const auto trigger = input.task(prefix + L"TriggerTask");
            if (trigger.at(L"_enabled"))
                for (const auto& item : trigger.members)
                    old.members[item.first] = item.second;
        }
        if (!old.members.empty()) {
            target.members.try_emplace(key, Value::boolean(enabled(old.at(L"_enabled"))));
            for (auto id : game.options) {
                auto label = optionSpec(id)->label;
                if (const auto* v = old.at(label))
                    target.members.try_emplace(label, *v);
            }
        }
    }
    if (std::any_of(std::begin(games), std::end(games),
                    [&](const auto& g) { return target.at(optionSpec(g.game)->label); })) {
        bool any = false;
        for (const auto& g : games) {
            auto entry = target.members.try_emplace(optionSpec(g.game)->label, Value::boolean(false));
            any |= enabled(&entry.first->second);
        }
        target.members.try_emplace(L"_enabled", Value::boolean(any));
    }
    return target;
}
int choice(OptionId id, const std::wstring& raw) {
    if (id == OptionId::TeleportPoint) return waypoints::indexOf(raw);
    if (id == OptionId::StartStopKey && raw == L"None")
        return 0;
    if (id == OptionId::DebugPage) {
        constexpr const wchar_t* names[]{L"page_main",
                                         L"page_menu",
                                         L"page_home",
                                         L"page_home_building",
                                         L"page_home_building_crafting_table",
                                         L"page_home_building_pot",
                                         L"page_home_restaurant",
                                         L"page_commission",
                                         L"page_commission_daily_material",
                                         L"page_commission_daily_boss",
                                         L"page_commission_daily_equipment",
                                         L"page_mail",
                                         L"page_shop",
                                         L"page_active",
                                         L"page_big_month_card",
                                         L"page_login",
                                         L"page_home_order"};
        for (size_t i = 0; i < std::size(names); ++i)
            if (raw == names[i])
                return static_cast<int>(i) + 1;
        return -1;
    }
    for (const auto& c : optionChoices(id))
        if (raw == c.label)
            return c.value;
    return -1;
}
bool importValue(MissingSettings& settings, const OptionSpec& spec, const Value& v) {
    if (spec.editor == EditorKind::text)
        return v.type == Type::string && settings.values.setText(spec.id, v.scalar);
    if (spec.editor == EditorKind::choice)
        return v.type == Type::string && settings.values.set(spec.id, choice(spec.id, v.scalar));
    if (spec.isToggle())
        return boolean(&v) && settings.values.set(spec.id, enabled(&v));
    const bool sprint = spec.id == OptionId::SprintCharacters || spec.id == OptionId::SprintInterval ||
                        spec.id == OptionId::SwitchInterval || spec.id == OptionId::SprintAfterSwitch;
    if (sprint && (v.type != Type::number || v.scalar.find_first_of(L".eE") != v.scalar.npos))
        return settings.values.set(spec.id, TaskOptions{}.get(spec.id));
    if (v.type != Type::number)
        return false;
    if (spec.id == OptionId::TreasurePresence) {
        const auto threshold = unit_interval::parse(v.scalar);
        if (!threshold) return false;
        settings.values.minigames.treasureOptions.presenceThreshold = *threshold;
        return true;
    }
    auto numericLocale = _create_locale(LC_NUMERIC, "C");
    if (!numericLocale)
        return false;
    wchar_t* end{};
    double value = _wcstod_l(v.scalar.c_str(), &end, numericLocale);
    _free_locale(numericLocale);
    if (end != v.scalar.data() + v.scalar.size() || !std::isfinite(value))
        return false;
    const bool fractionalSeconds = spec.divisor == 1000 ||
                                   std::wstring_view(spec.label).find(L"(秒)") != std::wstring_view::npos;
    const int scale = fractionalSeconds ? 1000 : 1;
    value *= scale;
    if (sprint)
        value = std::clamp(value, double(spec.min), double(spec.max));
    if (!std::isfinite(value) || value < spec.min || value > spec.max ||
        (scale == 1 && value != std::floor(value)))
        return false;
    return settings.values.set(spec.id, static_cast<int>(std::round(value)));
}
} // namespace

bool collectTasks(Input& input, Value& daily) {
    MissingSettings imported;
    auto taskSwitch = [&](const wchar_t* name, const Value& task) {
        if (const auto* v = task.at(L"_enabled")) {
            if (boolean(v))
                imported.tasks[name] = enabled(v);
            else
                ++input.plan.skipped;
        }
    };
    auto options = [&](const Value& object, const auto& specs, int first = 0, int last = INT_MAX) {
        for (const auto& spec : specs) {
            if (static_cast<int>(spec.id) < first || static_cast<int>(spec.id) > last ||
                spec.editor == EditorKind::command || spec.id == OptionId::CollectNameFilter)
                continue;
            if (const auto* v = object.at(spec.label)) {
                if (importValue(imported, spec, *v))
                    imported.options.push_back(spec.id);
                else
                    ++input.plan.skipped;
            }
        }
    };
    taskSwitch(L"Dialogs", input.task(L"SkipDialogTask"));
    taskSwitch(L"Combat", input.task(L"AutoCombatTask"));
    const auto star = input.task(L"StarLinkAssistTask");
    taskSwitch(L"StarLink", star);
    options(star, starOptionSpecs);
    auto sprint = input.task(L"AutoSprintTask");
    if (const auto* old = sprint.at(L"冲刺间隔 (ms)"))
        sprint.members.try_emplace(optionSpec(OptionId::SprintInterval)->label, *old);
    taskSwitch(L"Sprint", sprint);
    options(sprint, sprintOptionSpecs);
    auto pickups = collection(input);
    taskSwitch(L"Pickup", pickups);
    auto count = imported.options.size();
    options(pickups, collectionOptionSpecs);
    if (imported.options.size() != count || imported.tasks.count(L"Pickup")) {
        // Upstream always checks the built-in interaction blacklist when pickup is selected.
        imported.values.set(OptionId::CollectNameFilter, 1);
        imported.options.push_back(OptionId::CollectNameFilter);
    }
    auto games = minigames(input);
    options(games, minigameOptionSpecs);
    taskSwitch(L"Minigame", games);
    daily = input.task(L"DailyTask");
    options(daily, dailyOptionSpecs);
    options(input.task(L"CommissionDailyTask"), commissionOptionSpecs);
    options(input.task(L"ClaimDailyTask"), claimOptionSpecs);
    options(input.task(L"HomeOrderTask"), orderOptionSpecs);
    options(input.task(L"TestTeleportTask"), diagnosticSpecs, int(OptionId::TeleportPoint), int(OptionId::TeleportPoint));
    options(input.task(L"TestScreenshotTask"), diagnosticSpecs, int(OptionId::DebugShotDelay),
            int(OptionId::DebugShotDelay));
    options(input.task(L"TestInteractionTask"), diagnosticSpecs, int(OptionId::DebugMethod),
            int(OptionId::DebugMethod));
    options(input.task(L"TestTreasureBandTask"), diagnosticSpecs, int(OptionId::DebugV),
            int(OptionId::DebugBandInterval));
    options(input.task(L"TestUINavigateTask"), diagnosticSpecs, int(OptionId::DebugPage),
            int(OptionId::DebugSettle));
    // Only settings that have a native counterpart are read. Device paths,
    // launcher actions and notification transports are never imported.
    const auto basic = input.task(L"Basic Options");
    const std::pair<const wchar_t*, OptionId> general[]{
        {L"Auto Start Game When App Starts", OptionId::AutoStartGame},
        {L"Exit App when Game Exits", OptionId::ExitWhenGameExits},
        {L"Mute Game while in Background", OptionId::MuteWhenBackground},
        {L"Launch with DX11", OptionId::LaunchDX11},
        {L"Start/Stop", OptionId::StartStopKey},
        {L"Trigger Interval", OptionId::TriggerInterval},
        {L"Enable Blur", OptionId::UidBlur},
        {L"Blur Algorithm", OptionId::UidAlgorithm},
        {L"Blur Interval", OptionId::UidInterval}};
    for (auto [key, id] : general)
        if (const auto* value = basic.at(key)) {
            if (importValue(imported, *optionSpec(id), *value))
                imported.options.push_back(id);
            else
                ++input.plan.skipped;
        }
    if (!input.plan.error.empty())
        return false;
    if (imported.tasks.empty() && imported.options.empty())
        return true;
    Change change;
    change.relative = L"settings.ini";
    if (!readBytes(input.plan.destination / change.relative, change.before))
        return false;
    std::vector<unsigned char> bytes;
    if (change.before)
        bytes.assign(change.before->begin(), change.before->end());
    if (!mergeSettings(bytes, imported, change.after, input.plan.settings, input.plan.kept))
        return false;
    if (input.plan.settings)
        input.plan.changes.push_back(std::move(change));
    return true;
}
} // namespace lite::upstream
