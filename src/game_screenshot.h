#pragma once
#include "vision.h"
#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace lite {
struct ScreenshotBox {
    Rect rect{};
    std::string feature; // stable detector ID; never an OCR result or account name
    double confidence{};
    std::array<int, 4> color{{255, 0, 0, 255}};
};
Rect screenshotUidMask(int width, int height);
std::array<Rect,3> screenshotPrivacyMasks(int width,int height,bool loginScreen);
std::vector<ScreenshotBox> physicalScreenshotBoxes(const std::vector<ScreenshotBox>& reference, int width, int height);
// path points to the final PNG. The image is copied before masking, leaving recognition pixels untouched.
// Login/account-selection screenshots additionally mask the username panel. Boxes use frame-local coordinates.
bool saveGamePng(const std::filesystem::path& path, const Image& image, bool loginScreen = false,
                 const std::vector<ScreenshotBox>& boxes = {});
} // namespace lite
