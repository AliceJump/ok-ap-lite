#include "tool_window.h"
#include "../capture.h"
#include <cwchar>

namespace lite::device {
namespace {
GameWindow describe(HWND hwnd) {
    RECT rect{};
    DWORD pid{};
    const auto thread = GetWindowThreadProcessId(hwnd, &pid);
    if (!thread || !pid || !IsWindowVisible(hwnd) || IsIconic(hwnd) || !GetClientRect(hwnd, &rect) ||
        rect.right <= 0 || rect.bottom <= 0)
        return {};
    return {hwnd, pid, thread, static_cast<int>(rect.right), static_cast<int>(rect.bottom), false};
}
struct ChildSearch {
    GameWindow game, child;
};
BOOL CALLBACK findQt(HWND hwnd, LPARAM param) {
    auto& data = *reinterpret_cast<ChildSearch*>(param);
    wchar_t cls[64]{};
    if (!GetClassNameW(hwnd, cls, 64) || std::wcscmp(cls, L"Qt5152QWindowToolSaveBits")) return TRUE;
    const auto child = describe(hwnd);
    if (!child || child.pid != data.game.pid || !IsChild(data.game.hwnd, child.hwnd)) return TRUE;
    data.child = child;
    return FALSE;
}
} // namespace
InteractionTarget findInteractionTarget(HWND root) {
    if (!isGameWindow(root)) return {};
    ChildSearch data{describe(root), {}};
    if (!data.game) return {};
    EnumChildWindows(root, findQt, reinterpret_cast<LPARAM>(&data));
    const auto selected = data.child ? data.child : data.game;
    POINT origin{};
    if (!ClientToScreen(selected.hwnd, &origin)) return {};
    return {data.game, selected, origin};
}
bool hasInteractionChild(HWND root) { return findInteractionTarget(root).child(); }

bool InteractionTarget::sameReceiver() const {
    if (!*this) return false;
    DWORD gpid{}, rpid{};
    if (GetWindowThreadProcessId(game.hwnd, &gpid) != game.thread || gpid != game.pid ||
        GetWindowThreadProcessId(receiver.hwnd, &rpid) != receiver.thread || rpid != receiver.pid || rpid != gpid)
        return false;
    if (child()) {
        wchar_t kind[64]{};
        if (!IsChild(game.hwnd, receiver.hwnd) || !GetClassNameW(receiver.hwnd, kind, 64) ||
            std::wcscmp(kind, L"Qt5152QWindowToolSaveBits"))
            return false;
    }
    return true;
}
bool InteractionTarget::current(bool foreground, bool geometry) const {
    if (!sameReceiver() || (foreground && GetForegroundWindow() != game.hwnd) || !IsWindowVisible(game.hwnd) ||
        IsIconic(game.hwnd) || !IsWindowVisible(receiver.hwnd))
        return false;
    if (!geometry) return true;
    RECT rect{};
    POINT pos{};
    return GetClientRect(receiver.hwnd, &rect) && ClientToScreen(receiver.hwnd, &pos) &&
           rect.right == receiver.width && rect.bottom == receiver.height && pos.x == origin.x && pos.y == origin.y;
}
bool InteractionTarget::locate(Point p, POINT& client, POINT& screen, bool foreground) const {
    if (p.x < 0 || p.x >= 1920 || p.y < 0 || p.y >= 1080 || !current(foreground)) return false;
    client = {MulDiv(p.x, receiver.width, 1920), MulDiv(p.y, receiver.height, 1080)};
    if (client.x < 0 || client.x >= receiver.width || client.y < 0 || client.y >= receiver.height) return false;
    screen = client;
    if (!ClientToScreen(receiver.hwnd, &screen)) return false;
    if (foreground) {
        HWND hit = WindowFromPoint(screen);
        if (hit != receiver.hwnd && !IsChild(receiver.hwnd, hit)) return false;
    }
    return true;
}
} // namespace lite::device
