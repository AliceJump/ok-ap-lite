#pragma once

#include "types.h"

namespace lite::jenga {

using CreateDetector = void* (*)();
using DestroyDetector = void (*)(void*);
using ResetDetector = void (*)(void*, int);
using SetScale = void (*)(void*, double);
// Negative values report a capture/processing error. Zero means no detection.
using Detect = int (*)(void*, const std::uint32_t*, int width, int height, int stride, Observation*);
using Placement = int (*)(void*, const std::uint32_t*, int width, int height, int stride);
using Remember = int (*)(void*, const std::uint32_t*, int width, int height, int stride, const Piece*);
using Learn = int (*)(void*, int confirmed);

using CreatePlayer = void* (*)();
using DestroyPlayer = void (*)(void*);
using UpdatePlayer = int (*)(void*, const Observation*, double observed, double now, double inputLead, Prediction*,
                             double* pixelsPerUnit);
using ReleasePlayer = void (*)(void*, double now, const Piece*);
using ConfirmPlayer = void (*)(void*);

} // namespace lite::jenga
