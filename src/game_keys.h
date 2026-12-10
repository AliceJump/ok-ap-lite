#pragma once

#include "task_options.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>
#include <cstdint>
#include "key_mapping.h"
#include "realtime/rhythm_guard.h"

namespace lite {
inline constexpr UINT_PTR kSprintTimer = 0x4151;
inline constexpr UINT kForceCombatKey = WM_APP + 108;

// Timing shared by pickup and sprint. All callbacks run on the host's UI
// thread. The injectable port lets the tests advance time without sending keys.
class KeyPort {
public:
    virtual bool allowed() const = 0;
    virtual bool keyDown(int vk) const = 0;
    virtual bool emitKey(WORD vk, bool down) = 0;
    virtual void releaseKey(WORD vk) = 0;
protected:
    ~KeyPort() = default;
};

class KeySequence {
public:
    // bit 1 = left, bit 2 = right. True only suppresses a Shift event already
    // balanced by our temporary release in the game.
    bool shift(KeyPort& port, unsigned bit, bool down, std::uint64_t now);
    bool pickup(KeyPort& port, std::uint64_t now);
    void advance(KeyPort& port, std::uint64_t now);
    void clear(KeyPort& port);
    void setSprintOptions(SprintOptions options);
    void ignoreHeld(unsigned mask) { held_ = mask; }
    bool sprinting() const { return acquired_ && held_; }
    bool inSprintGap() const { return sprinting() && !pulseKey_ && (balanced_ & held_) == held_; }
    std::uint64_t nextDue() const;
private:
    void cancelSprint(KeyPort& port);
    std::uint64_t sprintDue() const;
    SprintOptions options_;
    unsigned held_{}, balanced_{}, slot_{};
    bool acquired_{};
    WORD pulseKey_{};
    std::uint64_t takeoverAt_{}, sprintAt_{}, switchAt_{}, pulseUpAt_{}, fUpAt_{};
};

class GameKeys final : private KeyPort {
public:
    GameKeys() = default;
    ~GameKeys() { detach(); }
    GameKeys(const GameKeys&) = delete;
    GameKeys& operator=(const GameKeys&) = delete;

    // game must already have passed isGameWindow. A failed sprint hook
    // leaves the validated game available for pickup.
    bool bind(HWND timerOwner, HWND game, bool sprintEnabled, bool forceCombatOnKey = false);
    void setKeyMapping(KeyMapping* mapping) { mapping_ = mapping; }
    void setSprintOptions(SprintOptions options);
    // Visual tasks own only keys they successfully pressed on the attached game.
    bool setTaskKey(WORD vk, bool down);
    bool syncRhythm(unsigned notes, std::uint64_t frameTime);
    void endRhythm() { rhythmGuard_.stop(); }
    void setExclusive(bool active, bool allowForceCombatHook = false);
    bool pickup();
    bool sprinting() const { return sequence_.sprinting(); }
    bool inSprintGap() const { return sequence_.inSprintGap(); }
    void onTimer();
    void detach();

private:
    static LRESULT CALLBACK keyboardEvent(int code, WPARAM message, LPARAM data);
    bool matchesTarget() const;
    bool canTargetInput() const;
    bool allowed() const override;
    bool keyDown(int vk) const override;
    bool emitKey(WORD vk, bool down) override;
    void releaseKey(WORD vk) override;
    bool sendKey(WORD vk, bool down, bool sprintPulse);
    bool installSprintHook();
    void removeSprintHook();
    bool schedule();
    WORD resolveKey(WORD vk) const;

    HWND owner_{}, game_{};
    DWORD pid_{}, thread_{};
    HHOOK hook_{};
    KeyMapping* mapping_{&globalKeyMapping()};
    KeySequence sequence_{};
    realtime::RhythmGuard rhythmGuard_;
    std::uint64_t armedAt_{};
    std::array<WORD, 256> ownedScans_{};
    std::array<WORD, 256> ownedTargetVks_{};
    std::array<unsigned char, 256> ownedExtended_{};
    std::array<bool, 3> mouseDown_{};
    std::array<POINT, 3> mousePoint_{};
    bool exclusive_{}, sprintWanted_{}, forceCombatWanted_{}, allowForceCombatHook_{};
};
} // namespace lite
