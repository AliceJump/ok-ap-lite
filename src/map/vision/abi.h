#pragma once
#include "../../vision.h"

namespace lite::map {
// Native atlas pixels per screen pixel, and the atlas point under the screen origin.
struct View {
    int area{}, inliers{};
    double scale{}, left{}, top{}, residual{};
    int screenWidth{}, screenHeight{};
};
struct Marker {
    double x{}, y{}, yaw{};
};
} // namespace lite::map

// Only PODs cross this optional DLL boundary. Pixel buffers are borrowed for a call.
#if defined(OKAP_BUILD_MAP)
#define OKAP_MAP_API extern "C" __declspec(dllexport)
#else
#define OKAP_MAP_API extern "C"
#endif
OKAP_MAP_API int okap_map_abi();
OKAP_MAP_API void* okap_map_create(bool (*cancelled)(void*), void* user);
OKAP_MAP_API void okap_map_destroy(void* state);
using OkapMapEmit = int (*)(void*, const float* xy, const unsigned char* descriptors, unsigned count);
// The builder calls this for JPEG luminance. The client only reads the precomputed bank.
OKAP_MAP_API int okap_map_compile_reference(const unsigned char* gray, int w, int h, int atlasW, int atlasH,
                                            OkapMapEmit emit, void* user);
OKAP_MAP_API int okap_map_reference(void* state, int area, int atlasW, int atlasH, const unsigned char* bank,
                                    unsigned bytes);
// 1 = registered terrain; 0 = no reliable terrain; -1 = backend/asset failure.
OKAP_MAP_API int okap_map_view(void* state, const lite::Image* image, int area, lite::map::View* out);
OKAP_MAP_API int okap_map_arrow(const lite::Image* image, int offscreen, lite::map::Marker* out);
