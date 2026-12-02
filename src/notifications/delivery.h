#pragma once
#include "events.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

namespace lite::notices {
struct ShellApi {
    decltype(&Shell_NotifyIconW) notify{};
    decltype(&SHQueryUserNotificationState) state{};
};
class Delivery {
public:
    ~Delivery();
    bool send(HWND owner, UINT icon, bool hasTray, bool enabled, const Message& message);
    void close();
    bool send(HWND owner, UINT icon, bool hasTray, bool enabled, const Message& message, const ShellApi& shell);
    void close(const ShellApi& shell);
    Delivery() = default;
    Delivery(const Delivery&) = delete;
    Delivery& operator=(const Delivery&) = delete;
private:
    HWND ownWindow_{};
    UINT ownId_{};
};
} // namespace lite::notices
