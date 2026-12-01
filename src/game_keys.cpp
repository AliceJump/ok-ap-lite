#include "game_keys.h"

#include <algorithm>

namespace lite {
namespace {
constexpr unsigned left = 1, right = 2;
constexpr unsigned holdMs = 500, intervalMs = 150, gapMs = 35, pickupHoldMs = 20;
GameKeys* listener{};

unsigned shiftBit(DWORD vk, DWORD scan) {
    if (vk == VK_LSHIFT) return left;
    if (vk == VK_RSHIFT) return right;
    if (vk == VK_SHIFT) return scan == 0x36 ? right : left;
    return 0;
}

WORD vkFor(unsigned bit) { return bit == left ? VK_LSHIFT : VK_RSHIFT; }

bool sendScan(WORD scan, bool down) {
    if (!scan) return false;
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wScan = scan;
    input.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
    input.ki.dwExtraInfo = reinterpret_cast<ULONG_PTR>(&listener);
    return SendInput(1, &input, sizeof(input)) == 1;
}
} // namespace

std::uint64_t KeySequence::nextDue() const {
    if (!fUpAt_) return sprintAt_;
    return sprintAt_ ? std::min(fUpAt_, sprintAt_) : fUpAt_;
}

bool KeySequence::shift(KeyPort& port, unsigned bit, bool down, std::uint64_t now) {
    const bool wasHeld = (held_ & bit) != 0;
    const bool first = !held_;
    if (down) held_ |= bit;
    else held_ &= ~bit;
    if (!port.allowed()) {
        sprintAt_ = 0;
        released_ = 0;
        gap_ = false;
        return false;
    }
    // Only the first physical transition arms this gesture. A held key
    // inherited on attachment, auto-repeat and synthetic Shift do not arm it.
    if (down && first && !wasHeld) sprintAt_ = now + holdMs;
    const bool balanced = (released_ & bit) != 0;
    if (!down) released_ &= ~bit;
    if (!held_) {
        sprintAt_ = 0;
        released_ = 0;
        gap_ = false;
    }
    return balanced;
}

bool KeySequence::pickup(KeyPort& port, std::uint64_t now) {
    // A sprint gap is the only time a physical Shift hold can coexist with
    // pickup. Both sides must already be logically up, as observed by Windows.
    if (fUpAt_ || (held_ && !inSprintGap()) || !port.allowed() || port.keyDown(VK_SHIFT) || port.keyDown('F'))
        return false;
    if (!port.emitKey('F', true)) return false;
    fUpAt_ = now + pickupHoldMs;
    return true;
}

void KeySequence::advance(KeyPort& port, std::uint64_t now) {
    if (fUpAt_ && now >= fUpAt_) {
        fUpAt_ = 0;
        port.releasePickup();
    }
    if (!sprintAt_ || now < sprintAt_) return;
    if (!held_ || !port.allowed()) {
        sprintAt_ = 0;
        released_ = 0;
        gap_ = false;
        return;
    }
    if (gap_) {
        // Even a pickup in the last millisecond of the gap gets a complete
        // F down/up before restoring Shift; never synthesize a Shift+F chord.
        if (fUpAt_) { sprintAt_ = fUpAt_; return; }
        // A physical release during the gap clears this bit in the hook.
        // Only restore sides the user is STILL holding, to the verified game.
        for (unsigned bit : {left, right}) {
            if ((released_ & held_ & bit) && !port.emitKey(vkFor(bit), true)) {
                sprintAt_ = 0;
                released_ = 0;
                gap_ = false;
                return;
            }
        }
        released_ = 0;
        gap_ = false;
        sprintAt_ = now + intervalMs - gapMs;
        return;
    }
    // Unity can poll the key once per rendered frame. The 35 ms up interval
    // makes the following new down edge visible even at around 30 FPS.
    for (unsigned bit : {left, right}) {
        if ((held_ & bit) && port.emitKey(vkFor(bit), false)) released_ |= bit;
    }
    gap_ = released_ != 0;
    sprintAt_ = gap_ ? now + gapMs : 0;
}

void KeySequence::clear(KeyPort& port) {
    if (fUpAt_) port.releasePickup();
    held_ = released_ = 0;
    sprintAt_ = fUpAt_ = 0;
    gap_ = false;
}

bool GameKeys::matchesTarget() const {
    if (!game_ || GetForegroundWindow() != game_ || IsIconic(game_) || !IsWindowVisible(game_)) return false;
    DWORD pid{};
    return GetWindowThreadProcessId(game_, &pid) == thread_ && pid == pid_;
}

bool GameKeys::keyDown(int vk) const {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool GameKeys::allowed() const {
    if (!matchesTarget() || keyDown(VK_CONTROL) || keyDown(VK_MENU) || keyDown(VK_LWIN) || keyDown(VK_RWIN))
        return false;
    GUITHREADINFO info{};
    info.cbSize = sizeof(info);
    return GetGUIThreadInfo(thread_, &info) && !info.hwndCaret && (!info.hwndFocus || info.hwndFocus == game_) &&
        !(info.flags & (GUI_INMENUMODE | GUI_INMOVESIZE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE));
}

bool GameKeys::emitKey(WORD vk, bool down) {
    if (!allowed()) return false;
    const WORD scan = vk == VK_LSHIFT ? 0x2a : vk == VK_RSHIFT ? 0x36 :
        static_cast<WORD>(MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, GetKeyboardLayout(thread_)));
    if (GetForegroundWindow() != game_ || !sendScan(scan, down)) return false;
    if (vk == 'F' && down) pickupScan_ = scan;
    return true;
}

void GameKeys::releasePickup() {
    if (!pickupScan_) return;
    // Only a successful injected F down owns a release. Clear the system
    // state even on cancellation; also balance the old window's queue when
    // it lost foreground between down and up.
    const WORD scan = pickupScan_;
    pickupScan_ = 0;
    HWND foreground = GetForegroundWindow();
    const bool sent = sendScan(scan, false);
    DWORD pid{};
    if (game_ && (!sent || foreground != game_) && GetWindowThreadProcessId(game_, &pid) == thread_ && pid == pid_) {
        const LPARAM flags = static_cast<LPARAM>(0xc0000001u | (static_cast<DWORD>(scan) << 16));
        PostMessageW(game_, WM_KEYUP, 'F', flags);
    }
}

bool GameKeys::bind(HWND timerOwner, HWND game, bool sprintEnabled) {
    if (timerOwner != owner_ || game != game_ || sprintEnabled != (hook_ != nullptr)) {
        detach();
        owner_ = timerOwner;
        game_ = game;
        thread_ = game ? GetWindowThreadProcessId(game, &pid_) : 0;
    }
    if (!owner_ || !thread_ || !matchesTarget()) { detach(); return false; }
    if (!sprintEnabled || hook_) return true;
    if (listener && listener != this) return false;
    hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardEvent, GetModuleHandleW(nullptr), 0);
    if (!hook_) return false;
    listener = this;
    sequence_.ignoreHeld((keyDown(VK_LSHIFT) ? left : 0) | (keyDown(VK_RSHIFT) ? right : 0));
    return true;
}

bool GameKeys::pickup() {
    return sequence_.pickup(*this, GetTickCount64()) && schedule();
}

bool GameKeys::schedule() {
    const auto due = sequence_.nextDue();
    if (due == armedAt_) return true;
    if (!due) {
        if (owner_) KillTimer(owner_, kSprintTimer);
        armedAt_ = 0;
        return true;
    }
    const auto now = GetTickCount64();
    if (owner_ && SetTimer(owner_, kSprintTimer, static_cast<UINT>(due > now ? due - now : 1), nullptr)) {
        armedAt_ = due;
        return true;
    }
    sequence_.clear(*this);
    if (owner_) KillTimer(owner_, kSprintTimer);
    armedAt_ = 0;
    return false;
}

void GameKeys::onTimer() {
    if (!armedAt_) return;
    KillTimer(owner_, kSprintTimer);
    armedAt_ = 0;
    sequence_.advance(*this, GetTickCount64());
    schedule();
}

LRESULT CALLBACK GameKeys::keyboardEvent(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && listener) {
        const auto& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        const unsigned bit = shiftBit(event.vkCode, event.scanCode);
        const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        if (bit && event.flags & (LLKHF_INJECTED | LLKHF_LOWER_IL_INJECTED)) {
            // A physical release or a focus switch may precede delivery of
            // our queued restoration. Drop that now-obsolete down edge.
            if (down && event.dwExtraInfo == reinterpret_cast<ULONG_PTR>(&listener) &&
                (!listener->sequence_.holding(bit) || !listener->allowed())) return 1;
        } else if (bit && (down || message == WM_KEYUP || message == WM_SYSKEYUP)) {
            auto& self = *listener;
            const bool suppress = self.sequence_.shift(self, bit, down, GetTickCount64());
            self.schedule();
            if (suppress) return 1;
        }
    }
    return CallNextHookEx(nullptr, code, message, data);
}

void GameKeys::detach() {
    sequence_.clear(*this);
    if (hook_) UnhookWindowsHookEx(hook_);
    if (listener == this) listener = nullptr;
    if (owner_ && armedAt_) KillTimer(owner_, kSprintTimer);
    hook_ = nullptr;
    owner_ = game_ = nullptr;
    thread_ = pid_ = 0;
    armedAt_ = 0;
}
} // namespace lite
