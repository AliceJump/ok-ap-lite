#include "i18n/text.h"
#include "job_numbers.h"
#include "notifications/delivery.h"
#include "task_options.h"
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace {
using namespace lite;
using namespace lite::notices;
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
QUERY_USER_NOTIFICATION_STATE userState = QUNS_ACCEPTS_NOTIFICATIONS;
std::vector<DWORD> requests;
NOTIFYICONDATAW received{};
bool lostIcon{};
HRESULT WINAPI query(QUERY_USER_NOTIFICATION_STATE* state) { *state=userState;return S_OK; }
BOOL WINAPI notify(DWORD command, PNOTIFYICONDATAW data) {
    requests.push_back(command);
    received=*data;
    if (command == NIM_MODIFY && lostIcon) { lostIcon=false;return FALSE; }
    return TRUE;
}
void businessEvents() {
    Events state;
    const auto start = state.start(1,1);
    check(start && start->transient && start->body.find(L"开始")!=std::wstring::npos,"daily start");
    for (int i=0; i<1000; ++i)
        check(!state.start(1,1),"repeated polling emitted a second daily start");
    check(!state.round(1,{1,1,3,0,0}),"single-account terminal report duplicated");
    check(state.round(1,{1,2,2,0,1}).has_value() && !state.round(1,{1,2,2,0,1}),"round progress repeated");
    check(state.round(1,{2,2,1,1,1})->warning && !state.round(1,{1,2,2,0,1}),"late or failed round");
    auto failure=state.finish(1,1,true,L"ok-ap · 等待文字识别超时");
    check(failure && failure->warning && failure->body==L"等待文字识别超时" && !state.finish(1,1,true,L"repeat"),
          "terminal status/failure dedup");
    check(state.report(1,L"写入日常汇总失败").has_value() && !state.report(1,L"写入日常汇总失败"),"report warning once");
    check(state.start(5,2) && state.finish(5,2,false,L"完成"),"standalone daily task");
    {
        auto prevLookup = i18n::lookup;
        auto prevCompose = i18n::compose;
        i18n::lookup = [](const wchar_t* s) -> const wchar_t* {
            if (std::wcscmp(s, L"完成") == 0) return L"Complete";
            if (std::wcscmp(s, L"任务已完成") == 0) return L"Task completed";
            return s;
        };
        i18n::compose = [](std::wstring_view s) -> std::wstring {
            return s == L"完成" ? L"Complete" : std::wstring(s);
        };
        const auto translated = state.finish(6, 2, false, L"ok-ap · 完成");
        i18n::lookup = prevLookup;
        i18n::compose = prevCompose;
        check(translated && translated->body == L"Task completed",
              "localized completion fallback skipped when '完成' was translated before checking");
    }
    using Event=TreasureEvent;
    for(int i=0;i<10000;++i) check(!state.treasure(Event::none),"idle treasure notification");
    check(state.treasure(Event::detected)->transient && !state.treasure(Event::detected),"treasure start once");
    check(!state.treasure(Event::calibrated),"calibrated does not emit raw coordinate toast");
    for(auto e:{Event::clickFailed,Event::retryDeferred,Event::bandDisappeared,Event::bandReturned,Event::keyLost,Event::checkingCompletion})
        check(!state.treasure(e),"per-frame/retry log produced a notification");
    check(state.treasure(Event::completed).has_value() && !state.treasure(Event::completed),"chest completion");
    check(state.treasure(Event::detected) && state.treasure(Event::timedOut)->warning,"new attempt/terminal failure");
    state.resetTreasure();
    check(state.treasure(Event::detected).has_value(),"focus change allows a genuinely new session");
}
void trayDelivery() {
    const HWND synthetic = reinterpret_cast<HWND>(static_cast<UINT_PTR>(0x1234));
    ShellApi api{notify,query};
    Delivery d;
    Message msg{L"ok-ap",L"完成",false,false};
    check(!d.send(synthetic,11,true,false,msg,api) && requests.empty(),"disabled user preference touched shell");
    for(auto state:{QUNS_NOT_PRESENT,QUNS_BUSY,QUNS_RUNNING_D3D_FULL_SCREEN,QUNS_PRESENTATION_MODE,QUNS_QUIET_TIME}) {
        userState=state;
        check(!d.send(synthetic,11,false,true,msg,api) && requests.empty(),"suppression created a tray icon or sent a balloon");
    }
    userState=QUNS_ACCEPTS_NOTIFICATIONS;
    check(d.send(synthetic,11,true,true,msg,api) && requests==std::vector<DWORD>{NIM_MODIFY},"ordinary tray reuse");
    check(received.hWnd==synthetic && received.uID==11 && received.uFlags==NIF_INFO &&
          (received.dwInfoFlags & NIIF_RESPECT_QUIET_TIME) && std::wstring(received.szInfo)==L"完成","native flags");
    requests.clear();
    d.close(api);
    check(requests.empty(),"ordinary application tray was deleted");
    msg.warning=true;msg.transient=true;
    msg.title.assign(62,L'a');msg.title+=L"\U0001F600";
    msg.body.assign(254,L'b');msg.body+=L"\U0001F600";
    check(d.send(synthetic,12,false,true,msg,api) && requests==std::vector<DWORD>{NIM_ADD,NIM_MODIFY},
          "lazy headless-only icon");
    check((received.uFlags & NIF_REALTIME) && (received.dwInfoFlags & NIIF_WARNING) &&
          std::wcslen(received.szInfo)==254 && std::wcslen(received.szInfoTitle)==62, "UTF-16 balloon limits or real-time flags");
    requests.clear();lostIcon=true;
    check(d.send(synthetic,12,false,true,msg,api) && requests==std::vector<DWORD>{NIM_MODIFY,NIM_ADD,NIM_MODIFY},
          "Explorer restart did not restore the headless notification");
    requests.clear();d.close(api);d.close(api);
    check(requests==std::vector<DWORD>{NIM_DELETE},"headless icon cleanup");
}
}
int main() {
    try { businessEvents();trayDelivery();std::puts("Business notification triggers, quiet time, native tray delivery and headless cleanup passed.");return 0; }
    catch(const std::exception& e) { std::fprintf(stderr,"%s\n",e.what());return 1; }
}
