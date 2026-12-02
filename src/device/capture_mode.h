#pragma once
namespace lite::device {

// Foreground remains the lightweight default for the tray edition. Automatic
// follows the upstream backend priority, starting with Windows Graphics Capture.
enum class CaptureMode : int { foreground = 0, automatic = 1, wgc = 2, bitBlt = 3, renderFull = 4 };

} // namespace lite::device
