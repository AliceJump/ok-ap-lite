#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>

namespace lite::picker {
enum class Kind : unsigned { executable, package, archive, folder };
constexpr HRESULT cancelled = HRESULT_FROM_WIN32(ERROR_CANCELLED);
// path is the initial suggestion and changes only after a completed selection.
HRESULT choose(HWND owner, Kind kind, const wchar_t* title, std::wstring& path);
// The EXE checks its private argument before initializing the tray or loading any components.
bool dispatch(const wchar_t* tail, int& exitCode);
DWORD activeProcess();
} // namespace lite::picker
