#pragma once
#include "model.h"
#include "../daily/runtime.h"
#include <utility>

namespace lite::orders {
enum class ScanArea { board, sources, detailHeader };
using Signature = std::vector<std::uint8_t>;
double difference(const Signature& a, const Signature& b);

// A pending recognition request can span multiple game ticks. Keep only words
// whose entire source region is still identical on the current frame.
class WordCache {
    friend class Observation;
    struct Entry {
        Rect region;
        std::uint64_t digest;
        std::vector<daily::TextHit> words;
    };
    std::vector<Entry> entries_;

public:
    void clear() { entries_.clear(); }
};

class Observation {
public:
    explicit Observation(daily::Frame& frame, WordCache* cache = nullptr) : frame_(frame), cache_(cache) {}
    bool board() const;
    bool detail() const;
    bool workshop() const;
    std::optional<Point> choiceInfo() const;
    Signature signature(ScanArea area) const;

    std::optional<int> boardCount() const;
    std::vector<Card> cards(int step) const;
    std::optional<std::pair<std::wstring, int>> detailIdentity() const;
    std::vector<SourceRow> sources() const;
    bool sourceScroll() const;
    std::pair<std::wstring, std::wstring> workshopNames() const;
    std::optional<int> quantity() const;
    std::optional<int> workshopStock() const;
    std::optional<std::vector<Ingredient>> ingredients() const;
    std::optional<std::vector<QueueSlot>> queue() const;

private:
    std::vector<daily::TextHit> words(Rect area) const;
    std::wstring text(Rect area) const;
    daily::Frame& frame_;
    WordCache* cache_;
};
} // namespace lite::orders
