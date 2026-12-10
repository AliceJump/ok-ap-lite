#pragma once
#include "characters.h"
#include "flash.h"
#include <memory>

namespace lite::combat {
struct Action {
    int vk{};          // Win32 virtual key, including VK_LBUTTON/VK_RBUTTON/VK_MBUTTON
    unsigned holdMs{}; // host schedules matching release even if combat subsequently stops
};
struct CombatStep {
    bool active{};
    bool releaseAttack{}; // cancel an outstanding mouse hold before dispatching action
    unsigned nextMs{250};
    std::optional<Action> action; // at most one attack/key per captured frame
    const wchar_t* error{};
};
enum class LurukaHeavyMode { none, half, full };
struct CombatConfig {
    BattleEvidenceOptions enter{};
    BattleEvidenceOptions exit{0.55, 0.70, true};
    bool trackTimers = true;
    bool cathbelleC1 = false;
    unsigned cathbelleUltAxeDelayMs = 350;
    LurukaHeavyMode lurukaHeavyMode = LurukaHeavyMode::none;
    bool lurukaSkipActiveShred = false;
    bool flashDefense = false;
    int flashSampleHz = 60;
    int flashDodgeVk = 0xA0; // VK_LSHIFT
    int flashParryVk = 0x02; // VK_RBUTTON
};
struct Observations {
    TeamHud team;
    bool battle{};
    BossHud boss;
    std::array<bool, 3> ready{}; // R, E, Q
    Marks marks{};
    std::optional<Fan> fan;
    std::optional<int> rubyAmmo;
    FlashColor flash{FlashColor::none};
};
class Combat {
  public:
    Combat();
    ~Combat();
    Combat(const Combat&) = delete;
    Combat& operator=(const Combat&) = delete;
    CombatStep step(Reader& reader, std::uint64_t now, CharacterLibrary& library, bool smallClient = false,
                    bool extraBattleSignal = false, const CombatConfig& config = {});
    // Also drives deterministic simulation. On entry supply the recognized slots.
    CombatStep advance(const Observations& frame, std::uint64_t now, const std::array<Character, 3>& identities,
                       const CombatConfig& config = {});
    void acknowledge(bool sent); // immediately after an emitted action
    void reset();                // host also releases any pending input upon disable, detach or foreground loss
    bool active() const;
    const Marks& marks() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite::combat
