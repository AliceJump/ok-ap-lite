#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace lite::device {
struct PrintPolicy {
    bool clientFirst{};
    std::uint64_t retryAfter{};
};
using WindowPrinter = BOOL (WINAPI*)(HWND, HDC, UINT);
// Full-content can report success with a black redirection surface, especially
// on a disconnected/remote desktop. A client-render request targets the same HWND.
bool renderClient(HWND target, HDC memory, std::uint32_t* pixels, std::size_t count, PrintPolicy& policy,
                  std::uint64_t now, WindowPrinter print = PrintWindow);
} // namespace lite::device
