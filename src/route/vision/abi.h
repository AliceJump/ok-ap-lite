#pragma once
#include "../../vision.h"

#if defined(OKAP_BUILD_ROUTE)
#define OKAP_ROUTE_API extern "C" __declspec(dllexport)
#else
#define OKAP_ROUTE_API extern "C"
#endif

// Only PODs cross this optional DLL boundary.
OKAP_ROUTE_API int okap_route_abi();
OKAP_ROUTE_API int okap_route_minimap_heading(const lite::Image* image, int camera, double* outHeading);
OKAP_ROUTE_API void* okap_route_locator_create(const unsigned char* refGray, int refW, int refH, int atlasW, int atlasH,
                                               double sceneWidth, double offsetX, double offsetY, double rotationDeg);
OKAP_ROUTE_API void okap_route_locator_destroy(void* state);
OKAP_ROUTE_API void okap_route_locator_reset(void* state, double worldX, double worldZ, int clearScale);
OKAP_ROUTE_API int okap_route_locator_locate(void* state, const lite::Image* image, int radius, double* outWorldX,
                                             double* outWorldZ);
OKAP_ROUTE_API int okap_route_scene_image(const lite::Image* frame, unsigned char* outGray480x270);
OKAP_ROUTE_API void* okap_route_scenery_create(const unsigned char* gray480x270);
OKAP_ROUTE_API void okap_route_scenery_destroy(void* scenery);
OKAP_ROUTE_API void* okap_route_scenery_match(const void* referenceScenery, const void* currentScenery, double* outRotX,
                                              double* outRotY, double* outParallax);
OKAP_ROUTE_API int okap_route_match_vertical_steps(const void* anchorMatch, const void* afterMatch, double* outFraction);
OKAP_ROUTE_API void okap_route_match_destroy(void* match);
