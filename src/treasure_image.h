#pragma once

#include "vision.h"

namespace lite {

// All treasure views are on normalized frame coordinates. Refuse a partial
// rail/track when checking disappearance: missing capture is not a blank band.
inline Image treasureCrop(Image image, Rect box) {
    if (!image || image.stride < image.rect.w || box.w <= 0 || box.h <= 0 ||
        box.x < image.rect.x || box.y < image.rect.y ||
        box.x + box.w > image.rect.x + image.rect.w ||
        box.y + box.h > image.rect.y + image.rect.h) return {};
    return {image.pixels + (box.y - image.rect.y) * image.stride + box.x - image.rect.x,
            image.stride, box};
}

} // namespace lite
