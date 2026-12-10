#include "rhythm_guard.h"
#include "../key_mapping.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <new>

namespace lite::realtime {
namespace {
bool sameObject(Target target) {
    DWORD id{};
    return target.window && target.thread && GetWindowThreadProcessId(target.window, &id) == target.thread &&
           id == target.pid;
}

bool hardwareScan(WORD scan, bool down, bool extended = false) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wScan = scan;
    input.ki.dwFlags = KEYEVENTF_SCANCODE | (extended ? KEYEVENTF_EXTENDEDKEY : 0u) | (down ? 0u : KEYEVENTF_KEYUP);
    return scan && SendInput(1, &input, sizeof(input)) == 1;
}

class WindowsNotes final : public NotePort {
  public:
    bool focused(Target t) const override {
        if (!sameObject(t) || GetForegroundWindow() != t.window || !IsWindowVisible(t.window) || IsIconic(t.window))
            return false;
        for (int modifier : {VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN})
            if (GetAsyncKeyState(modifier) & 0x8000) return false;
        GUITHREADINFO info{};
        info.cbSize = sizeof(info);
        return GetGUIThreadInfo(t.thread, &info) && !info.hwndCaret &&
               (!info.hwndFocus || info.hwndFocus == t.window) &&
               !(info.flags & (GUI_INMENUMODE | GUI_INMOVESIZE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE));
    }
    WORD down(Target t, WORD key) override {
        const WORD targetKey = globalKeyMapping().resolveVk(key);
        if (!focused(t) || (GetAsyncKeyState(targetKey) & 0x8000)) return 0;
        bool extended = false;
        const WORD scan = scanCodeForVk(targetKey, GetKeyboardLayout(t.thread), extended);
        if (GetForegroundWindow() != t.window || !hardwareScan(scan, true, extended)) return 0;
        return static_cast<WORD>(scan | (extended ? 0x0100u : 0u));
    }
    void up(Target t, WORD key, WORD packedScan) override {
        const WORD scan = static_cast<WORD>(packedScan & 0x00ffu);
        const bool extended = (packedScan & 0x0100u) != 0;
        const WORD targetKey = globalKeyMapping().resolveVk(key);
        const bool foreground = GetForegroundWindow() == t.window;
        const bool sent = hardwareScan(scan, false, extended);
        if ((!sent || !foreground) && sameObject(t)) {
            const auto bits = static_cast<LPARAM>(0xc0000001u | (DWORD(scan) << 16) |
                                                  (extended ? 0x01000000u : 0u));
            PostMessageW(t.window, WM_KEYUP, targetKey, bits);
        }
    }
};

struct Handle {
    HANDLE value{};
    ~Handle() {
        if (value) CloseHandle(value);
    }
    operator HANDLE() const { return value; }
};
constexpr std::array<WORD, 2> notes{'A', 'D'};
} // namespace

NotePort& windowsNotes() {
    static WindowsNotes port;
    return port;
}

struct RhythmGuard::Impl {
    Target target;
    NotePort& port;
    Handle stopEvent, work, ack, timer, thread;
    bool highResolution{};
    std::atomic<unsigned> wanted{}, request{}, completed{}, actual{};
    std::atomic<std::uint64_t> lastFrame{};
    std::atomic<bool> cancelled{};
    std::array<WORD, 2> scans{}; // accessed on the worker only

    Impl(Target t, NotePort& p) : target(t), port(p) {}
    bool start() {
        stopEvent.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        work.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        ack.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!stopEvent || !work || !ack) return false;
        timer.value = CreateWaitableTimerExW(nullptr, nullptr, 2, SYNCHRONIZE | TIMER_MODIFY_STATE);
        highResolution = timer.value != nullptr;
        if (!timer) timer.value = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        thread.value = CreateThread(nullptr, 0, run, this, 0, nullptr);
        return thread.value != nullptr;
    }
    ~Impl() {
        if (thread) {
            SetEvent(stopEvent);
            WaitForSingleObject(thread, INFINITE);
        }
    }
    static DWORD WINAPI run(void* user) {
        auto& self = *static_cast<Impl*>(user);
        try {
            self.monitor();
        } catch (...) {
            self.cancelled.store(true);
        }
        self.releaseAll();
        SetEvent(self.ack);
        return 0;
    }
    void release(unsigned i) {
        if (!scans[i]) return;
        const auto scan = scans[i];
        scans[i] = 0;
        port.up(target, notes[i], scan);
    }
    void releaseAll() {
        for (unsigned i = 0; i < notes.size(); ++i)
            release(i);
        actual.store(0);
    }
    bool reconcile(unsigned desired) {
        for (unsigned i = 0; i < notes.size(); ++i)
            if (!(desired & (1u << i))) release(i);
        for (unsigned i = 0; i < notes.size(); ++i)
            if ((desired & (1u << i)) && !scans[i]) {
                if (WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0 || !port.focused(target)) return false;
                scans[i] = port.down(target, notes[i]);
                if (!scans[i]) return false;
            }
        actual.store(desired);
        return true;
    }
    void monitor() {
        for (;;) {
            if (WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0) return;
            const auto sequence = request.load();
            const bool changed = sequence != completed.load();
            const unsigned desired = wanted.load();
            const auto frame = lastFrame.load(), now = nowMs();
            // Wake just ahead of 750ms to allow the native up event to be
            // dispatched by the bound, including on legacy coarse timers.
            const unsigned margin = highResolution ? 2 : 16;
            const auto deadline = frame + 750 - margin;
            if ((desired || actual.load()) &&
                (!frame || frame > now + 16 || now >= deadline || !port.focused(target))) {
                cancelled.store(true);
                return;
            }
            if (changed) {
                if (!reconcile(desired)) {
                    cancelled.store(true);
                    return;
                }
                completed.store(sequence);
                SetEvent(ack);
            }
            HANDLE handles[]{stopEvent, work, timer};
            DWORD count = 2, timeout = INFINITE;
            if (actual.load()) {
                timeout = static_cast<DWORD>(std::min<std::uint64_t>(20, std::max<std::uint64_t>(1, deadline - now)));
                LARGE_INTEGER when{};
                when.QuadPart = -static_cast<LONGLONG>(timeout) * 10000;
                if (timer && SetWaitableTimer(timer, &when, 0, nullptr, nullptr, FALSE)) {
                    count = 3;
                    timeout = INFINITE;
                }
            }
            const auto signaled = WaitForMultipleObjects(count, handles, FALSE, timeout);
            if (signaled == WAIT_OBJECT_0) return;
            if (signaled == WAIT_FAILED) {
                cancelled.store(true);
                return;
            }
        }
    }
};

RhythmGuard::RhythmGuard() = default;
RhythmGuard::~RhythmGuard() = default;
void RhythmGuard::stop() { session_.reset(); }

bool RhythmGuard::apply(Target target, unsigned mask, std::uint64_t time, NotePort& port) {
    mask &= 3u;
    if (session_ && (session_->target.window != target.window || session_->target.pid != target.pid ||
                     session_->target.thread != target.thread || &session_->port != &port))
        stop();
    if (!session_) {
        if (!mask) return true;
        auto session = std::unique_ptr<Impl>(new (std::nothrow) Impl(target, port));
        if (!session || !session->start()) return false;
        session_ = std::move(session);
    }
    auto& s = *session_;
    if (s.cancelled.load()) return false;
    if (time > s.lastFrame.load()) s.lastFrame.store(time);
    if (s.actual.load() == mask) return true;
    s.wanted.store(mask);
    const unsigned sequence = s.request.fetch_add(1) + 1;
    SetEvent(s.work);
    while (s.completed.load() != sequence && !s.cancelled.load()) {
        // A failed native send never leaves an untracked chord. The worker
        // continues to own every confirmed edge if this caller stops running.
        if (WaitForSingleObject(s.ack, 150) != WAIT_OBJECT_0) {
            s.cancelled.store(true);
            SetEvent(s.stopEvent);
            return false;
        }
    }
    return !s.cancelled.load();
}

} // namespace lite::realtime
