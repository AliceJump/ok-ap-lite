#include "pickup.h"
#include "collection/rules.h"
#include "collection/requirements.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace lite {
namespace {
struct Patch {
    int w, h, channels;
    double means[3], energy;
    const unsigned char* pixels;
};
#define LITE_COLLECTION_PATTERNS
#include "templates.inc"
#undef LITE_COLLECTION_PATTERNS

constexpr Rect keyColumn{1075, 545, 35, 335};
enum class Category { pickup, mining, logging };
struct Target {
    Category category;
    Point keyPos{};
    Image name;
};
Image crop(Image image, Rect r) {
    const Rect box = image.rect;
    if (!image || image.stride < box.w || r.x < box.x || r.y < box.y || r.x + r.w > box.x + box.w ||
        r.y + r.h > box.y + box.h)
        return {};
    return {image.pixels + (r.y - box.y) * image.stride + r.x - box.x, image.stride, r};
}

int gray(std::uint32_t px) {
    return (4899 * ((px >> 16) & 255) + 9617 * ((px >> 8) & 255) + 1868 * (px & 255) + 8192) >> 14;
}
double similarity(const Patch& patch, const std::uint32_t* top, int stride) {
    long long sums[3]{}, squares = 0, dot = 0;
    const auto* ref = patch.pixels;
    for (int y = 0; y < patch.h; ++y) {
        const auto* row = top + y * stride;
        for (int x = 0; x < patch.w; ++x) {
            const auto px = row[x];
            if (patch.channels == 1) {
                const int v = gray(px);
                sums[0] += v;
                squares += v * v;
                dot += v * *ref++;
            } else {
                const int rgb[]{int((px >> 16) & 255), int((px >> 8) & 255), int(px & 255)};
                for (int c = 0; c < 3; ++c) {
                    sums[c] += rgb[c];
                    squares += rgb[c] * rgb[c];
                    dot += rgb[c] * *ref++;
                }
            }
        }
    }
    double cross = static_cast<double>(dot), energy = static_cast<double>(squares);
    for (int c = 0; c < patch.channels; ++c) {
        cross -= sums[c] * patch.means[c];
        energy -= static_cast<double>(sums[c]) * sums[c] / (patch.w * patch.h);
    }
    return energy > 1.e-4 && cross > 0 ? cross / std::sqrt(energy * patch.energy) : 0.;
}
bool matchesIcon(Image area, const Patch& pattern) {
    if (!area || area.rect.w < pattern.w || area.rect.h < pattern.h)
        return false;
    for (int y = 0; y <= area.rect.h - pattern.h; ++y)
        for (int x = 0; x <= area.rect.w - pattern.w; ++x)
            if (similarity(pattern, area.pixels + y * area.stride + x, area.stride) >= .8)
                return true;
    return false;
}

std::optional<Point> keyMatch(Image source, bool requireUnique) {
    auto region = crop(source, keyColumn);
    if (!region)
        return {};
    static_assert(interact_collect_key.channels == 1);
    constexpr int w = keyColumn.w, h = keyColumn.h, pw = interact_collect_key.w, ph = interact_collect_key.h;
    std::array<unsigned char, w * h> values;
    std::array<int, w> columns{}, squareColumns{};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int v = gray(region.pixels[y * region.stride + x]);
            values[y * w + x] = static_cast<unsigned char>(v);
            if (y < ph) {
                columns[x] += v;
                squareColumns[x] += v * v;
            }
        }
    Point best{};
    int minX = w, maxX = -1, minY = h, maxY = -1;
    double maximum = 0;
    for (int y = 0; y <= h - ph; ++y) {
        if (y)
            for (int x = 0; x < w; ++x) {
                const int old = values[(y - 1) * w + x], next = values[(y + ph - 1) * w + x];
                columns[x] += next - old;
                squareColumns[x] += next * next - old * old;
            }
        int sum = 0, squares = 0;
        for (int i = 0; i < pw; ++i) {
            sum += columns[i];
            squares += squareColumns[i];
        }
        for (int x = 0; x <= w - pw; ++x) {
            if (x) {
                sum += columns[x + pw - 1] - columns[x - 1];
                squares += squareColumns[x + pw - 1] - squareColumns[x - 1];
            }
            const double energy = squares - static_cast<double>(sum) * sum / (pw * ph);
            if (energy <= 0)
                continue;
            int dot = 0;
            for (int yy = 0; yy < ph; ++yy) {
                const auto* pixels = values.data() + (y + yy) * w + x;
                const auto* pattern = interact_collect_key.pixels + yy * pw;
                for (int xx = 0; xx < pw; ++xx)
                    dot += pixels[xx] * pattern[xx];
            }
            const double covariance = dot - sum * interact_collect_key.means[0];
            if (covariance <= 0 || covariance * covariance < .64 * interact_collect_key.energy * energy)
                continue;
            if (!requireUnique)
                return Point{keyColumn.x + x + pw / 2, keyColumn.y + y + ph / 2};
            const double score = covariance * covariance / energy;
            if (score > maximum) {
                maximum = score;
                best = {x, y};
            }
            minX = std::min(minX, x);
            maxX = std::max(maxX, x);
            minY = std::min(minY, y);
            maxY = std::max(maxY, y);
        }
    }
    // Greedy overlap suppression leaves a second key exactly when some match
    // lies outside the best match's overlap rectangle.
    if (!maximum || best.x - minX >= pw || maxX - best.x >= pw || best.y - minY >= ph || maxY - best.y >= ph)
        return {};
    return Point{keyColumn.x + best.x + pw / 2, keyColumn.y + best.y + ph / 2};
}
std::optional<Target> selected(Reader& reader, const CollectionOptions& options, bool names) {
    if (!options.pickup && !options.mining && !options.logging)
        return {};
    // A single capture owns the F column, selectable icons, and their names.
    // The highlight can move to another row between independent screenshots.
    const auto image = reader.read({1075, 527, names ? 420 : 138, 375});
    if (!image)
        return {};
    auto key = keyMatch(image, true);
    if (!key)
        return {};
    const auto icon = crop(image, {key->x + 57, key->y - 22, 45, 44});
    const auto name = names ? crop(image, {key->x + 104, key->y - 20, 285, 40}) : Image{};
    if (options.pickup && matchesIcon(icon, interact_collect))
        return Target{Category::pickup, *key, name};
    if (options.mining && matchesIcon(icon, interact_mining))
        return Target{Category::mining, *key, name};
    if (options.logging && matchesIcon(icon, interact_logging))
        return Target{Category::logging, *key, name};
    return {};
}
} // namespace

bool hasPickupPrompt(Reader& reader) {
    return selected(reader, CollectionOptions{}, false).has_value();
}
bool canPickUp(Reader& reader, const CollectionOptions& options, CollectionRecognizer& ocr,
               CollectionLanguage lang, CollectionIssue* issue, Point* outFilteredPoint) {
    if (issue) *issue = CollectionIssue::none;
    if (outFilteredPoint) *outFilteredPoint = {};
    if (!options.pickup && !options.mining && !options.logging)
        return false;
    // Most world frames have no prompt. Keep the transfer to 35×335 there.
    // Positive probes are always revalidated with icons and text in one frame.
    if (!keyMatch(reader.read(keyColumn), false))
        return false;
    const bool needsNames=collection::nameProtectionRequested(options);
    if (!needsNames)
        return selected(reader, options, false).has_value();
#if defined(OKAP_STARTER)
    // The host hands name-protected collection to the verified runtime. A
    // pending handoff or unavailable component must leave the selected item alone.
    if (issue) *issue = CollectionIssue::unavailableOcr;
    return false;
#else
    auto target = selected(reader, options, true);
    if (!target)
        return false;
    const auto& custom = target->category == Category::pickup   ? options.pickupBlacklist
                         : target->category == Category::mining ? options.miningBlacklist
                                                                : options.loggingBlacklist;
    const bool ordinary = target->category == Category::pickup;
    auto rules=collection::ruleState(custom);
    if(rules==collection::RuleState::empty && !(ordinary && options.filterNames))return true;
    if(ordinary && rules!=collection::RuleState::invalid && rules!=collection::RuleState::missing)
        rules=collection::pickupRuleState(lang);
    if(rules==collection::RuleState::missing || rules==collection::RuleState::invalid) {
        if(issue)*issue=rules==collection::RuleState::missing ? CollectionIssue::missingRegex : CollectionIssue::invalidRule;
        return false;
    }
    if (!target->name)
        return false;
    auto result = ocr.read(target->name, lang);
    if(result.status==OcrStatus::unavailable && issue)*issue=CollectionIssue::unavailableOcr;
    if (result.status == OcrStatus::ready && result.lines.size() == 1 && result.lines[0].confidence >= .80) {
        if (collection::acceptsName(result.lines[0].text, custom, lang, ordinary)) return true;
        if (outFilteredPoint) *outFilteredPoint = {target->keyPos.x + 80, target->keyPos.y};
    }
    return false;
#endif
}

} // namespace lite
