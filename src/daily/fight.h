#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>

namespace lite::daily {
// Commission owns the timeout even while the combat scheduler owns input.
class DelegatedFight {
public:
    void begin(std::uint64_t deadline) { deadline_ = deadline; }
    void clear() { deadline_ = 0; }
    bool active() const { return deadline_ != 0; }

    template<class Step, class Stop>
    std::optional<unsigned> poll(std::uint64_t activeNow, Step step, Stop stop) {
        if (!active()) return {};
        if (activeNow < deadline_) {
            const auto result = step();
            if (result.exclusive)
                return static_cast<unsigned>(std::min<std::uint64_t>(result.nextMs, deadline_ - activeNow));
        }
        clear();
        stop();
        return {};
    }
private:
    std::uint64_t deadline_{};
};
} // namespace lite::daily
