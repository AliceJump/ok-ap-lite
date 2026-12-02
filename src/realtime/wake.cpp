#include "wake.h"

#include <algorithm>
#include <cstring>

namespace lite::realtime {

namespace {
std::uint64_t interruptTicks() {
    using Query = void(WINAPI*)(PULONGLONG);
    static const Query precise = [] {
        auto fn = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueryInterruptTimePrecise");
        if (!fn) fn = GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "QueryInterruptTimePrecise");
        Query query{};
        static_assert(sizeof(query) == sizeof(fn));
        std::memcpy(&query, &fn, sizeof(query));
        return query;
    }();
    if (!precise) return GetTickCount64()*10000ULL;
    ULONGLONG ticks{};
    precise(&ticks);
    return ticks;
}
}

std::uint64_t nowMs() { return interruptTicks()/10000; }
double nowSeconds() { return interruptTicks()*1e-7; }

bool PreciseWake::arm(unsigned delayMs) {
    const unsigned delay = std::max(1u, delayMs);
    const auto deadline = nowMs() + delay;
    if (armed() && due_ <= deadline) return true;
    if (!timer_) {
        constexpr DWORD highResolutionFlag = 2; // Windows 10 1803+
        constexpr DWORD access = SYNCHRONIZE | TIMER_MODIFY_STATE;
        timer_ = create_(nullptr, nullptr, highResolutionFlag, access);
        high_ = timer_ != nullptr;
        if (!timer_) timer_ = create_(nullptr, nullptr, 0, access);
        if (!timer_) return false;
    }
    LARGE_INTEGER when{};
    when.QuadPart = -static_cast<LONGLONG>(delay) * 10000;
    if (!SetWaitableTimer(timer_, &when, 0, nullptr, nullptr, FALSE)) {
        reset();
        return false;
    }
    due_ = deadline;
    return true;
}

void PreciseWake::reset() {
    if (timer_) {
        CancelWaitableTimer(timer_);
        CloseHandle(timer_);
    }
    timer_ = nullptr;
    due_ = 0;
    high_ = false;
}

Wake PreciseWake::wait(MSG& message) {
    // Sent messages may run a window procedure inside PeekMessage and change
    // or disarm this deadline. Re-check before using the handle again.
    for (;;) {
        if (!armed()) {
            const BOOL result = GetMessageW(&message, nullptr, 0, 0);
            if (result == -1) return Wake::waitFailed;
            return result ? Wake::message : Wake::quit;
        }
        const DWORD result = MsgWaitForMultipleObjectsEx(1, &timer_, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0) {
            due_ = 0;
            return Wake::deadline;
        }
        if (result != WAIT_OBJECT_0 + 1) {
            reset();
            return Wake::waitFailed;
        }
        if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            return message.message == WM_QUIT ? Wake::quit : Wake::message;
    }
}

} // namespace lite::realtime
