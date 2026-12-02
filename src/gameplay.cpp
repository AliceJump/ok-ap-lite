#include "gameplay.h"

#include <algorithm>

namespace lite {
bool Gameplay::active() const { return session_ != Session::idle; }

bool Gameplay::setNotes(GameKeys& keys, unsigned notes) {
    for (unsigned bit : {1u, 2u}) {
        if ((notes_ & bit) && !(notes & bit)) {
            keys.setTaskKey(bit == 1 ? 'A' : 'D', false);
            notes_ &= ~bit;
        }
    }
    for (unsigned bit : {1u, 2u}) {
        if (!(notes_ & bit) && (notes & bit)) {
            if (!keys.setTaskKey(bit == 1 ? 'A' : 'D', true)) return false;
            notes_ |= bit;
        }
    }
    return true;
}

void Gameplay::releaseAction(GameKeys& keys) {
    if (held_) keys.setTaskKey(held_, false);
    held_ = 0;
    releaseAt_ = 0;
}

void Gameplay::setSession(GameKeys& keys, Session next) {
    if (session_ == next) return;
    if (session_ == Session::rhythm) setNotes(keys, 0);
    if (session_ == Session::combat) releaseAction(keys);
    if (session_ == Session::treasure) boxes_.clear();
    session_ = next;
    keys.setExclusive(active());
}

void Gameplay::reset(GameKeys& keys) {
    setSession(keys, Session::idle);
    rhythm_.reset();
    combat_.reset();
    treasure_ = {};
    boxes_.clear();
    combatAt_ = minigameAt_ = 0;
}

GameplayStep Gameplay::step(HWND owner, ScreenReader& screen, GameKeys& keys, const TaskSwitches& tasks,
                            const TaskOptions& options, combat::CharacterLibrary* library, std::uint64_t now) {
    GameplayStep result;
    if (held_ && now >= releaseAt_) releaseAction(keys);
    if (tasks.combat && library && (session_ == Session::idle || session_ == Session::combat) && now >= combatAt_) {
        const auto tick = combat_.step(screen, now, *library, screen.clientHeight() < 1080);
        combatAt_ = GetTickCount64() + tick.nextMs;
        setSession(keys, tick.active ? Session::combat : Session::idle);
        if (tick.releaseAttack && held_ == VK_LBUTTON) releaseAction(keys);
        if (tick.action) {
            const auto vk = static_cast<WORD>(tick.action->vk);
            const bool sent = !held_ && screen.stillCurrent() && keys.setTaskKey(vk, true);
            combat_.acknowledge(sent);
            if (sent) {
                held_ = vk;
                releaseAt_ = GetTickCount64() + tick.action->holdMs;
                if (!tick.action->holdMs) releaseAction(keys);
            }
        }
    }
    const auto& games = options.minigames;
    const bool minigameEnabled = tasks.minigame && (games.rhythm || games.treasure);
    if (minigameEnabled && session_ != Session::combat && now >= minigameAt_) {
        unsigned delay = 100;
        if (games.rhythm && session_ != Session::treasure) {
            const auto tick = rhythm_.step(screen, now, games.inputDelayMs);
            setSession(keys, tick.active ? Session::rhythm : Session::idle);
            if (tick.active) {
                delay = tick.nextMs;
                if (!screen.stillCurrent() || !setNotes(keys, tick.keys)) {
                    rhythm_.reset();
                    setSession(keys, Session::idle);
                }
            }
        }
        if (games.treasure && session_ != Session::rhythm) {
            TreasureOptions settings;
            settings.drawDebug = games.treasureDebug;
            result.click = treasureStep(screen, treasure_, now, settings);
            setSession(keys, treasure_.active() ? Session::treasure : Session::idle);
            if (treasure_.active()) {
                delay = settings.intervalMs;
                if (settings.drawDebug) {
                    std::vector<DebugBox> boxes;
                    for (auto rect : treasure_.debug.bands) boxes.push_back({rect, RGB(245,55,55)});
                    if (treasure_.debug.key) boxes.push_back({*treasure_.debug.key, RGB(45,120,255)});
                    if (treasure_.debug.target) boxes.push_back({*treasure_.debug.target, RGB(40,220,100)});
                    boxes_.show(owner, screen, boxes);
                } else boxes_.clear();
            }
        }
        minigameAt_ = GetTickCount64() + delay;
    }
    const auto end = GetTickCount64();
    std::uint64_t due = end + 250;
    if (tasks.combat && session_ != Session::treasure && session_ != Session::rhythm) due = std::min(due, combatAt_);
    if (minigameEnabled && session_ != Session::combat) due = std::min(due, minigameAt_);
    if (releaseAt_) due = std::min(due, releaseAt_);
    result.nextMs = static_cast<unsigned>(due > end ? due - end : 1);
    result.exclusive = active();
    return result;
}

void Gameplay::clickPosted(std::uint64_t now) {
    if (session_ == Session::treasure) treasureClickPosted(treasure_, now);
}
} // namespace lite
