#pragma once
#include "catalog.h"
#include <memory>

namespace lite::map {
struct Scan {
    std::optional<View> view;
    std::optional<Position> player;
    std::optional<Point> recenterButton;
};
struct Pending {
    bool cold{};
};
struct RecognitionFailed {};
class Observation {
  public:
    virtual ~Observation() = default;
    virtual bool open() = 0;
    virtual const Catalog& catalog() const = 0;
    virtual void suspend() {}
    // All positions are relative to the supplied frame; a pending registration does not offer input.
    virtual Scan read(daily::Frame&, int area, bool withPlayer, bool recentered) = 0;
};
std::unique_ptr<Observation> observeMaps();
} // namespace lite::map
