#pragma once
#include "navigation.h"

namespace lite::daily {
class Home {
public:
    Tick step(Frame& frame, Navigation& nav, std::uint64_t now);
    void acknowledge(bool sent);
    void missingFrame() { idleSince_.reset(); }
    void reset() { *this = {}; }
private:
    enum class Phase { enter, harvest, leave, done };
    Phase phase_ = Phase::enter;
    std::uint64_t start_{};
    std::optional<std::uint64_t> idleSince_, pendingSince_;
    unsigned claimed_{}, offered_{};
    std::uint64_t offeredAt_{};
};
} // namespace lite::daily
