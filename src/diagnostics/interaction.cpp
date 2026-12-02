#include "tools.h"

namespace lite::diagnostics {
bool dispatchClick(HWND game, Point point, Method method) {
    return dispatchClick(device::findInteractionTarget(game), point, method);
}
bool dispatchClick(const device::InteractionTarget& target, Point p, Method method) {
    POINT client{}, screen{};
    const bool needsForeground = method != Method::post;
    if (!target.locate(p, client, screen, needsForeground)) return false;
    const bool post = method == Method::post || method == Method::foregroundPost || method == Method::altClick;
    const bool alt = method == Method::pynput || method == Method::pydirect || method == Method::altClick;
    const bool heldAlt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    auto altKey = [&](bool down) {
        INPUT key{};
        key.type = INPUT_KEYBOARD;
        key.ki.wVk = VK_LMENU;
        if (!down) key.ki.dwFlags = KEYEVENTF_KEYUP;
        if (method == Method::pydirect) {
            key.ki.wVk = 0;
            key.ki.wScan = static_cast<WORD>(MapVirtualKeyW(VK_LMENU, MAPVK_VK_TO_VSC));
            key.ki.dwFlags |= KEYEVENTF_SCANCODE;
        }
        return SendInput(1, &key, sizeof(key)) == 1;
    };
    if (alt && !heldAlt && !altKey(true)) return false;
    bool ok = false;
    if (post) {
        const auto pos = MAKELPARAM(client.x, client.y);
        if (target.current(needsForeground) && PostMessageW(target.receiver.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, pos))
            ok = target.sameReceiver() && PostMessageW(target.receiver.hwnd, WM_LBUTTONUP, 0, pos) != FALSE;
    } else {
        POINT old{};
        if (target.current(true) && GetCursorPos(&old) && SetCursorPos(screen.x, screen.y)) {
            INPUT click[2]{};
            for (auto& e : click)
                e.type = INPUT_MOUSE;
            click[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
            click[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
            const UINT sent = target.current(true) ? SendInput(2, click, sizeof(INPUT)) : 0;
            ok = sent == 2;
            if (sent == 1) SendInput(1, &click[1], sizeof(INPUT));
            POINT at{};
            if (GetCursorPos(&at) && at.x == screen.x && at.y == screen.y && target.current(true))
                SetCursorPos(old.x, old.y);
        }
    }
    if (alt && !heldAlt && !altKey(false)) ok = false;
    return ok;
}
} // namespace lite::diagnostics
