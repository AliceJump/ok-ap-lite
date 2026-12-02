#pragma once
#include "../vision.h"

namespace lite::device {
// The startup gate uses just the upstream login_out marker. captured is false
// when the selected reader did not deliver its full small region.
bool loginPageVisible(Reader& reader, bool* captured = nullptr);
std::optional<Rect> findAccountSwitch(Reader& reader);
// Detect the two login states and account chooser on the actual photo. The
// baseline detector requires no optional component or separate vision runtime.
bool maskLoginPanel(const Image& physical);
} // namespace lite::device
