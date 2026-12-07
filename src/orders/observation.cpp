#include "observation.h"
#include "image.h"
#include "names.h"
#include <algorithm>
#include <cmath>

namespace lite::orders {
namespace {
constexpr int width = 1920, height = 1080;
using image::ocrRegion;
using image::roundPixel;
Point middle(const daily::TextHit& hit) {
    return {roundPixel(hit.box.x + hit.box.w * .5), roundPixel(hit.box.y + hit.box.h * .5)};
}
bool equal(Rect a, Rect b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }
} // namespace
bool Observation::board() const { return bool(frame_.find("home_order_sell")); }
std::vector<daily::TextHit> Observation::words(Rect area) const {
    std::optional<std::uint64_t> fingerprint;
    if (cache_) {
        const auto found = std::find_if(cache_->entries_.begin(), cache_->entries_.end(),
                                        [&](const auto& e) { return equal(e.region, area); });
        if (found != cache_->entries_.end()) {
            fingerprint = image::digest(frame_.pixels().read(area), area);
            if (!fingerprint)
                return {};
            if (found->digest == *fingerprint)
                return found->words;
            cache_->entries_.erase(found);
        }
    }
    // NativeFrame propagates pending/unavailable; neither is stored as an empty successful reading.
    auto result = frame_.ocrExact(area);
    result.erase(std::remove_if(result.begin(), result.end(),
                                [](const auto& hit) {
                                    return !std::isfinite(hit.confidence) || hit.confidence < .55 ||
                                           hit.text.empty() || hit.box.w <= 0 || hit.box.h <= 0;
                                }),
                 result.end());
    if (cache_) {
        // On a cache miss, OCR can spend multiple ticks loading/inferencing.
        // Scan the pixels just once after it actually produces words.
        if (!fingerprint)
            fingerprint = image::digest(frame_.pixels().read(area), area);
        if (!fingerprint)
            return {};
        if (cache_->entries_.size() == 24)
            cache_->entries_.erase(cache_->entries_.begin());
        cache_->entries_.push_back({area, *fingerprint, result});
    }
    return result;
}
std::wstring Observation::text(Rect area) const {
    auto hits = words(area);
    std::stable_sort(hits.begin(), hits.end(),
                     [](const auto& a, const auto& b) { return middle(a).x < middle(b).x; });
    std::wstring combined;
    for (const auto& hit : hits)
        combined += hit.text;
    return names::clean(combined);
}
std::optional<int> Observation::boardCount() const {
    return names::orderedCount(text(ocrRegion(.552, .080, .744, .126)));
}
std::vector<Card> Observation::cards(int step) const {
    const auto seen = words(ocrRegion(.323, .145, .967, .856));
    std::vector<const daily::TextHit*> byX;
    byX.reserve(seen.size());
    for (const auto& hit : seen)
        byX.push_back(&hit);
    std::stable_sort(byX.begin(), byX.end(),
                     [](const auto* a, const auto* b) { return middle(*a).x < middle(*b).x; });
    std::vector<Card> result;
    for (const auto& hit : seen) {
        const auto amount = names::ratio(hit.text);
        if (!amount)
            continue;
        const auto point = middle(hit);
        const double x = double(point.x) / width, y = double(point.y) / height, badgeY = y - .164,
                     buttonY = y + .081;
        if (badgeY - .009 < .145 || buttonY + .007 > .856)
            continue;
        const auto column = roundPixel((x - .413) / .158);
        if (column < 0 || column >= 4)
            continue;
        std::wstring label, title;
        for (const auto* candidate : byX) {
            const auto c = middle(*candidate);
            if (std::abs(double(c.x) / width - x) >= .072)
                continue;
            const auto dy = double(c.y) / height - badgeY;
            if (std::abs(dy) < .011)
                label += candidate->text;
            if (dy > .019 && dy < .044)
                title += candidate->text;
        }
        const auto printed = names::tier(label);
        const auto color = image::badge(frame_.pixels(), x - .005, badgeY);
        if (printed && color && *printed != *color)
            continue;
        const auto tier = printed ? printed : color;
        auto name = names::item(title);
        if (!tier || name.empty())
            continue;
        const auto have = names::integer(amount->stock);
        const bool ready = have && *have >= amount->total && image::goldButton(frame_.pixels(), x, buttonY);
        result.push_back({std::move(name),
                          *tier,
                          column,
                          amount->total,
                          ready,
                          {point.x, roundPixel((y - .037) * height)},
                          {point.x, roundPixel(buttonY * height)},
                          step});
    }
    return result;
}
std::optional<std::pair<std::wstring, int>> Observation::detailIdentity() const {
    const auto r = image::detailTitle(frame_.pixels());
    if (!r)
        return {};
    auto name = names::item(text(*r));
    auto stock = text(ocrRegion(.202, .329, .337, .359));
    stock.erase(std::remove(stock.begin(), stock.end(), L','), stock.end());
    const auto owned = names::integer(stock);
    if (name.empty() || !owned)
        return {};
    return std::make_pair(std::move(name), *owned);
}
std::vector<SourceRow> Observation::sources() const {
    std::vector<SourceRow> result;
    for (const auto& [y, enabled] : image::sourceRows(frame_.pixels())) {
        const auto row = double(y) / height;
        auto label = text(ocrRegion(.432, row - .019, .735, row + .019));
        const auto first = label.find_first_not_of(L"♧◊◇");
        if (first != 0)
            label.erase(0, first);
        result.push_back({names::building(label), y, enabled, names::external(label)});
    }
    return result;
}
std::pair<std::wstring, std::wstring> Observation::workshopNames() const {
    auto building = names::item(text(ocrRegion(.044, .144, .221, .197)));
    auto item = names::item(text(ocrRegion(.657, .185, .759, .226)));
    return {std::move(building), std::move(item)};
}
std::optional<int> Observation::quantity() const { return names::integer(text(ocrRegion(.730, .747, .797, .789))); }
std::optional<int> Observation::workshopStock() const {
    return names::trailingStock(text(ocrRegion(.657, .220, .759, .259)));
}
std::optional<std::vector<Ingredient>> Observation::ingredients() const {
    std::vector<Ingredient> result;
    const auto seen = words(ocrRegion(.643, .343, .877, .533));
    for (const auto& hit : seen) {
        if (const auto amount = names::ratio(hit.text)) {
            const auto c = middle(hit);
            result.push_back({{c.x, roundPixel(c.y - .039 * height)}, amount->total, amount->stock, {}});
        }
    }
    // OCR can drop the slash or split the count across several boxes.
    // Keep unresolved digits local to an occupied socket until its popup opens.
    constexpr double sockets[][2]{{.676, .334}, {.703, .430}, {.777, .457}, {.84, .450}};
    for (const auto& xy : sockets) {
        if (!image::occupiedSocket(frame_.pixels(), xy[0], xy[1]) ||
            std::any_of(result.begin(), result.end(), [&](const auto& part) {
                return std::abs(double(part.point.x) / width - xy[0]) < .030 &&
                       std::abs(double(part.point.y) / height - xy[1]) < .025;
            }))
            continue;
        std::vector<std::pair<int, const daily::TextHit*>> nearby;
        for (const auto& hit : seen) {
            const auto c = middle(hit);
            if (std::abs(double(c.x) / width - xy[0]) < .030 &&
                std::abs(double(c.y) / height - (xy[1] + .039)) < .025)
                nearby.emplace_back(c.x, &hit);
        }
        std::stable_sort(nearby.begin(), nearby.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        std::wstring combined;
        for (const auto& entry : nearby)
            combined += entry.second->text;
        const auto text = names::clean(combined);
        const Point pos{roundPixel(xy[0] * width), roundPixel(xy[1] * height)};
        if (const auto amount = names::ratio(text)) {
            result.push_back({pos, amount->total, amount->stock, {}});
        } else {
            std::wstring digits = text;
            digits.erase(std::remove(digits.begin(), digits.end(), L','), digits.end());
            if (digits.size() >= 2 &&
                std::all_of(digits.begin(), digits.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
                result.push_back({pos, std::nullopt, {}, std::move(digits)});
            else
                return {};
        }
    }
    if (result.empty())
        return {};
    std::stable_sort(result.begin(), result.end(),
                     [](const auto& a, const auto& b) { return a.point.x < b.point.x; });
    return result;
}
std::optional<std::vector<QueueSlot>> Observation::queue() const {
    std::vector<QueueSlot> result;
    bool idle = false, firstIdle = false;
    for (const auto& hit : words(ocrRegion(.149, .500, .237, .874))) {
        const auto y = middle(hit).y;
        if (names::idle(hit.text)) {
            idle = true;
            firstIdle |= y < .59 * height;
        } else if (const auto count = names::ratio(hit.text)) {
            if (const auto done = names::integer(count->stock); done && *done <= count->total)
                result.push_back({y, *done, count->total});
        }
    }
    if (result.empty() && (!idle || !firstIdle))
        return {};
    for (int i = 0; i < 4; ++i) {
        const double y = .540 + i * .092;
        if (image::occupiedQueue(frame_.pixels(), y) &&
            std::none_of(result.begin(), result.end(),
                         [&](const auto& slot) { return std::abs(double(slot.y) / height - y) < .028; }))
            return {};
    }
    return result;
}
} // namespace lite::orders
