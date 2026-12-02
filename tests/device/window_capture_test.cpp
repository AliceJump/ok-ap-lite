#include "device/backends.h"
#include "device/login_image.h"
#include "device/render_client.h"
#include "device/wgc.h"
#include "realtime/wake.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <objbase.h>
#include <thread>
#include <cwchar>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using namespace lite;
using namespace lite::device;
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
int phase{};
unsigned printRequests{}, clientRequests{};
struct Marker {
    Rect box;
    const unsigned char* rgb;
    const unsigned char* mask;
};
#include "login_markers.inc"
constexpr Point loginAt{72, 91};
constexpr int w = 256, h = 144;
std::uint32_t color(int i) {
    // BT.601 studio-range Y/Cb/Cr primaries, rendered into our own test HWND.
    const int palette[4][3]{{81, 90, 240}, {145, 54, 34}, {41, 240, 110}, {235, 128, 128}};
    const auto* c = palette[(i + phase) % 4];
    const int y = 298 * (c[0] - 16), u = c[1] - 128, v = c[2] - 128;
    auto ch = [](int n) { return static_cast<unsigned>(std::clamp((n + 128) >> 8, 0, 255)); };
    return (ch(y + 409 * v) << 16) | (ch(y - 100 * u - 208 * v) << 8) | ch(y + 516 * u);
}
void paint(HWND hwnd, HDC dc) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    for (int i = 0; i < 4; ++i) {
        const auto c = color(i);
        SetDCBrushColor(dc, RGB((c >> 16) & 255, (c >> 8) & 255, c & 255));
        RECT band{rc.right * i / 4, 0, rc.right * (i + 1) / 4, rc.bottom};
        FillRect(dc, &band, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    RECT top{24, 12, 56, 28}, bottom{24, 28, 56, 44};
    SetDCBrushColor(dc, RGB(200, 20, 135));
    FillRect(dc, &top, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetDCBrushColor(dc, RGB(15, 160, 70));
    FillRect(dc, &bottom, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    if (phase) {
        const auto b = login_out.box;
        std::vector<DWORD> rgb(b.w * b.h);
        for (int i = 0; i < b.w * b.h; ++i) {
            const auto* pix = login_out.rgb + 3 * i;
            rgb[i] = (DWORD(pix[0]) << 16) | (DWORD(pix[1]) << 8) | pix[2];
        }
        BITMAPINFO info{};
        auto& head = info.bmiHeader;
        head.biSize = sizeof(head);
        head.biWidth = b.w;
        head.biHeight = -b.h;
        head.biPlanes = 1;
        head.biBitCount = 32;
        head.biCompression = BI_RGB;
        SetDIBitsToDevice(dc, loginAt.x, loginAt.y, b.w, b.h, 0, 0, 0, b.h, rgb.data(), &info, DIB_RGB_COLORS);
    }
}
LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        paint(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (message == WM_PRINTCLIENT || message == WM_PRINT) {
        if (message == WM_PRINT) ++printRequests;
        else ++clientRequests;
        paint(hwnd, reinterpret_cast<HDC>(wp));
        GdiFlush(); // drawing is queued on the HWND's thread, not the capture worker
        return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}
void pump() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}
struct Window {
    HWND hwnd{};
    explicit Window(bool offscreen) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = proc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"OkApOwnedColorCaptureTest";
        if (!RegisterClassW(&cls)) check(GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "test class");
        int x = 40, y = 40;
        if (offscreen) {
            // Keep the synthetic surface wholly behind the current foreground
            // window. DWM may reject completely off-monitor targets.
            RECT cover{};
            if (GetWindowRect(GetForegroundWindow(), &cover) && cover.right - cover.left >= w + 100 &&
                cover.bottom - cover.top >= h + 140) {
                x = (cover.left + cover.right - w) / 2;
                y = (cover.top + cover.bottom - h) / 2;
            } else
                x = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 256;
        }
        RECT r{0, 0, w, h};
        AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
        hwnd = CreateWindowExW(0, cls.lpszClassName, L"ok-ap capture test", WS_OVERLAPPEDWINDOW, x, y,
                               r.right - r.left, r.bottom - r.top, nullptr, nullptr, cls.hInstance, nullptr);
        check(hwnd != nullptr, "private target creation");
        SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);
        pump();
    }
    ~Window() {
        if (hwnd) DestroyWindow(hwnd);
    }
};
struct Destination {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap{};
    HGDIOBJ old{};
    std::uint32_t* data{};
    Destination() {
        BITMAPINFO info{};
        auto& head = info.bmiHeader;
        head.biSize = sizeof(head);
        head.biWidth = w;
        head.biHeight = -h;
        head.biPlanes = 1;
        head.biBitCount = 32;
        head.biCompression = BI_RGB;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&data), nullptr, 0);
        check(dc && bitmap && data, "test destination");
        old = SelectObject(dc, bitmap);
    }
    ~Destination() {
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
    bool matchesBars(int width = w, int height = h) const {
        for (int i = 0; i < 4; ++i) {
            const auto actual = data[(height / 2) * w + (2 * i + 1) * width / 8];
            for (int shift : {0, 8, 16})
                if (std::abs(int((actual >> shift) & 255) - int((color(i) >> shift) & 255)) > 6) return false;
        }
        return true;
    }
};
enum class AvailablePrint { client, full, black };
AvailablePrint available = AvailablePrint::client;
unsigned attempts{};
BOOL WINAPI simulatedRemotePrinter(HWND target, HDC dc, UINT flags) {
    ++attempts;
    const bool full = (flags & 2) != 0;
    if (available == AvailablePrint::black || full != (available == AvailablePrint::full))
        return PatBlt(dc, 0, 0, w, h, BLACKNESS);
    // Both the HDC and HWND here are owned by this private test thread.
    SendMessageW(target, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    return TRUE;
}
void checkRemotePolicy(HWND target, Destination& dest) {
    PrintPolicy policy;
    auto draw = [&](std::uint64_t now) {
        return renderClient(target, dest.dc, dest.data, w * h, policy, now, simulatedRemotePrinter);
    };
    check(draw(100) && policy.clientFirst && attempts == 2 && dest.matchesBars(),
          "successful black full-content surface did not fall back to the same HWND");
    check(draw(200) && attempts == 3 && dest.matchesBars(), "usable client renderer was not retained");
    available = AvailablePrint::full;
    check(draw(1200) && !policy.clientFirst && attempts == 5 && dest.matchesBars(),
          "returned DirectX content did not recover from the blank client renderer");
    available = AvailablePrint::black;
    check(draw(2300) && attempts == 7 && draw(2400) && attempts == 8 && !dest.matchesBars(),
          "a real black loading frame repainted twice on every request");
}
void privateCapture() {
    Window window(false);
    Destination destination;
    DWORD pid{};
    const auto tid = GetWindowThreadProcessId(window.hwnd, &pid);
    check(pid == GetCurrentProcessId() && tid == GetCurrentThreadId(),
          "capture can only use the test's private window");
    POINT origin{};
    ClientToScreen(window.hwnd, &origin);
    checkRemotePolicy(window.hwnd, destination);
    for (auto mode : {CaptureMode::bitBlt, CaptureMode::renderFull}) {
        WindowBackends engine;
        FrameState result = FrameState::pending;
        const auto deadline = realtime::nowMs() + 2500;
        do {
            pump();
            result = engine.prepare(mode, window.hwnd, pid, tid, {w, h}, origin, realtime::nowMs(), false);
            if (result == FrameState::pending) Sleep(6);
        } while (result == FrameState::pending && realtime::nowMs() < deadline);
        if (result != FrameState::fresh || engine.active() != mode)
            std::fprintf(stderr, "mode %d, chosen %d, frame %d, Win32 %lu\n", int(mode), int(engine.active()),
                         int(result), GetLastError());
        check(result == FrameState::fresh && engine.active() == mode,
              "private window backend failed its fresh frame");
        check(engine.copy({0, 0, w, h}, destination.dc, destination.data, w, {0, 0, w, h}) && GdiFlush(),
              "native window ROI read failed");
        if (mode == CaptureMode::renderFull) {
            if (!destination.matchesBars())
                std::fprintf(stderr, "WM_PRINT %u, WM_PRINTCLIENT %u, samples %08lx %08lx %08lx %08lx\n",
                    printRequests,clientRequests,static_cast<unsigned long>(destination.data[h/2*w+w/8]),
                    static_cast<unsigned long>(destination.data[h/2*w+3*w/8]),
                    static_cast<unsigned long>(destination.data[h/2*w+5*w/8]),
                    static_cast<unsigned long>(destination.data[h/2*w+7*w/8]));
            check(destination.matchesBars(), "PrintWindow did not render the owned YUV color bars");
        } else {
            RECT outer{};
            GetWindowRect(window.hwnd, &outer);
            auto dc = GetWindowDC(window.hwnd);
            COLORREF c = GetPixel(dc, origin.x - outer.left + w / 8, origin.y - outer.top + h / 2);
            ReleaseDC(window.hwnd, dc);
            const auto p = destination.data[(h / 2) * w + w / 8];
            check(c == CLR_INVALID || ((p & 0xffffff) == (std::uint32_t(GetRValue(c)) << 16 |
                                                          std::uint32_t(GetGValue(c)) << 8 | GetBValue(c))),
                  "BitBlt disagrees with the actual target window DC");
        }
        // Also exercise source-ROI cropping and scaled copies.
        check(engine.copy({0, 0, w, h}, destination.dc, destination.data, w, {0, 0, w / 2, h / 2}) && GdiFlush(),
              "scaled target ROI");
        if (mode == CaptureMode::renderFull)
            check(destination.matchesBars(w / 2, h / 2), "scaled RGB region has incorrect channel/order");
        check(!engine.timestampSeconds(), "GDI invented a compositor timestamp");
    }
}
DWORD WINAPI privateThread(void* desk) {
    if (!SetThreadDesktop(static_cast<HDESK>(desk))) return 1;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        privateCapture();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
bool checkWgc(bool required, bool finalSession) {
    // The composition provider may not target windows on an inactive desktop
    // or in a noninteractive Windows runner. Use an explicitly self-owned HWND
    // at the bottom of the window stack, never CreateForMonitor or any other application.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Window window(true);
    Destination dest;
    DWORD pid{};
    check(GetWindowThreadProcessId(window.hwnd, &pid) == GetCurrentThreadId() && pid == GetCurrentProcessId(),
          "WGC target guard");
    WgcCapture engine;
    USEROBJECTFLAGS station{};
    DWORD size{};
    const bool interactive =
        GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &station, sizeof(station), &size) &&
        (station.dwFlags & WSF_VISIBLE) && GetForegroundWindow() &&
        MonitorFromWindow(window.hwnd, MONITOR_DEFAULTTONULL);
    if (!required && !interactive) {
        std::puts("No composed on-monitor test HWND on this window station; WGC requires an interactive run.");
        return false;
    }
    bool opened = false;
    for (int i = 0; i < 5 && !opened; ++i) {
        pump();
        Sleep(80);
        opened = engine.open(window.hwnd);
    }
    if (!opened) {
        std::printf("WGC provider: %s, HRESULT 0x%08lx\n", engine.lastOperation(),
                    static_cast<unsigned long>(engine.lastResult()));
        const auto reason = engine.lastResult();
        const bool unsupported = reason == E_NOINTERFACE || reason == REGDB_E_CLASSNOTREG ||
                                 reason == E_ACCESSDENIED || reason == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) ||
                                 reason == static_cast<HRESULT>(0x887a0004u);
        if (required || (interactive && !unsupported))
            throw std::runtime_error("WGC provider refused our synthetic window");
        std::puts("No interactive WGC provider for the off-screen test window.");
        return false;
    }
    POINT origin{};
    ClientToScreen(window.hwnd, &origin);
    double previous = -1;
    for (int pass = 0; pass < 2; ++pass) {
        phase = pass;
        InvalidateRect(window.hwnd, nullptr, FALSE);
        UpdateWindow(window.hwnd);
        bool ok = false;
        const auto end = realtime::nowMs() + 4000;
        while (realtime::nowMs() < end) {
            pump();
            auto state = engine.next();
            if (state == FrameState::failed) break;
            if (state == FrameState::fresh) {
                auto t = engine.timestampSeconds();
                check(t && *t > previous && std::abs(realtime::nowMs() * .001 - *t) < 2.05, "WGC QPC timestamp");
                previous = *t;
                if (engine.copy({0, 0, w, h}, {w, h}, origin, dest.dc, dest.data, w, {0, 0, w, h}) &&
                    dest.matchesBars()) {
                    check(engine.copy({24, 12, 32, 32}, {w, h}, origin, dest.dc, dest.data, w, {0, 0, 16, 16}),
                          "WGC crop/downsample/row-pitch transfer");
                    check(((dest.data[3 * w + 8] >> 16) & 255) > 180 && ((dest.data[12 * w + 8] >> 8) & 255) > 145,
                          "WGC scaled ROI was inverted or used a packed rather than mapped row pitch");
                    struct MarkerReader final : Reader {
                        WgcCapture& capture;
                        Destination& destination;
                        POINT origin;
                        MarkerReader(WgcCapture& c, Destination& d, POINT p)
                            : capture(c), destination(d), origin(p) {}
                        Image read(Rect area) override {
                            const Rect physical{loginAt.x + area.x - login_out.box.x,
                                                loginAt.y + area.y - login_out.box.y, area.w, area.h};
                            if (!capture.copy(physical, {w, h}, origin, destination.dc, destination.data, w, area))
                                return {};
                            return {destination.data, w, area};
                        }
                    } marker(engine, dest, origin);
                    bool delivered = false;
                    check(loginPageVisible(marker, &delivered) == (phase != 0) && delivered,
                          "slim login gate reused a blank frame or missed the fresh composited marker");
                    ok = true;
                    break;
                }
            }
            Sleep(12);
        }
        check(ok, "WGC fresh synthetic RGB bars or nonclient crop mismatch");
    }
    std::puts("WGC returned two changing YUV-pattern frames with fresh compositor timestamps.");
    if (finalSession) shutdownWgcRuntime(); // the last active instance returns the lease after Close
    return true;
}
template<class T> T function(HMODULE module, const char* name) {
    const auto symbol = module ? GetProcAddress(module, name) : nullptr;
    T result{};
    static_assert(sizeof(result) == sizeof(symbol));
    std::memcpy(&result, &symbol, sizeof(result));
    return result;
}
bool captureOnWorker(bool required, bool sta, bool finalSession) {
    bool captured{};
    std::exception_ptr error;
    std::thread worker([&] {
        const auto ole = sta ? LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : nullptr;
        const auto initialize = function<decltype(&CoInitializeEx)>(ole, "CoInitializeEx");
        const auto uninitialize = function<decltype(&CoUninitialize)>(ole, "CoUninitialize");
        const bool ownsSta = initialize && uninitialize && SUCCEEDED(initialize(nullptr, COINIT_APARTMENTTHREADED));
        try {
            check(!sta || ownsSta, "isolated worker's existing STA");
            captured = checkWgc(required, finalSession);
        } catch (...) { error = std::current_exception(); }
        if (ownsSta) uninitialize();
        if (ole) FreeLibrary(ole);
    });
    worker.join();
    if (error) std::rethrow_exception(error);
    return captured;
}
} // namespace
int main(int argc, char** argv) {
    try {
        const auto originalD3d = GetModuleHandleW(L"d3d11.dll");
        const auto originalCapture = GetModuleHandleW(L"GraphicsCapture.dll");
        const auto originalOle = GetModuleHandleW(L"ole32.dll");
        const auto originalCom = GetModuleHandleW(L"combase.dll");
        {
            WgcCapture unopened;
            WindowBackends foreground;
            check(foreground.prepare(CaptureMode::foreground, nullptr, 0, 0, {}, {}, 0, true) == FrameState::fresh,
                  "default capture mode initialization");
            foreground.reset();
        }
        check(GetModuleHandleW(L"d3d11.dll") == originalD3d, "foreground-only startup loaded D3D11");
        if (argc > 1 && std::string_view(argv[1]) == "--foreground-only") {
            shutdownWgcRuntime();
            check(GetModuleHandleW(L"d3d11.dll") == originalD3d && GetModuleHandleW(L"ole32.dll") == originalOle &&
                  GetModuleHandleW(L"combase.dll") == originalCom && GetModuleHandleW(L"GraphicsCapture.dll") == originalCapture,
                  "cold shutdown loaded COM or capture modules");
            std::printf("Foreground-only startup: d3d11.dll initially %s, no new graphics runtime loaded.\n",
                        originalD3d ? "present" : "absent");
            return 0;
        }
        wchar_t name[60]{};
        std::swprintf(name, std::size(name), L"OkApCapture-%lu", GetCurrentProcessId());
        HDESK desk = CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        check(desk != nullptr, "private desktop");
        HANDLE runner = CreateThread(nullptr, 0, privateThread, desk, 0, nullptr);
        check(runner != nullptr, "private test thread");
        WaitForSingleObject(runner, INFINITE);
        DWORD exit{};
        GetExitCodeThread(runner, &exit);
        CloseHandle(runner);
        CloseDesktop(desk);
        check(!exit, "private window backend regression");
        const bool required = argc > 1 && std::string_view(argv[1]) == "--require-wgc";
        const int cycles = argc > 2 ? std::clamp(std::atoi(argv[2]), 1, 50) : 3;
        for (int i = 0; i < cycles; ++i) {
            const bool last = i + 1 == cycles;
            const bool captured = i % 3 == 0 ? checkWgc(required, last) : captureOnWorker(required, i % 3 == 2, last);
            if (!captured) break;
            check(GetModuleHandleW(L"d3d11.dll") != nullptr, "D3D11 worker code was unloaded during teardown");
        }
        shutdownWgcRuntime();
        std::puts("Window DC and rendered-client regression passed.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Capture regression: %s\n", e.what());
        return 1;
    }
    return 0;
}
