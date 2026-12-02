#include "delivery.h"
#include <algorithm>
#include <cstring>

namespace lite::notices {
namespace {
struct Shell {
    HMODULE module = LoadLibraryExW(L"shell32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    template <class Fn> Fn entry(const char* name) const {
        auto addr = module ? GetProcAddress(module,name) : nullptr;
        Fn fn{};
        static_assert(sizeof(fn) == sizeof(addr));
        std::memcpy(&fn,&addr,sizeof(fn));
        return fn;
    }
    ShellApi api{entry<decltype(ShellApi::notify)>("Shell_NotifyIconW"),
                 entry<decltype(ShellApi::state)>("SHQueryUserNotificationState")};
    ~Shell() { if (module) FreeLibrary(module); }
};
template <std::size_t N> void copyText(wchar_t (&out)[N], const std::wstring& s) {
    auto size = std::min(N - 1, s.size());
    if (size && size < s.size() && s[size-1] >= 0xd800 && s[size-1] <= 0xdbff) --size;
    std::copy_n(s.data(),size,out);
    out[size]=0;
}
bool canShow(const ShellApi& shell) {
    QUERY_USER_NOTIFICATION_STATE state{};
    if (!shell.state || FAILED(shell.state(&state))) return true; // shell still enforces its policy
    return state == QUNS_ACCEPTS_NOTIFICATIONS || state == QUNS_APP;
}
}
Delivery::~Delivery() { close(); }
void Delivery::close() {
    if (ownWindow_) { Shell shell; close(shell.api); }
}
void Delivery::close(const ShellApi& shell) {
    if (!ownWindow_) return;
    NOTIFYICONDATAW data{};
    data.cbSize=sizeof(data);data.hWnd=ownWindow_;data.uID=ownId_;
    if (shell.notify) shell.notify(NIM_DELETE,&data);
    ownWindow_=nullptr;ownId_=0;
}
bool Delivery::send(HWND owner, UINT icon, bool hasTray, bool enabled, const Message& message) {
    if (!enabled || !owner || message.body.empty()) return false;
    Shell shell;
    return send(owner,icon,hasTray,enabled,message,shell.api);
}
bool Delivery::send(HWND owner, UINT icon, bool hasTray, bool enabled, const Message& message, const ShellApi& shell) {
    if (!enabled || !owner || !shell.notify || message.body.empty() || !canShow(shell)) return false;
    NOTIFYICONDATAW data{};
    data.cbSize=sizeof(data);data.hWnd=owner;data.uID=icon;
    auto add = [&] {
        NOTIFYICONDATAW minimal=data;
        minimal.uFlags=NIF_ICON|NIF_TIP;
        minimal.hIcon=LoadIconW(nullptr,IDI_APPLICATION);
        copyText(minimal.szTip,L"ok-ap");
        if (!shell.notify(NIM_ADD,&minimal)) return false;
        ownWindow_=owner;ownId_=icon;
        return true;
    };
    if (!hasTray && !ownWindow_ && !add()) return false;
    data.uFlags=NIF_INFO | (message.transient ? NIF_REALTIME : 0);
    data.dwInfoFlags=NIIF_RESPECT_QUIET_TIME | (message.warning ? NIIF_WARNING : NIIF_INFO);
    copyText(data.szInfoTitle,message.title);
    copyText(data.szInfo,message.body);
    if (shell.notify(NIM_MODIFY,&data)) return true;
    // Only the owned headless registration is recreated after an Explorer restart.
    return !hasTray && add() && shell.notify(NIM_MODIFY,&data);
}
} // namespace lite::notices
