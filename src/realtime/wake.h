#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>

namespace lite::realtime {

std::uint64_t nowMs();
double nowSeconds();
enum class Wake { message, deadline, quit, waitFailed };

// An optional one-shot clock integrated in the existing UI message pump.
// No timer handle, worker thread or system resolution request while idle.
class PreciseWake {
  public:
    using Create = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
    explicit PreciseWake(Create create = CreateWaitableTimerExW) : create_(create) {}
    ~PreciseWake() { reset(); }
    PreciseWake(const PreciseWake&) = delete;
    PreciseWake& operator=(const PreciseWake&) = delete;
    bool arm(unsigned delayMs);
    void reset();
    bool armed() const { return due_ != 0; }
    bool highResolution() const { return high_; }
    Wake wait(MSG& message);

  private:
    HANDLE timer_{};
    std::uint64_t due_{};
    Create create_;
    bool high_{};
};

} // namespace lite::realtime
