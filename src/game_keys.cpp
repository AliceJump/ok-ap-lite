#include "game_keys.h"

#include <algorithm>

namespace lite {
namespace {
constexpr unsigned left = 1, right = 2;
constexpr unsigned holdMs = 500, keyHoldMs = 20;
GameKeys* listener{};
char sprintMarker;

unsigned shiftBit(DWORD vk, DWORD scan) {
    if (vk == VK_LSHIFT) return left;
    if (vk == VK_RSHIFT) return right;
    if (vk == VK_SHIFT) return scan == 0x36 ? right : left;
    return 0;
}

WORD vkFor(unsigned bit) { return bit == left ? VK_LSHIFT : VK_RSHIFT; }

bool sendScan(WORD scan, bool down, bool extended = false, ULONG_PTR marker = 0) {
    if (!scan) return false;
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wScan = scan;
    input.ki.dwFlags = KEYEVENTF_SCANCODE | (extended ? KEYEVENTF_EXTENDEDKEY : 0u) | (down ? 0u : KEYEVENTF_KEYUP);
    input.ki.dwExtraInfo = marker;
    return SendInput(1, &input, sizeof(input)) == 1;
}

int mouseButtonSlot(WORD vk) {
    if (vk == VK_LBUTTON) return 0;
    if (vk == VK_RBUTTON) return 1;
    if (vk == VK_MBUTTON) return 2;
    return -1;
}
} // namespace

void KeySequence::setSprintOptions(SprintOptions options) {
    options_.characterCount = std::clamp(options.characterCount, 1, 3);
    options_.sprintIntervalMs = std::clamp(options.sprintIntervalMs, 50, 10000);
    options_.switchIntervalMs = std::clamp(options.switchIntervalMs, 300, 10000);
    options_.afterSwitchDelayMs = std::clamp(options.afterSwitchDelayMs, 50, 2000);
}

std::uint64_t KeySequence::sprintDue() const {
    if (!acquired_) return takeoverAt_;
    if (pulseKey_) return pulseUpAt_;
    return options_.characterCount == 1 ? sprintAt_ : std::min(sprintAt_, switchAt_);
}

std::uint64_t KeySequence::nextDue() const {
    const auto due = sprintDue();
    if (!fUpAt_) return due;
    // Finish an outstanding pickup before another key pulse.
    return acquired_ && !pulseKey_ ? fUpAt_ : (due ? std::min(fUpAt_, due) : fUpAt_);
}

void KeySequence::cancelSprint(KeyPort& port) {
    if (pulseKey_) port.releaseKey(pulseKey_);
    pulseKey_ = 0;
    acquired_ = false;
    balanced_ = slot_ = 0;
    takeoverAt_ = sprintAt_ = switchAt_ = pulseUpAt_ = 0;
}

bool KeySequence::shift(KeyPort& port, unsigned bit, bool down, std::uint64_t now) {
    const bool first = !held_;
    if (down) held_ |= bit;
    else held_ &= ~bit;
    if (!port.allowed()) {
        cancelSprint(port);
        return false;
    }
    const bool suppress = acquired_ && (down || (balanced_ & bit));
    if (acquired_ && down) balanced_ |= bit;
    if (!down) balanced_ &= ~bit;
    if (down && first) takeoverAt_ = now + holdMs;
    if (!held_) cancelSprint(port);
    return suppress;
}

bool KeySequence::pickup(KeyPort& port, std::uint64_t now) {
    if (fUpAt_ || (held_ && !inSprintGap()) || !port.allowed() || port.keyDown(VK_SHIFT) || port.keyDown('F'))
        return false;
    if (!port.emitKey('F', true)) return false;
    fUpAt_ = now + keyHoldMs;
    return true;
}

void KeySequence::advance(KeyPort& port, std::uint64_t now) {
    if (fUpAt_ && now >= fUpAt_) {
        fUpAt_ = 0;
        port.releaseKey('F');
    }
    if (pulseKey_ && now >= pulseUpAt_) {
        port.releaseKey(pulseKey_);
        pulseKey_ = 0;
        pulseUpAt_ = 0;
    }
    if (!held_ || !port.allowed()) { cancelSprint(port); return; }
    if (!acquired_) {
        if (!takeoverAt_ || now < takeoverAt_) return;
        // The original physical down reached the game. Balance it once before
        // owning subsequent edges, including a second Shift pressed mid-hold.
        for (unsigned bit : {left, right}) {
            if (!(held_ & bit)) continue;
            if (!port.emitKey(vkFor(bit), false)) { cancelSprint(port); return; }
            balanced_ |= bit;
        }
        acquired_ = true;
        takeoverAt_ = 0;
        sprintAt_ = switchAt_ = now;
    }
    if (pulseKey_ || fUpAt_ || now < sprintDue()) return;
    WORD key = VK_LSHIFT;
    if (options_.characterCount > 1 && switchAt_ <= sprintAt_) {
        slot_ %= static_cast<unsigned>(options_.characterCount);
        key = static_cast<WORD>('1' + slot_++);
        switchAt_ = now + options_.switchIntervalMs;
        sprintAt_ = now + options_.afterSwitchDelayMs;
    } else {
        // Keep the next role change spaced from a late sprint. Never replay
        // a backlog of actions after a busy frame.
        if (options_.characterCount > 1) switchAt_ += now - sprintAt_;
        sprintAt_ = now + options_.sprintIntervalMs;
    }
    if (!port.emitKey(key, true)) { cancelSprint(port); return; }
    pulseKey_ = key;
    pulseUpAt_ = now + keyHoldMs;
}

void KeySequence::clear(KeyPort& port) {
    if (fUpAt_) port.releaseKey('F');
    fUpAt_ = 0;
    held_ = 0;
    cancelSprint(port);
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
    return !exclusive_ && canTargetInput();
}

bool GameKeys::canTargetInput() const {
    if (!matchesTarget() || keyDown(VK_CONTROL) || keyDown(VK_MENU) || keyDown(VK_LWIN) || keyDown(VK_RWIN))
        return false;
    GUITHREADINFO info{};
    info.cbSize = sizeof(info);
    return GetGUIThreadInfo(thread_, &info) && !info.hwndCaret && (!info.hwndFocus || info.hwndFocus == game_) &&
        !(info.flags & (GUI_INMENUMODE | GUI_INMOVESIZE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE));
}

WORD GameKeys::resolveKey(WORD vk) const {
    return mapping_ ? mapping_->resolveVk(vk) : vk;
}

bool GameKeys::sendKey(WORD vk, bool down, bool sprintPulse) {
    if (!vk || vk >= ownedScans_.size() || !canTargetInput()) return false;
    if (down && ownedScans_[vk]) return true;
    const WORD target = resolveKey(vk);
    bool extended = false;
    const WORD scan = scanCodeForVk(target, GetKeyboardLayout(thread_), extended);
    const ULONG_PTR marker = sprintPulse ? reinterpret_cast<ULONG_PTR>(&sprintMarker) : 0;
    if (GetForegroundWindow() != game_ || !sendScan(scan, down, extended, marker)) return false;
    ownedScans_[vk] = down ? scan : 0;
    ownedTargetVks_[vk] = down ? target : 0;
    ownedExtended_[vk] = down && extended ? 1 : 0;
    return true;
}

bool GameKeys::emitKey(WORD vk, bool down) {
    return !exclusive_ && sendKey(vk, down, down && vk == VK_LSHIFT);
}

void GameKeys::releaseKey(WORD vk) {
    if (!vk || vk >= ownedScans_.size() || !ownedScans_[vk]) return;
    const WORD scan = ownedScans_[vk];
    const WORD target = ownedTargetVks_[vk] ? ownedTargetVks_[vk] : vk;
    const bool extended = ownedExtended_[vk] != 0;
    ownedScans_[vk] = 0;
    ownedTargetVks_[vk] = 0;
    ownedExtended_[vk] = 0;
    HWND foreground = GetForegroundWindow();
    const bool sent = sendScan(scan, false, extended);
    DWORD pid{};
    if (game_ && (!sent || foreground != game_) && GetWindowThreadProcessId(game_, &pid) == thread_ && pid == pid_) {
        const LPARAM flags = static_cast<LPARAM>(0xc0000001u | (static_cast<DWORD>(scan) << 16) |
                                                 (extended ? 0x01000000u : 0u));
        PostMessageW(game_, WM_KEYUP, target, flags);
    }
}

bool GameKeys::setTaskKey(WORD vk, bool down) {
    if (!vk || vk >= ownedScans_.size()) return false;
    if (const int slot = mouseButtonSlot(vk); slot >= 0) {
        if (down == mouseDown_[slot]) return true;
        if (down) {
            POINT p{};
            if (!canTargetInput() || keyDown(vk) || !GetCursorPos(&p) ||
                GetAncestor(WindowFromPoint(p), GA_ROOT) != game_ || !ScreenToClient(game_, &p)) return false;
            mousePoint_[slot] = p;
        }
        static constexpr DWORD kDownFlags[3]{MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN};
        static constexpr DWORD kUpFlags[3]{MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP};
        static constexpr UINT kUpMsgs[3]{WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP};
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = down ? kDownFlags[slot] : kUpFlags[slot];
        if (down && GetForegroundWindow() != game_) return false;
        const bool sent = SendInput(1, &input, sizeof(input)) == 1;
        if (!down && (!sent || GetForegroundWindow() != game_)) {
            DWORD pid{};
            if (game_ && GetWindowThreadProcessId(game_, &pid) == thread_ && pid == pid_)
                PostMessageW(game_, kUpMsgs[slot], 0, MAKELPARAM(mousePoint_[slot].x, mousePoint_[slot].y));
        }
        mouseDown_[slot] = down && sent;
        return sent;
    }
    if (!down) { releaseKey(vk); return true; }
    const WORD target = resolveKey(vk);
    if (!ownedScans_[vk] && keyDown(target)) return false;
    return sendKey(vk, true, false);
}

void GameKeys::setSprintOptions(SprintOptions options) {
    sequence_.setSprintOptions(options);
    if (owner_) schedule();
}

bool GameKeys::syncRhythm(unsigned notes, std::uint64_t frameTime) {
    if (!exclusive_ || !owner_ || !game_) return false;
    return rhythmGuard_.apply({game_, pid_, thread_}, notes, frameTime);
}

void GameKeys::setExclusive(bool active, bool allowForceCombatHook) {
    if (exclusive_ == active && allowForceCombatHook_ == allowForceCombatHook) return;
    sequence_.clear(*this);
    exclusive_ = active;
    allowForceCombatHook_ = allowForceCombatHook;
    // A low-level keyboard hook is delivered on the installing thread. Do
    // not make the independent rhythm release path wait for this UI thread.
    const bool needHook = (!exclusive_ && (sprintWanted_ || forceCombatWanted_)) ||
                          (exclusive_ && allowForceCombatHook_ && forceCombatWanted_);
    if (!needHook) removeSprintHook();
    else {
        if (!exclusive_) endRhythm();
        installSprintHook();
    }
    if (!exclusive_) endRhythm();
    schedule();
}

bool GameKeys::bind(HWND timerOwner, HWND game, bool sprintEnabled, bool forceCombatOnKey) {
    if (timerOwner != owner_ || game != game_ || sprintEnabled != sprintWanted_ ||
        forceCombatOnKey != forceCombatWanted_) {
        detach();
        owner_ = timerOwner;
        game_ = game;
        thread_ = game ? GetWindowThreadProcessId(game, &pid_) : 0;
        sprintWanted_ = sprintEnabled;
        forceCombatWanted_ = forceCombatOnKey;
    }
    if (!owner_ || !thread_ || !matchesTarget()) { detach(); return false; }
    const bool needHook = (!exclusive_ && (sprintWanted_ || forceCombatWanted_)) ||
                          (exclusive_ && allowForceCombatHook_ && forceCombatWanted_);
    return !needHook || installSprintHook();
}

bool GameKeys::installSprintHook() {
    if (hook_) return true;
    if (listener && listener != this) return false;
    hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardEvent, GetModuleHandleW(nullptr), 0);
    if (!hook_) return false;
    listener = this;
    sequence_.ignoreHeld((keyDown(VK_LSHIFT) ? left : 0) | (keyDown(VK_RSHIFT) ? right : 0));
    return true;
}

void GameKeys::removeSprintHook() {
    if (hook_) UnhookWindowsHookEx(hook_);
    if (listener == this) listener = nullptr;
    hook_ = nullptr;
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
        auto& self = *listener;
        const auto& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        const bool injected = (event.flags & (LLKHF_INJECTED | LLKHF_LOWER_IL_INJECTED)) != 0;
        const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        const bool up = message == WM_KEYUP || message == WM_SYSKEYUP;
        const unsigned bit = shiftBit(event.vkCode, event.scanCode);
        if (self.sprintWanted_ && !self.exclusive_) {
            if (bit && injected) {
                // A physical release or a focus switch may precede delivery of
                // our queued restoration. Drop that now-obsolete down edge.
                if (down && event.dwExtraInfo == reinterpret_cast<ULONG_PTR>(&sprintMarker) &&
                    (!self.sequence_.sprinting() || !self.allowed())) return 1;
            } else if (bit && (down || up)) {
                const bool suppress = self.sequence_.shift(self, bit, down, GetTickCount64());
                self.schedule();
                if (suppress) return 1;
            }
        }
        if (self.forceCombatWanted_ && !injected && down && self.owner_ && !self.sequence_.sprinting() &&
            self.matchesTarget()) {
            const WORD keyE = self.resolveKey('E');
            const WORD keyR = self.resolveKey('R');
            const WORD vk = static_cast<WORD>(event.vkCode);
            auto matchesSkill = [&](WORD target) {
                if (vk == target) return true;
                if (target == VK_LSHIFT || target == VK_RSHIFT) return vk == VK_SHIFT || vk == target;
                if (target == VK_LCONTROL || target == VK_RCONTROL) return vk == VK_CONTROL || vk == target;
                if (target == VK_LMENU || target == VK_RMENU) return vk == VK_MENU || vk == target;
                return false;
            };
            if (matchesSkill(keyE) || matchesSkill(keyR))
                PostMessageW(self.owner_, kForceCombatKey, vk, 0);
        }
    }
    return CallNextHookEx(nullptr, code, message, data);
}

void GameKeys::detach() {
    endRhythm();
    sequence_.clear(*this);
    static constexpr WORD kMouseVks[3]{VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
    for (int slot = 0; slot < 3; ++slot)
        if (mouseDown_[slot]) setTaskKey(kMouseVks[slot], false);
    for (WORD vk = 1; vk < ownedScans_.size(); ++vk)
        if (ownedScans_[vk]) releaseKey(vk);
    removeSprintHook();
    if (owner_ && armedAt_) KillTimer(owner_, kSprintTimer);
    sprintWanted_ = false;
    forceCombatWanted_ = false;
    allowForceCombatHook_ = false;
    exclusive_ = false;
    owner_ = game_ = nullptr;
    thread_ = pid_ = 0;
    armedAt_ = 0;
}
} // namespace lite
