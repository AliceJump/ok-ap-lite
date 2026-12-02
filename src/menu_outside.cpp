#include "menu_outside.h"

namespace lite::menu {
namespace {

// WH_MOUSE_LL is delivered on the installing thread. Never consume the click:
// the target still needs its normal input and the menu closes asynchronously.
OutsideClicks* listener{};
UINT_PTR nextGeneration{};

bool contains(HWND window, POINT pt) {
    RECT r{};
    return window && IsWindowVisible(window) && GetWindowRect(window, &r) && PtInRect(&r, pt);
}

} // namespace

void OutsideClicks::watch(HWND root, HWND side, const RECT* trayIcon,bool (*member)(HWND)) {
    if (!root) { stop(); return; }
    if (root != root_) {
        stop();
        root_ = root;
        hadTrayPress_ = false;
        if (++nextGeneration == 0) ++nextGeneration;
        generation_ = static_cast<LPARAM>(nextGeneration);
    }
    side_ = side;member_=member;
    if (trayIcon) {
        tray_ = *trayIcon;
        shellPid_ = 0;
        if (HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr))
            GetWindowThreadProcessId(taskbar, &shellPid_);
    }
    if (!hook_) {
        if (listener && listener != this) listener->stop();
        hook_ = SetWindowsHookExW(WH_MOUSE_LL, mouseProc, GetModuleHandleW(nullptr), 0);
        if (hook_) listener = this;
    }
}

void OutsideClicks::stop() {
    if (listener == this) listener = nullptr;
    if (hook_) UnhookWindowsHookEx(hook_);
    hook_ = nullptr;
    root_ = side_ = nullptr;
    tray_ = {};
    shellPid_ = 0;
    // Explorer can deliver NIN_SELECT after WA_INACTIVE destroyed the popup.
}

bool OutsideClicks::recentTrayPress(DWORD now) const {
    return hadTrayPress_ && now - trayPressTime_ <= GetDoubleClickTime() + 500;
}

LRESULT CALLBACK OutsideClicks::mouseProc(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && listener && (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN ||
        message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN)) {
        listener->buttonDown(message, *reinterpret_cast<const MSLLHOOKSTRUCT*>(data));
    }
    return CallNextHookEx(nullptr, code, message, data);
}

void OutsideClicks::buttonDown(WPARAM message, const MSLLHOOKSTRUCT& event) {
    hadTrayPress_ = false;
    HWND hit = WindowFromPoint(event.pt);
    if (hit) {
        if(member_ && member_(hit))return;
        for(HWND top=GetAncestor(hit,GA_ROOT);top;top=GetWindow(top,GW_OWNER))
            if(top==root_ || (side_ && top==side_))return;
    } else if (contains(root_, event.pt) || contains(side_, event.pt)) {
        return;
    }

    if ((message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN) && PtInRect(&tray_, event.pt)) {
        DWORD pid{};
        if (hit) GetWindowThreadProcessId(hit, &pid);
        // A hidden/relocated taskbar can leave its former icon rectangle
        // occupied by the game. Only exempt an actual Shell hit when known.
        if (!hit || !shellPid_ || pid == shellPid_) {
            if (message == WM_LBUTTONDOWN && !(event.flags & LLMHF_INJECTED)) {
                trayPressTime_ = event.time;
                hadTrayPress_ = true;
            }
            return;
        }
    }
    PostMessageW(root_, kOutsidePress, message, generation_);
}

} // namespace lite::menu
