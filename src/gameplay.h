#pragma once

#include "combat/combat.h"
#include "debug_boxes.h"
#include "game_keys.h"
#include "rhythm.h"
#include "treasure.h"

namespace lite {
struct GameplayStep {
    bool exclusive{};
    std::optional<Point> click;
    unsigned nextMs = 250;
};

class Gameplay {
public:
    GameplayStep step(HWND owner, ScreenReader& screen, GameKeys& keys, const TaskSwitches& tasks,
                      const TaskOptions& options, combat::CharacterLibrary* library, std::uint64_t now);
    void clickPosted(std::uint64_t now);
    void reset(GameKeys& keys);
    bool active() const;
private:
    enum class Session { idle, combat, rhythm, treasure };
    Session session_ = Session::idle;
    void setSession(GameKeys& keys, Session next);
    bool setNotes(GameKeys& keys, unsigned notes);
    void releaseAction(GameKeys& keys);
    RhythmSession rhythm_;
    TreasureState treasure_;
    combat::Combat combat_;
    DebugBoxes boxes_;
    std::uint64_t combatAt_{}, minigameAt_{}, releaseAt_{};
    WORD held_{};
    unsigned notes_{};
};
} // namespace lite
