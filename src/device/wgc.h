#pragma once
#include "../vision.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <memory>

namespace lite::device {

enum class FrameState { fresh, pending, failed };

// Call during final host shutdown, outside DllMain, after stopping new capture
// requests. A final in-flight worker balances the MTA lease if it is still using it.
void shutdownWgcRuntime();

// The graphics runtime is loaded on first use. Each session owns its window's
// frame pool, device and textures, and shares one fresh frame across its ROIs.
class WgcCapture {
  public:
    WgcCapture();
    ~WgcCapture();
    WgcCapture(const WgcCapture&) = delete;
    WgcCapture& operator=(const WgcCapture&) = delete;
    bool open(HWND target);
    FrameState next();
    bool copy(Rect source, SIZE client, POINT origin, HDC destination, std::uint32_t* pixels, int stride,
              Rect output);
    std::optional<double> timestampSeconds() const;
    void releasePixels();
    const char* lastOperation() const { return operation_; }
    HRESULT lastResult() const { return result_; }
    void reset();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    const char* operation_{};
    HRESULT result_{S_OK};
};

} // namespace lite::device
