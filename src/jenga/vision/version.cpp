#include <opencv2/core/utility.hpp>
#include <opencv2/core/version.hpp>

namespace {
#include "vision_notices.inc"
}

extern "C" __declspec(dllexport) const char* okap_vision_notices() noexcept { return notices; }

extern "C" __declspec(dllexport) int okap_vision_abi() noexcept {
    static_assert(CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR == 12);
    try {
        // The foreground scheduler runs one visual task at a time. A
        // process-wide pool would outlive the task and complicate unloading.
        static const bool ready = [] {
            cv::setNumThreads(1);
            return true;
        }();
        return ready ? 1 : 0;
    } catch (...) {
        return 0;
    }
}
