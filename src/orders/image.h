#pragma once
#include "observation.h"

namespace lite::orders::image {
int roundPixel(double value);
Rect region(double x1, double y1, double x2, double y2);
Rect ocrRegion(double x1, double y1, double x2, double y2);
std::optional<Tier> badge(Reader& reader, double x, double y);
bool goldButton(Reader& reader, double x, double y);
bool occupiedSocket(Reader& reader, double x, double y);
bool occupiedQueue(Reader& reader, double y);
std::vector<std::pair<int, bool>> sourceRows(Reader& reader);
std::optional<Rect> detailTitle(Reader& reader);
std::optional<std::uint64_t> digest(const Image& image, Rect region);
} // namespace lite::orders::image
