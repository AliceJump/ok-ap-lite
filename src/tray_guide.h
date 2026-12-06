#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace lite {

enum class TrayGuideMode { coldLaunch, repeatWake };

struct TrayGuideTarget {
    POINT center{};
    RECT anchor{};
    bool inOverflow{};
};

using TrayGuideArrived = void (*)(void* context);

void showTrayGuide(HWND owner, HICON icon, POINT startCursor, const TrayGuideTarget& target,
                   TrayGuideMode mode, bool showCallout, TrayGuideArrived onArrived = nullptr,
                   void* context = nullptr);
void dismissTrayGuideCallout();
void hideTrayGuide();
bool trayGuideActive();

} // namespace lite
