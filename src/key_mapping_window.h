#pragma once

#include "key_mapping.h"

namespace lite {

// Show or focus the singleton native Key Mapping editor window (local WM_KEYDOWN capture, no global hook).
HWND showKeyMappingWindow(HWND owner, KeyMapping& mapping = globalKeyMapping());
HWND keyMappingWindow();
void closeKeyMappingWindow();

} // namespace lite
