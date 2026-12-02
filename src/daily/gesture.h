#pragma once
#include "runtime.h"

namespace lite::daily {
class GesturePort {
public:
    virtual bool current() const = 0;
    virtual bool move(Point p) = 0;
    virtual bool left(bool down) = 0;
    virtual bool alt(bool down) = 0;
    virtual bool altHeld() const = 0;
    virtual bool click(Point p) = 0;
    virtual bool releaseClick() = 0;
    virtual void restoreCursor() = 0;
protected:
    ~GesturePort() = default;
};

struct GestureUpdate {
    unsigned waitMs{};
    std::optional<bool> delivered;
};
class Gesture {
public:
    bool active() const { return phase_!=Phase::idle; }
    bool start(const Action& action, GesturePort& port, std::uint64_t now);
    GestureUpdate advance(GesturePort& port,std::uint64_t now);
    void cancel(GesturePort& port);
private:
    enum class Phase { idle, positioned, held, moving, arrived, altLead, clicked, altTail };
    Phase phase_ = Phase::idle;
    Action action_{};
    std::uint64_t due_{}, motionStart_{};
    bool left_{}, alt_{}, click_{};
};
} // namespace lite::daily
