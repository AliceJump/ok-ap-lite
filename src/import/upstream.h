#pragma once

#include <windows.h>

namespace lite::upstream {
enum class ImportResult { cancelled, unchanged, applied, failed };
ImportResult importFromUpstream(HWND owner);
} // namespace lite::upstream
