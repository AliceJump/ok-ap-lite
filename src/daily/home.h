#pragma once
#include "navigation.h"

namespace lite::daily {
class Home {
public:
    Tick step(Frame& frame, Navigation& nav, std::uint64_t now);
    void reset() { *this = {}; }
private:
    enum class Phase { enter, harvest, leave, done };
    Phase phase_ = Phase::enter;
    std::uint64_t start_{};
    std::optional<std::uint64_t> idleSince_;
};
} // namespace lite::daily
