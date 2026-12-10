#pragma once
#include "observation.h"

namespace lite::map {
// Each instance owns one operation. The controller acknowledges delivered input and
// releases held input on suspend. The active clock excludes foreground suspension.
class Teleport {
  public:
    enum class Failure { none, unavailable, lockedMap, lockedPoint, localization };
    Teleport();
    explicit Teleport(std::unique_ptr<Observation> source);
    ~Teleport();
    Teleport(const Teleport&) = delete;
    Teleport& operator=(const Teleport&) = delete;
    daily::Tick step(daily::Frame& frame, std::wstring_view destination, std::uint64_t activeMs);
    daily::Tick travelTo(daily::Frame& frame, int areaId, std::wstring_view pointNameOrId, std::uint64_t activeMs);
    daily::Tick measurePosition(daily::Frame& frame, std::uint64_t activeMs);
    daily::Tick openRegion(daily::Frame& frame, int areaId, std::uint64_t activeMs);
    std::optional<Position> playerPosition() const;
    std::optional<View> regionView() const;
    Failure lastFailure() const;
    void acknowledge(bool sent);
    void suspend();
    void cancel();

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite::map
