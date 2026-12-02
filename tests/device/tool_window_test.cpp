#include "capture.h"
#include "device/tool_window.h"
#include "device/login_image.h"
#include "diagnostics/tools.h"
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
using namespace lite;
namespace fs = std::filesystem;
struct Marker {
    Rect box;
    const unsigned char* rgb;
    const unsigned char* mask;
};
#include "login_markers.inc"
void check(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
struct Shared {
    std::uintptr_t root{}, child{};
    LONG toolDown{}, toolUp{}, rootDown{}, rootUp{}, x{}, y{}, updated{}, renderCalls{}, renderColor{};
};
Shared* fixture{};
constexpr UINT moveChild = WM_APP + 1, removeChild = WM_APP + 2;
LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM key, LPARAM pos) {
    wchar_t cls[64]{};
    GetClassNameW(hwnd, cls, 64);
    const bool tool = std::wcscmp(cls, L"Qt5152QWindowToolSaveBits") == 0;
    if (msg == WM_PAINT || msg == WM_PRINTCLIENT || msg == WM_PRINT) {
        PAINTSTRUCT ps{};
        HDC dc = msg == WM_PAINT ? BeginPaint(hwnd, &ps) : reinterpret_cast<HDC>(key);
        RECT r{};
        GetClientRect(hwnd, &r);
        SetDCBrushColor(dc, tool ? RGB(51, 136, 224) : RGB(153, 40, 37));
        FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        if (tool) {
            const Rect b = account_switch.box;
            std::vector<DWORD> pixels(b.w * b.h);
            for (int i = 0; i < b.w * b.h; ++i) {
                const auto* rgb = account_switch.rgb + 3 * i;
                pixels[i] = (DWORD(rgb[0]) << 16) | (DWORD(rgb[1]) << 8) | rgb[2];
            }
            BITMAPINFO fi{};
            auto& h = fi.bmiHeader;
            h.biSize = sizeof(h);
            h.biWidth = b.w;
            h.biHeight = -b.h;
            h.biPlanes = 1;
            h.biBitCount = 32;
            h.biCompression = BI_RGB;
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            const int left = MulDiv(b.x + 2, r.right, 1920), top = MulDiv(b.y + 1, r.bottom, 1080);
            StretchDIBits(dc, left, top, MulDiv(b.x + 2 + b.w, r.right, 1920) - left,
                          MulDiv(b.y + 1 + b.h, r.bottom, 1080) - top, 0, 0, b.w, b.h, pixels.data(), &fi,
                          DIB_RGB_COLORS, SRCCOPY);
        }
        GdiFlush();
        if (tool && msg != WM_PAINT && fixture) {
            InterlockedIncrement(&fixture->renderCalls);
            fixture->renderColor = static_cast<LONG>(GetPixel(dc, r.right / 2, r.bottom / 2));
        }
        if (msg == WM_PAINT) EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP) {
        fixture->x = LOWORD(pos);
        fixture->y = HIWORD(pos);
        LONG* counter = msg == WM_LBUTTONDOWN ? (tool ? &fixture->toolDown : &fixture->rootDown)
                                              : (tool ? &fixture->toolUp : &fixture->rootUp);
        InterlockedIncrement(counter);
        return 0;
    }
    if (msg == moveChild) {
        SetWindowPos(reinterpret_cast<HWND>(fixture->child), nullptr, 63, 44, 0, 0,
                     SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
        InterlockedIncrement(&fixture->updated);
        return 0;
    }
    if (msg == removeChild) {
        DestroyWindow(reinterpret_cast<HWND>(fixture->child));
        fixture->child = 0;
        InterlockedIncrement(&fixture->updated);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, key, pos);
}
struct Handle {
    HANDLE value{};
    ~Handle() {
        if (value) CloseHandle(value);
    }
};
struct Map {
    Shared* value{};
    ~Map() {
        if (value) UnmapViewOfFile(value);
    }
};
std::wstring exe() {
    std::wstring s(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, s.data(), static_cast<DWORD>(s.size()));
    check(n && n < s.size(), "fixture executable");
    s.resize(n);
    return s;
}
int childMain(const std::wstring& token) {
    const fs::path self = exe();
    if (self.filename() != L"AzurPromilia.exe" || self.parent_path().filename() != token) return 5;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const std::wstring base = L"Local\\" + token;
    Handle mapping{OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, (base + L"-map").c_str())},
        ready{OpenEventW(EVENT_MODIFY_STATE, FALSE, (base + L"-ready").c_str())},
        end{OpenEventW(SYNCHRONIZE, FALSE, (base + L"-end").c_str())};
    if (!mapping.value || !ready.value || !end.value) return 6;
    Map memory{static_cast<Shared*>(MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)))};
    fixture = memory.value;
    if (!fixture) return 7;
    auto inst = GetModuleHandleW(nullptr);
    for (const auto* cls : {L"UnityWndClass", L"Qt5152QWindowToolSaveBits"}) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = windowProc;
        wc.hInstance = inst;
        wc.lpszClassName = cls;
        if (!RegisterClassW(&wc)) return 8;
    }
    HWND game = CreateWindowW(L"UnityWndClass", L"private fake Unity", WS_POPUP, 50, 40, 1920, 1080, nullptr, nullptr,
                              inst, nullptr);
    HWND container =
        CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 25, 18, 1750, 970, game, nullptr, inst, nullptr);
    HWND tool = CreateWindowW(L"Qt5152QWindowToolSaveBits", L"private account control", WS_CHILD | WS_VISIBLE, 38, 27,
                              1280, 720, container, nullptr, inst, nullptr);
    HWND other = CreateWindowW(L"Qt5152QWindowToolSaveBits", L"unrelated top-level", WS_POPUP, 0, 0, 400, 200,
                               nullptr, nullptr, inst, nullptr);
    if (!game || !container || !tool || !other) return 9;
    ShowWindow(other, SW_SHOWNOACTIVATE);
    ShowWindow(game, SW_SHOWNOACTIVATE);
    fixture->root = reinterpret_cast<std::uintptr_t>(game);
    fixture->child = reinterpret_cast<std::uintptr_t>(tool);
    InvalidateRect(tool, nullptr, FALSE);
    UpdateWindow(tool);
    SetEvent(ready.value);
    const auto endAt = GetTickCount64() + 20000;
    while (GetTickCount64() < endAt) {
        if (MsgWaitForMultipleObjectsEx(1, &end.value, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0) break;
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    DestroyWindow(other);
    DestroyWindow(game);
    return 0;
}
void waitValue(LONG* field, LONG value) {
    const auto end = GetTickCount64() + 2000;
    while (InterlockedCompareExchange(field, 0, 0) != value && GetTickCount64() < end)
        Sleep(3);
    check(InterlockedCompareExchange(field, 0, 0) == value,
          "only the expected synthetic receiver should process this event");
}
struct Context {
    HDESK desk{};
    Shared* data{};
};
DWORD WINAPI run(void* raw) {
    auto& c = *static_cast<Context*>(raw);
    if (!SetThreadDesktop(c.desk)) return 1;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        const auto game = reinterpret_cast<HWND>(c.data->root);
        const auto child = reinterpret_cast<HWND>(c.data->child);
        auto target = device::findInteractionTarget(game);
        check(target.child() && target.receiver.hwnd == child && target.game.pid == target.receiver.pid,
              "selected unrelated HWND");
        POINT local{}, screen{};
        check(target.locate({480, 270}, local, screen, false) && local.x == 320 && local.y == 180 &&
                  screen.x == target.origin.x + 320 && screen.y == target.origin.y + 180,
              "wrong child-relative coordinate mapping");

        ScreenReader capture;
        const auto until = GetTickCount64() + 3000;
        BindResult b{};
        do {
            b = capture.bindToolWindow(game, child, false);
            if (b == BindResult::capturePending) Sleep(5);
        } while (b == BindResult::capturePending && GetTickCount64() < until);
        check(b == BindResult::ready && capture.stillCurrent(), "private child capture was never ready");
        auto roi = capture.read({850, 400, 100, 40});
        if (!roi || (roi.at(861, 411) & 0xffffffu) != 0x3388e0u)
            std::fprintf(stderr, "Qt crop available=%d RGB=%06x backend=%d receiver=%dx%d prints=%ld dcColor=%08lx\n",
                         bool(roi), roi ? (roi.at(861, 411) & 0xffffffu) : 0, int(capture.activeCaptureMode()),
                         target.receiver.width, target.receiver.height, c.data->renderCalls,
                         static_cast<unsigned long>(c.data->renderColor));
        check(roi && (roi.at(861, 411) & 0xffffffu) == 0x3388e0u,
              "captured parent surface instead of the Qt control");

        // Only PostMessage to this fixture's PID is exercised. No SendInput,
        // pointer movement, or user desktop activation occurs.
        const auto icon = device::findAccountSwitch(capture);
        check(icon && std::abs(icon->x - (account_switch.box.x + 2)) <= 2 &&
                  std::abs(icon->y - (account_switch.box.y + 1)) <= 2,
              "real RGB account_switch marker missing on the resized Qt child");
        const Point hit{icon->x + icon->w / 2, icon->y + icon->h / 2};
        check(diagnostics::dispatchClick(target, hit, diagnostics::Method::post), "child post failed");
        waitValue(&c.data->toolUp, 1);
        check(c.data->toolDown == 1 && !c.data->rootDown && c.data->x == MulDiv(hit.x, 1280, 1920) &&
                  c.data->y == MulDiv(hit.y, 720, 1080),
              "input went to parent or was mis-scaled");
        auto forged = target;
        ++forged.receiver.pid;
        check(!diagnostics::dispatchClick(forged, {480, 270}, diagnostics::Method::post), "foreign PID allowed");
        PostMessageW(game, moveChild, 0, 0);
        waitValue(&c.data->updated, 1);
        check(!capture.stillCurrent() && !diagnostics::dispatchClick(target, {480, 270}, diagnostics::Method::post),
              "tool moved between recognition and dispatch");
        target = device::findInteractionTarget(game);
        check(target.child(), "moved child lost identity");
        PostMessageW(game, removeChild, 0, 0);
        waitValue(&c.data->updated, 2);
        check(!diagnostics::dispatchClick(target, {480, 270}, diagnostics::Method::post),
              "stale action retargeted after close");
        target = device::findInteractionTarget(game);
        check(target && !target.child() && target.receiver.hwnd == game,
              "missing child did not restore Unity capture target");
        check(diagnostics::dispatchClick(target, {480, 270}, diagnostics::Method::post), "top-level fallback failed");
        waitValue(&c.data->rootUp, 1);
        check(c.data->rootDown == 1 && c.data->toolDown == 1 && c.data->x == 480 && c.data->y == 270,
              "wrong root fallback coordinates");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Tool window: %s\n", e.what());
        return 1;
    }
    return 0;
}
void test() {
    const std::wstring token =
        L"OkApQtPrivate-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const auto dir = fs::temp_directory_path() / token;
    check(fs::create_directory(dir), "private child fixture directory");
    const auto file = dir / L"AzurPromilia.exe";
    fs::copy_file(exe(), file);
    const auto base = L"Local\\" + token;
    Handle mapping{CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared),
                                      (base + L"-map").c_str())},
        ready{CreateEventW(nullptr, TRUE, FALSE, (base + L"-ready").c_str())},
        end{CreateEventW(nullptr, TRUE, FALSE, (base + L"-end").c_str())};
    Map memory{static_cast<Shared*>(MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)))};
    HDESK desk = CreateDesktopW(token.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    check(memory.value && ready.value && end.value && desk, "fixture resources");
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    std::wstring desktop = token;
    si.lpDesktop = desktop.data();
    PROCESS_INFORMATION pi{};
    std::wstring args = L"\"" + file.wstring() + L"\" --qt " + token;
    bool ok = CreateProcessW(file.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                             dir.c_str(), &si, &pi) != FALSE;
    if (ok) {
        ok = WaitForSingleObject(ready.value, 7000) == WAIT_OBJECT_0;
        Context ctx{desk, memory.value};
        if (ok) {
            Handle verify{CreateThread(nullptr, 0, run, &ctx, 0, nullptr)};
            DWORD code = 1;
            if (verify.value) {
                WaitForSingleObject(verify.value, INFINITE);
                GetExitCodeThread(verify.value, &code);
            }
            ok = code == 0;
        }
        SetEvent(end.value);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseDesktop(desk);
    std::error_code ec;
    fs::remove(file, ec);
    fs::remove(dir, ec);
    check(ok, "private tool selection and input regression");
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::strcmp(argv[1], "--qt") == 0) {
            std::string s = argv[2];
            return childMain({s.begin(), s.end()});
        }
        test();
        std::puts("Qt descendant capture, owned-only input, movement rejection and Unity fallback passed.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
