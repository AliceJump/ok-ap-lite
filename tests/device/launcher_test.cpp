#include "device/launcher.h"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <cstdio>

namespace {
using namespace lite::device;
namespace fs = std::filesystem;
void check(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
int launches{};
std::wstring argument;
bool fakeStart(const std::wstring& p, const wchar_t* args) {
    ++launches;
    argument = args;
    return supportedExecutable(p);
}
GameWindow window(int w = 1920, int h = 1080) {
    return {reinterpret_cast<HWND>(std::uintptr_t{0x123}), 432, 231, w, h, false};
}
void stateMachine() {
    check(supportedExecutable(L"C:\\test\\AzurPromiliaJP.EXE") && supportedExecutable(L"AzurPromilia.exe") &&
              !supportedExecutable(L"AzurPromiliaLauncher.exe") && !supportedExecutable(L"AzurPromilia.exe.bat"),
          "exact approved executable list");
    LaunchController launch;
    check(launch.begin(0, {}, L"D:\\game\\AzurPromilia.exe", false, fakeStart) && launches == 1 &&
              argument == L"-start=azurpromilia_launcher",
          "ordinary launch arguments");
    check(!launch.begin(1, {}, L"D:\\game\\AzurPromilia.exe", false, fakeStart) && launches == 1,
          "duplicate game launch");
    check(launch.poll(200, window(1280, 720), true, true) == LaunchStage::stabilizing, "splash bypassed min size");
    launch.poll(1000, window(), false, false);
    launch.poll(5000, window(2560, 1440), false, false);
    check(launch.poll(9999, window(2560, 1440), true, true) == LaunchStage::stabilizing,
          "geometry change retained old stability");
    check(launch.poll(10000, window(2560, 1440), false, false) == LaunchStage::deviceReady && launch.wantsFrame(),
          "stable client did not enter capture gate");
    check(launch.poll(10100, window(2560, 1440), true, false) == LaunchStage::login,
          "launched splash bypassed login");
    check(launch.poll(100000, {}, false, false) == LaunchStage::login, "transient disconnect timed out login gate");
    check(launch.poll(100100, window(), true, true) == LaunchStage::ready, "actual login graphic not accepted");
    check(launch.begin(200000, window(), L"", false, fakeStart) && launches == 1,
          "already-connected game relaunched");
    check(launch.poll(200001, window(), true, false) == LaunchStage::ready,
          "existing game improperly required login");
    check(launch.begin(300000, {}, L"C:\\test\\AzurPromiliaJP.exe", true, fakeStart) &&
              argument == L"-dx11 -d3d11 -force-d3d11 -start=azurpromilia_launcher",
          "DX11 argument ordering");
    check(launch.poll(360000, {}, false, false) == LaunchStage::failed, "window did not time out at 60s");
    check(launch.begin(400000, window(), L"", false, fakeStart), "existing game start");
    check(launch.poll(460000, window(), false, false) == LaunchStage::failed, "device readiness timeout");
    check(launch.begin(500000, {}, L"C:\\test\\AzurPromiliaJP.exe", false, fakeStart), "restart after failure");
    launch.poll(500300, window(), false, false);
    launch.poll(505300, window(), true, false);
    launch.cancel();
    check(!launch.pending() && launch.poll(506000, window(), true, true) == LaunchStage::cancelled,
          "cancelled login gate resumed");
}

std::wstring ownFile() {
    std::wstring p(32768, L'\0');
    const auto n = GetModuleFileNameW(nullptr, p.data(), static_cast<DWORD>(p.size()));
    check(n && n < p.size(), "test executable path");
    p.resize(n);
    return p;
}
struct Handle {
    HANDLE h{};
    ~Handle() {
        if (h) CloseHandle(h);
    }
};
int fixture(const wchar_t* token) {
    const auto exe = fs::path(ownFile());
    if (exe.filename() != L"AzurPromiliaJP.exe" || exe.parent_path().filename() != token) return 6;
    const std::wstring base = L"Local\\" + std::wstring(token);
    Handle ready{OpenEventW(EVENT_MODIFY_STATE, FALSE, (base + L"-ready").c_str())};
    Handle end{OpenEventW(SYNCHRONIZE, FALSE, (base + L"-end").c_str())};
    if (!ready.h || !end.h) return 7;
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UnityWndClass";
    if (!RegisterClassW(&wc)) return 8;
    HWND small = CreateWindowW(wc.lpszClassName, L"synthetic small", WS_POPUP, 0, 0, 250, 150, nullptr, nullptr,
                               wc.hInstance, nullptr);
    HWND large = CreateWindowW(wc.lpszClassName, L"synthetic large", WS_POPUP, 0, 0, 1000, 800, nullptr, nullptr,
                               wc.hInstance, nullptr);
    if (!small || !large) return 9;
    ShowWindow(small, SW_SHOWNOACTIVATE);
    ShowWindow(large, SW_SHOWNOACTIVATE);
    std::ofstream file(exe.parent_path() / "window-ids.txt");
    file << reinterpret_cast<std::uintptr_t>(small) << " " << reinterpret_cast<std::uintptr_t>(large);
    file.close();
    SetEvent(ready.h);
    WaitForSingleObject(end.h, 12000);
    DestroyWindow(small);
    DestroyWindow(large);
    return 0;
}
struct SelectionTest {
    fs::path dir;
    std::wstring token;
    HDESK desktop{};
    HWND small{}, large{};
    static DWORD WINAPI verify(void* raw) {
        auto& t = *static_cast<SelectionTest*>(raw);
        if (!SetThreadDesktop(t.desktop)) return 1;
        const auto path = (t.dir / L"AzurPromiliaJP.exe").wstring();
        auto selected = findGameWindow(nullptr, path);
        auto preferred = findGameWindow(t.small, path);
        if (selected.hwnd != t.large || preferred.hwnd != t.small || !selected.pid || selected.width != 1000 ||
            findGameWindow(nullptr, (t.dir / L"AzurPromilia.exe").wstring()))
            return 1;
        return 0;
    }
};
void selection() {
    SelectionTest test;
    test.token =
        L"OkApLaunchProbe-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    test.dir = fs::temp_directory_path() / test.token;
    check(fs::create_directory(test.dir), "isolated fixture directory");
    const auto file = test.dir / L"AzurPromiliaJP.exe", ids = test.dir / L"window-ids.txt";
    fs::copy_file(ownFile(), file);
    HDESK desk = CreateDesktopW(test.token.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    check(desk != nullptr, "private fixture desktop");
    test.desktop = desk;
    const auto base = L"Local\\" + test.token;
    Handle ready{CreateEventW(nullptr, TRUE, FALSE, (base + L"-ready").c_str())},
        end{CreateEventW(nullptr, TRUE, FALSE, (base + L"-end").c_str())};
    PROCESS_INFORMATION child{};
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    start.lpDesktop = test.token.data();
    std::wstring args = L"\"" + file.wstring() + L"\" --fixture " + test.token;
    // This is a copy of this same test executable on a never-switched desktop.
    // No installed game executable is opened by the test.
    const bool started = CreateProcessW(file.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                                        test.dir.c_str(), &start, &child) != FALSE;
    bool okay = false;
    if (started) {
        if (WaitForSingleObject(ready.h, 6000) == WAIT_OBJECT_0) {
            std::uintptr_t s{}, l{};
            std::ifstream f(ids);
            f >> s >> l;
            f.close();
            test.small = reinterpret_cast<HWND>(s);
            test.large = reinterpret_cast<HWND>(l);
            Handle worker{CreateThread(nullptr, 0, SelectionTest::verify, &test, 0, nullptr)};
            if (worker.h) {
                WaitForSingleObject(worker.h, INFINITE);
                DWORD code = 1;
                GetExitCodeThread(worker.h, &code);
                okay = !code;
            }
        }
        SetEvent(end.h);
        WaitForSingleObject(child.hProcess, 5000);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    }
    CloseDesktop(desk);
    std::error_code ec;
    fs::remove(ids, ec);
    fs::remove(file, ec);
    fs::remove(test.dir, ec);
    check(started && okay, "private CN/JP PID/path and preferred-window ranking");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string(argv[1]) == "--fixture") {
            const std::string id = argv[2];
            return fixture(std::wstring(id.begin(), id.end()).c_str());
        }
        stateMachine();
        selection();
        std::puts("CN/JP window selection, launch parameters, stability, 60-second timeout and cancellable login "
                  "gate passed.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Launcher regression: %s\n", e.what());
        return 1;
    }
    return 0;
}
