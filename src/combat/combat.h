#pragma once
#include "characters.h"
#include <memory>

namespace lite::combat {
struct Action {
    int vk{};          // Win32 virtual key, including VK_LBUTTON for current-position attack
    unsigned holdMs{}; // host schedules matching release even if combat subsequently stops
};
struct CombatStep {
    bool active{};
    bool releaseAttack{}; // cancel an outstanding mouse hold before dispatching action
    unsigned nextMs{250};
    std::optional<Action> action; // at most one attack/key per captured frame
    const wchar_t* error{};
};
struct Observations {
    TeamHud team;
    bool battle{};
    BossHud boss;
    std::array<bool, 3> ready{}; // R, E, Q
    Marks marks{};
    std::optional<Fan> fan;
};
class Combat {
  public:
    Combat();
    ~Combat();
    Combat(const Combat&) = delete;
    Combat& operator=(const Combat&) = delete;
    CombatStep step(Reader& reader, std::uint64_t now, CharacterLibrary& library, bool smallClient = false,
                    bool extraBattleSignal = false);
    // Also drives deterministic simulation. On entry supply the recognized slots.
    CombatStep advance(const Observations& frame, std::uint64_t now, const std::array<Character, 3>& identities);
    void acknowledge(bool sent); // immediately after an emitted action
    void reset();                // host also releases any pending input upon disable, detach or foreground loss
    bool active() const;
    const Marks& marks() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite::combat
