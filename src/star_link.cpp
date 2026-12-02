#include "star_link.h"

#include <algorithm>
#include <cmath>

namespace lite {
namespace {

// Normalized 1920x1080 coordinates used by StarLinkAssistTask.
constexpr Rect roi = kStarRoi;
constexpr int stride = roi.w + 2;
constexpr int capacity = stride * (roi.h + 2);
static_assert(capacity < 65536);
constexpr std::uint8_t visited = 8;

// Encode the original OpenCV HSV intervals as distinct bits, so morphology
// can close gaps within one color without joining differently colored edges.
std::uint8_t glowColor(std::uint32_t rgb) {
    const int r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255;
    const int high = std::max({r, g, b}), delta = high - std::min({r, g, b});
    if (high < 190 || delta * 255 + high / 2 < 110 * high) return 0;

    int hue = high == r ? g - b : high == g ? 2 * delta + b - r : 4 * delta + r - g;
    if (hue < 0) hue += 6 * delta;
    hue = (30 * hue + delta / 2) / delta;
    if (hue <= 14 || hue >= 160) return 1;
    if (hue <= 34) return 2;
    return hue <= 95 ? 4 : 0;
}

bool buildMask(const Image& image, StarLinkState& state, const StarOptions& options) {
    int enabled = (options.red ? 1 : 0) | (options.yellow ? 2 : 0) | (options.green ? 4 : 0);
    if (!enabled) enabled = 7; // The upstream task treats an empty selection as all colors.
    auto& mask = state.mask;
    mask.resize(capacity);
    bool found = false;
    for (int y = 0; y < roi.h; ++y) {
        for (int x = 0; x < roi.w; ++x) {
            const auto color = glowColor(image.at(roi.x + x, roi.y + y)) & enabled;
            mask[(y + 1) * stride + x + 1] = color;
            found |= color != 0;
        }
    }
    if (!found) return false;

    // A cross is the 3x3 elliptical kernel. Outside the ROI, dilation
    // sees zero and erosion sees all color bits, matching OpenCV's borders.
    auto& dilated = state.dilated;
    dilated.resize(capacity, 0xff);
    for (int y = 1; y <= roi.h; ++y) {
        for (int i = y * stride + 1; i <= y * stride + roi.w; ++i) {
            dilated[i] = mask[i] | mask[i - 1] | mask[i + 1] | mask[i - stride] | mask[i + stride];
        }
    }
    for (int y = 1; y <= roi.h; ++y) {
        for (int i = y * stride + 1; i <= y * stride + roi.w; ++i) {
            mask[i] = dilated[i] & dilated[i - 1] & dilated[i + 1] & dilated[i - stride] & dilated[i + stride];
        }
    }
    return true;
}

void collectComponent(StarLinkState& state, int first) {
    constexpr int neighbors[]{-stride-1, -stride, -stride+1, -1, 1, stride-1, stride, stride+1};
    auto& component = state.component;
    component.clear();
    component.push_back(static_cast<std::uint16_t>(first));
    state.mask[first] |= visited;
    for (std::size_t head = 0; head < component.size(); ++head) {
        for (int offset : neighbors) {
            int next = component[head] + offset;
            if (state.mask[next] && !(state.mask[next] & visited)) {
                state.mask[next] |= visited;
                component.push_back(static_cast<std::uint16_t>(next));
            }
        }
    }
}

// Test whether a component contains a filled disk wider than an arc band.
// Thin bands fail the four axial samples immediately. Only candidates with
// thick interiors need the exact disk scan, avoiding a full distance map.
bool tooThick(const StarLinkState& state, double maxThickness) {
    const int reach = static_cast<int>(maxThickness);
    const double limitSquared = maxThickness * maxThickness;
    for (int i : state.component) {
        int x = i % stride, y = i / stride;
        // As with cv::distanceTransform, only zeros inside the ROI count.
        auto marked = [&](int dx, int dy) {
            int px = x + dx, py = y + dy;
            return px < 1 || px > roi.w || py < 1 || py > roi.h || (state.mask[py * stride + px] & visited);
        };
        if (!marked(-reach, 0) || !marked(reach, 0) || !marked(0, -reach) || !marked(0, reach)) continue;
        bool solid = true;
        for (int dy = -reach; dy <= reach && solid; ++dy) {
            int width = static_cast<int>(std::sqrt(limitSquared - dy * dy));
            for (int dx = -width; dx <= width; ++dx) {
                if (!marked(dx, dy)) {
                    solid = false;
                    break;
                }
            }
        }
        if (solid) return true;
    }
    return false;
}

struct Detection {
    Rect box{};
    double score = 0;
    int color = 0;
    bool isArc = false;
    double radius{}, residual{};
};

void fitComponent(const StarLinkState& state, const StarOptions& options, Detection& best) {
    const double n = static_cast<double>(state.component.size());
    if (n < std::max(20, options.minArea)) return;

    // Center the normal equations for x*x + y*y = 2*cx*x + 2*cy*y + c.
    double sumX = 0, sumY = 0, sumXX = 0, sumYY = 0, sumXY = 0, sumXQ = 0, sumYQ = 0;
    int minX = roi.w, minY = roi.h, maxX = 0, maxY = 0;
    for (int i : state.component) {
        const int x = i % stride - 1, y = i / stride - 1;
        const int q = x * x + y * y;
        sumX += x; sumY += y;
        sumXX += x * x; sumYY += y * y; sumXY += x * y;
        sumXQ += x * q; sumYQ += y * q;
        minX = std::min(minX, x); maxX = std::max(maxX, x);
        minY = std::min(minY, y); maxY = std::max(maxY, y);
    }
    const int w = maxX - minX + 1, h = maxY - minY + 1;
    if (w * w + h * h < 40 * 40) return;

    const double mx = sumX / n, my = sumY / n, q = sumXX + sumYY;
    const double xx = sumXX - mx * sumX, yy = sumYY - my * sumY, xy = sumXY - mx * sumY;
    const double xq = sumXQ - mx * q, yq = sumYQ - my * q;
    const double det = xx * yy - xy * xy;
    if (det <= 0) return;
    const double cx = (xq * yy - yq * xy) / (2 * det), cy = (yq * xx - xq * xy) / (2 * det);
    const double r2 = (xx + yy) / n + (cx - mx) * (cx - mx) + (cy - my) * (cy - my);
    if (r2 < 30 * 30 || r2 > 90 * 90) return;
    const double radius = std::sqrt(r2);

    double residual = 0;
    for (int i : state.component) {
        const double dx = (i % stride - 1) - cx, dy = (i / stride - 1) - cy;
        residual += std::abs(std::sqrt(dx * dx + dy * dy) - radius);
    }
    residual /= n;
    const bool onCircle = residual <= std::min(6.0, 0.12 * radius);
    if (onCircle && (cx < 0 || cx >= roi.w || cy < 0 || cy >= roi.h)) return;
    const bool arc = onCircle && !tooThick(state, 0.35 * radius);
    // Even in blob mode radius, span and area still apply; any valid arc
    // takes precedence over a blob, as in GlowTargetDetector.analyze().
    if (!arc && (options.requireArc || best.isArc)) return;
    const double score = n / (1.0 + residual);
    if (arc == best.isArc && score <= best.score) return;
    int green = 0, yellow = 0, red = 0;
    for (int i : state.component) {
        green += (state.mask[i] & 4) != 0;
        yellow += (state.mask[i] & 2) != 0;
        red += (state.mask[i] & 1) != 0;
    }
    // Match upstream green/yellow/red tie breaking and its rounded Box.
    const int color = green >= std::max(yellow, red) ? 4 : yellow >= red ? 2 : 1;
    const int side = static_cast<int>(std::nearbyint(2 * radius));
    best = {{roi.x + static_cast<int>(std::nearbyint(cx - radius)),
             roi.y + static_cast<int>(std::nearbyint(cy - radius)), side, side}, score, color, arc, radius, residual};
}

} // namespace

std::optional<Point> starLinkStep(Reader& reader, StarLinkState& state, std::uint64_t now, const StarOptions& options) {
    state.targetBox.reset();
    state.detectedColor = 0;
    state.detectedArc = false;
    state.inScene = findTemplate(reader, "star_link_icon").has_value();
    if (!state.inScene) {
        state.streak = 0;
        return {};
    }
    const bool cooling = state.lastClick && now - *state.lastClick < static_cast<std::uint64_t>(options.cooldownMs);
    // Multi-frame confirmation needs fresh observations even while cooling.
    if (cooling && options.hitFrames == 1 && !options.drawDebug) return {};

    Image image = reader.read(roi);
    if (!image.pixels || image.stride < roi.w || image.rect.x != roi.x || image.rect.y != roi.y ||
        image.rect.w != roi.w || image.rect.h != roi.h || !buildMask(image, state, options)) {
        state.streak = 0;
        return {};
    }

    Detection best;
    for (int y = 1; y <= roi.h; ++y) {
        for (int i = y * stride + 1; i <= y * stride + roi.w; ++i) {
            if (!state.mask[i] || (state.mask[i] & visited)) continue;
            collectComponent(state, i);
            fitComponent(state, options, best);
        }
    }
    if (!best.color) {
        state.streak = 0;
        return {};
    }
    state.targetBox = best.box;
    state.detectedColor = best.color;
    state.detectedArc = best.isArc;
    state.radius = best.radius; state.residual = best.residual;
    if (state.streak < options.hitFrames) ++state.streak;
    if (cooling || state.streak < options.hitFrames) return {};
    state.lastClick = now;
    return Point{static_cast<int>(std::nearbyint(best.box.x + best.box.w / 2.0)),
                 static_cast<int>(std::nearbyint(best.box.y + best.box.h / 2.0))};
}

} // namespace lite
