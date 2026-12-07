#pragma once

#include "combat/combat.h"
#include "debug_boxes.h"
#include "game_keys.h"
#include "game_screenshot.h"
#include "rhythm.h"
#include "jenga/jenga.h"
#include "treasure.h"

namespace lite {
struct GameplayStep {
    bool exclusive{};
    std::optional<Point> click;
    unsigned nextMs = 250;
    TreasureEvent treasureEvent{};
    const std::vector<Rect>* calibratedBands{};
    const wchar_t* error{};
};

class Gameplay {
public:
    GameplayStep step(HWND owner, ScreenReader& screen, GameKeys& keys, const TaskSwitches& tasks,
                      const TaskOptions& options, combat::CharacterLibrary* library, std::uint64_t now,
                      bool rhythmOnly = false, bool extraCombatSignal = false);
    void clickPosted(std::uint64_t now);
    void reset(GameKeys& keys);
    bool active() const;
    TaskGroup activeGroup() const;
    unsigned releaseDue(GameKeys& keys, std::uint64_t now);
    unsigned pendingFrame(ScreenReader& screen, GameKeys& keys, const TaskOptions& options, std::uint64_t now);
    std::vector<ScreenshotBox> screenshotBoxes() const;
    bool preciseTiming() const;
private:
    enum class Session { idle, combat, jenga, rhythm, treasure };
    Session session_ = Session::idle;
    void setSession(GameKeys& keys, Session next);
    void releaseAction(GameKeys& keys);
    unsigned applyDrop(ScreenReader& screen,GameKeys& keys,std::uint64_t now);
    unsigned applyNotes(ScreenReader& screen,GameKeys& keys,RhythmTick tick);
    RhythmSession rhythm_;
    JengaState jenga_;
    std::optional<JengaDrop> drop_;
    TreasureState treasure_;
    combat::Combat combat_;
    DebugBoxes boxes_;
    std::uint64_t combatAt_{}, minigameAt_{}, releaseAt_{};
    WORD held_{};
};
} // namespace lite
