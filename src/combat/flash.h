#pragma once
#include "../vision.h"
#include <cstdint>

namespace lite::combat {

enum class FlashColor { none, red, yellow };

// Detect enemy attack warning red/yellow cross flashes on a 1920x1080 logical frame.
FlashColor readCombatFlash(Reader& reader);

// Respond on the first matching sample and suppress repeats of the same flash.
class FlashResponse {
  public:
    explicit FlashResponse(int hz = 60);
    void setHz(int hz);
    int sampleHz() const { return hz_; }
    unsigned intervalMs() const { return static_cast<unsigned>(intervalMs_); }
    void resetConfirmation();
    void reset();
    FlashColor observe(FlashColor color, std::int64_t nowMs);

  private:
    int hz_{60};
    std::int64_t intervalMs_{16};
    std::int64_t windowMs_{200};
    std::int64_t sampledAt_{-1000000000};
    FlashColor color_{FlashColor::none};
    std::int64_t seenAt_{-1000000000};
    bool confirmed_{};
};

} // namespace lite::combat
