#include "realtime/rhythm_guard.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
using namespace lite::realtime;
void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
struct Handle {
    HANDLE h{};
    ~Handle() {
        if (h) CloseHandle(h);
    }
};
struct TestPort final : NotePort {
    std::atomic<bool> foreground{true}, rejectD{};
    std::atomic<unsigned> downsA{}, downsD{}, upsA{}, upsD{};
    std::atomic<std::uint64_t> releasedAt{};
    bool focused(Target) const override { return foreground; }
    WORD down(Target, WORD key) override {
        if (key == 'D' && rejectD) return 0;
        if (key == 'A')
            ++downsA;
        else if (key == 'D')
            ++downsD;
        return key;
    }
    void up(Target, WORD key, WORD scan) override {
        if (scan != key) std::terminate();
        if (key == 'A')
            ++upsA;
        else if (key == 'D')
            ++upsD;
        releasedAt = nowMs();
    }
};
Target target() { return {reinterpret_cast<HWND>(std::uintptr_t{71}), 7, 11}; }

HANDLE WINAPI lowOnly(LPSECURITY_ATTRIBUTES a, LPCWSTR n, DWORD flags, DWORD access) {
    if (flags & 2) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    return CreateWaitableTimerExW(a, n, flags, access);
}
HANDLE WINAPI none(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD) { return nullptr; }

void timers() {
    MSG message{};
    PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
    for (auto create : {PreciseWake::Create(CreateWaitableTimerExW), PreciseWake::Create(lowOnly)}) {
        PreciseWake timer(create);
        require(!timer.armed(), "idle process owns a running deadline");
        require(timer.arm(8) && timer.arm(200), "timer could not be armed");
        const auto began = nowMs();
        require(timer.wait(message) == Wake::deadline && !timer.armed() && nowMs() - began < 125,
                "an existing short deadline was postponed");
        require(timer.arm(400), "cannot rearm one-shot");
        require(PostThreadMessageW(GetCurrentThreadId(), WM_APP + 5, 0, 0) != FALSE, "post test message");
        require(timer.wait(message) == Wake::message && message.message == WM_APP + 5 && timer.armed(),
                "armed timer swallowed a UI message");
        timer.reset();
        require(!timer.armed() && !timer.highResolution(), "timer not released on idle");
    }
    PreciseWake failed(none);
    require(!failed.arm(2) && !failed.armed(), "unsupported timer did not expose fallback");
}

void normal() {
    TestPort port, fail;
    RhythmGuard guard;
    require(guard.apply(target(), 0, nowMs(), port) && !guard.active(), "silent song started a thread");
    require(guard.apply(target(), 1, nowMs(), port) && guard.apply(target(), 3, nowMs(), port) &&
                guard.apply(target(), 2, nowMs(), port) && guard.apply(target(), 0, nowMs(), port),
            "chord reconciliation");
    guard.stop();
    require(port.downsA == 1 && port.downsD == 1 && port.upsA == 1 && port.upsD == 1,
            "duplicate or unbalanced edges");
    fail.rejectD = true;
    require(!guard.apply(target(), 3, nowMs(), fail), "failed second key accepted a purple note");
    guard.stop();
    require(fail.downsA == 1 && fail.upsA == 1 && fail.downsD == 0 && fail.upsD == 0,
            "partial chord left an owned key");
}

struct Ui {
    RhythmGuard guard;
    TestPort port;
    Handle ready{CreateEventW(nullptr, TRUE, FALSE, nullptr)}, resume{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::uint64_t frame{};
    std::atomic<bool> pressed{}, survived{};
    static DWORD WINAPI run(void* p) {
        auto& app = *static_cast<Ui*>(p);
        app.frame = nowMs();
        app.pressed = app.guard.apply(target(), 3, app.frame, app.port);
        SetEvent(app.ready.h);
        WaitForSingleObject(app.resume.h, INFINITE);
        app.survived = app.guard.apply(target(), 3, nowMs(), app.port);
        app.guard.stop();
        return 0;
    }
};

void suspendOrBlur(bool blur) {
    Ui app;
    Handle ui{CreateThread(nullptr, 0, Ui::run, &app, 0, nullptr)};
    require(ui.h && WaitForSingleObject(app.ready.h, 2000) == WAIT_OBJECT_0 && app.pressed,
            "isolated UI thread could not acquire the chord");
    require(SuspendThread(ui.h) != DWORD(-1), "could not suspend our isolated UI thread");
    if (blur) app.port.foreground = false;
    // Wait for both releases before resuming. Only the mock port receives them.
    const auto end = nowMs() + 1500;
    while ((!app.port.upsA || !app.port.upsD) && nowMs() < end)
        Sleep(1);
    const auto release = app.port.releasedAt.load();
    ResumeThread(ui.h);
    SetEvent(app.resume.h);
    require(WaitForSingleObject(ui.h, 3000) == WAIT_OBJECT_0, "isolated UI thread failed to resume");
    require(!app.survived && app.port.downsA == 1 && app.port.downsD == 1 && app.port.upsA == 1 && app.port.upsD == 1,
            "suspended UI recovered a cancelled chord or double-released");
    const auto elapsed = release - app.frame;
    std::printf("Suspended UI, %s: both synthetic ups in %llu ms.\n", blur ? "focus lost" : "capture stalled",
                static_cast<unsigned long long>(elapsed));
    // Timer dispatch is not a hard real-time OS guarantee; a busy CI VM may
    // delay delivery beyond the scheduled 750ms upper bound by one OS tick.
    require(elapsed <= (blur ? 150u : 766u), "independent watchdog missed its release window");
}
} // namespace

int main() {
    try {
        timers();
        normal();
        suspendOrBlur(false);
        suspendOrBlur(true);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Realtime regression: %s\n", e.what());
        return 1;
    }
    return 0;
}
