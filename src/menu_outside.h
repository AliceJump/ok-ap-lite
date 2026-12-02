#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace lite::menu {

inline constexpr UINT kOutsidePress = WM_APP + 84;

// Used on the popup's message-loop thread, only while an unpinned menu is open.
class OutsideClicks {
public:
    OutsideClicks() = default;
    ~OutsideClicks() { stop(); }
    OutsideClicks(const OutsideClicks&) = delete;
    OutsideClicks& operator=(const OutsideClicks&) = delete;

    void watch(HWND root, HWND side, const RECT* trayIcon = nullptr,bool (*member)(HWND)=nullptr);
    void stop();
    bool installed() const { return hook_ != nullptr; }
    bool current(LPARAM token) const { return hook_ && token == generation_; }
    bool recentTrayPress(DWORD now) const;

private:
    static LRESULT CALLBACK mouseProc(int code, WPARAM message, LPARAM data);
    void buttonDown(WPARAM message, const MSLLHOOKSTRUCT& event);

    HHOOK hook_{};
    HWND root_{}, side_{};
    bool (*member_)(HWND){};
    RECT tray_{};
    DWORD shellPid_{}, trayPressTime_{};
    bool hadTrayPress_{};
    LPARAM generation_{};
};

} // namespace lite::menu
