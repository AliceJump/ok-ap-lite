#pragma once

#include "vision.h"
#include <cstdint>
#include <memory>

namespace lite {

struct RhythmTick {
    bool active{};
    unsigned keys{};  // A = 1, D = 2. Release any bit missing from this mask.
    unsigned nextMs{100};
};

class RhythmSession {
public:
    RhythmSession();
    ~RhythmSession();
    RhythmSession(const RhythmSession&) = delete;
    RhythmSession& operator=(const RhythmSession&) = delete;

    // The caller checks the foreground before applying keys and immediately
    // releases owned keys on reset, pause, disable or a window change.
    RhythmTick step(Reader& reader, std::uint64_t nowMs, int inputDelayMs = 50,
                    int captureWidth = 1920, int captureHeight = 1080);
    std::uint64_t lastFrameMs() const;
    // Service a formerly observed deadline while the next WGC frame is pending.
    RhythmTick pendingFrame(std::uint64_t nowMs,int inputDelayMs=50);
    void reset();
private:
    struct State;
    std::unique_ptr<State> state_;
    std::uint64_t nextProbe_{};
};

} // namespace lite
