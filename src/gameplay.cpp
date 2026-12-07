#include "gameplay.h"
#include "realtime/wake.h"

#include <algorithm>

namespace lite {
bool Gameplay::active() const { return session_ != Session::idle; }
TaskGroup Gameplay::activeGroup() const {
    if(session_==Session::combat)return TaskGroup::combat;
    return session_==Session::idle ? TaskGroup::none : TaskGroup::minigame;
}
bool Gameplay::preciseTiming() const { return session_==Session::rhythm || session_==Session::jenga; }



void Gameplay::releaseAction(GameKeys& keys) {
    if (held_) keys.setTaskKey(held_, false);
    held_ = 0;
    releaseAt_ = 0;
}

unsigned Gameplay::releaseDue(GameKeys& keys,std::uint64_t now) {
    if(!held_) return 0;
    if(now<releaseAt_) return static_cast<unsigned>(releaseAt_-now);
    releaseAction(keys);
    return 0;
}

void Gameplay::setSession(GameKeys& keys, Session next) {
    if (session_ == next) return;
    if (session_ == Session::rhythm) keys.endRhythm();
    if (session_ == Session::combat || session_ == Session::jenga) releaseAction(keys);
    if (session_ == Session::jenga) drop_.reset();
    if (session_ == Session::treasure) boxes_.clear();
    session_ = next;
    keys.setExclusive(active());
}

void Gameplay::reset(GameKeys& keys) {
    setSession(keys, Session::idle);
    rhythm_.reset();
    jenga_ = {};
    drop_.reset();
    combat_.reset();
    treasure_ = {};
    boxes_.clear();
    combatAt_ = minigameAt_ = 0;
}

unsigned Gameplay::applyDrop(ScreenReader& screen,GameKeys& keys,std::uint64_t now) {
    if (drop_ && now>=drop_->atMs) {
        if (!held_ && screen.stillCurrent() && jengaDropValid(jenga_,now) && keys.setTaskKey('F',true)) {
            const auto sentAt=realtime::nowMs();
            jengaDropPosted(jenga_,sentAt);
            held_='F'; releaseAt_=sentAt+40;
        } else jengaDropCancelled(jenga_);
        drop_.reset();
    }
    return drop_ && drop_->atMs>now ? static_cast<unsigned>(std::min<std::uint64_t>(8,drop_->atMs-now)) : 8u;
}

unsigned Gameplay::applyNotes(ScreenReader& screen,GameKeys& keys,RhythmTick tick) {
    setSession(keys,tick.active ? Session::rhythm : Session::idle);
    if(tick.active && (!screen.stillCurrent() || !keys.syncRhythm(tick.keys,rhythm_.lastFrameMs()))) {
        rhythm_.reset();
        setSession(keys,Session::idle);
        return 100;
    }
    return tick.nextMs;
}

unsigned Gameplay::pendingFrame(ScreenReader& screen,GameKeys& keys,const TaskOptions& options,std::uint64_t now) {
    const auto release=releaseDue(keys,now);
    unsigned delay=25;
    if(session_==Session::rhythm) delay=std::min(10u,applyNotes(screen,keys,rhythm_.pendingFrame(now,options.minigames.inputDelayMs)));
    if(session_==Session::jenga) {
        if(auto offer=pollJengaDrop(jenga_,now)) drop_=offer;
        delay=applyDrop(screen,keys,now);
    }
    return release ? std::min(delay,release) : delay;
}

std::vector<ScreenshotBox> Gameplay::screenshotBoxes() const {
    std::vector<ScreenshotBox> result;
    if(session_==Session::treasure) {
        for(auto area:treasure_.debug.bands) result.push_back({area,"treasure_band",0,{255,55,55,255}});
        if(treasure_.debug.key) result.push_back({*treasure_.debug.key,"treasure_key",0,{45,120,255,255}});
        if(treasure_.debug.target) result.push_back({*treasure_.debug.target,"treasure_target",0,{40,220,100,255}});
    }
    return result;
}

GameplayStep Gameplay::step(HWND owner, ScreenReader& screen, GameKeys& keys, const TaskSwitches& tasks,
                            const TaskOptions& options, combat::CharacterLibrary* library, std::uint64_t now,
                            bool rhythmOnly, bool extraCombatSignal) {
    GameplayStep result;
    releaseDue(keys,now);
    if(rhythmOnly && session_!=Session::idle && session_!=Session::rhythm) reset(keys);
    if (!rhythmOnly && tasks.combat && library && (session_ == Session::idle || session_ == Session::combat) && now >= combatAt_) {
        const auto tick = combat_.step(screen, now, *library, screen.clientHeight() < 1080, extraCombatSignal);
        combatAt_ = realtime::nowMs() + tick.nextMs;
        if (tick.error) result.error = tick.error;
        setSession(keys, tick.active ? Session::combat : Session::idle);
        if (tick.releaseAttack && held_ == VK_LBUTTON) releaseAction(keys);
        if (tick.action) {
            const auto vk = static_cast<WORD>(tick.action->vk);
            const bool sent = !held_ && screen.stillCurrent() && keys.setTaskKey(vk, true);
            combat_.acknowledge(sent);
            if (sent) {
                held_ = vk;
                releaseAt_ = realtime::nowMs() + tick.action->holdMs;
                if (!tick.action->holdMs) releaseAction(keys);
            }
        }
    }
    const auto& games = options.minigames;
    const bool minigameEnabled = tasks.minigame && (games.jenga || games.rhythm || games.treasure);
    if (minigameEnabled && session_ != Session::combat && now >= minigameAt_) {
        unsigned delay = 100;
        if (!rhythmOnly && games.jenga && (session_ == Session::idle || session_ == Session::jenga)) {
            const bool wasActive=jenga_.active();
            if (auto offer=jengaStep(screen,jenga_,now,games.jengaOptions)) drop_=offer;
            if (wasActive && !jenga_.active()) screen.releasePixels();
            setSession(keys,jenga_.active() ? Session::jenga : Session::idle);
            if (jenga_.active()) {
                delay=applyDrop(screen,keys,realtime::nowMs());
            }
        }
        if (games.rhythm && (session_ == Session::idle || session_ == Session::rhythm)) {
            PhysicalReader raw(screen);
            const auto tick = rhythm_.step(raw, now, games.inputDelayMs,screen.clientWidth(),screen.clientHeight());
            delay=applyNotes(screen,keys,tick);
        }
        if (!rhythmOnly && games.treasure && (session_ == Session::idle || session_ == Session::treasure)) {
            const auto& settings = games.treasureOptions;
            result.click = treasureStep(screen, treasure_, now, settings);
            result.treasureEvent = treasure_.event;
            if (treasure_.event == TreasureEvent::calibrated) result.calibratedBands = &treasure_.calibrated;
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
        minigameAt_ = realtime::nowMs() + delay;
    }
    const auto end = realtime::nowMs();
    std::uint64_t due = end + 250;
    if (!rhythmOnly && tasks.combat && (session_ == Session::idle || session_ == Session::combat)) due = std::min(due, combatAt_);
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
