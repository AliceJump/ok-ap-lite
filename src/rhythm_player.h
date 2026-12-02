#pragma once

#include <limits>
#include <optional>
#include <vector>

namespace lite::rhythm {

constexpr double judgeX = 587.0;
enum class Color : unsigned { blue = 1, red = 2, purple = 3 };

struct Note {
    Color color;
    double head, tail, y;
    bool longNote, clipped{};
    unsigned keys() const { return static_cast<unsigned>(color); }
};

struct Input {
    unsigned held{};
    std::optional<Note> hit;
};

class Player {
public:
    Input update(const std::vector<Note>& notes, double now, double leadSeconds, double capturedAt);
    double nextDeadline(double leadSeconds) const;
    unsigned heldAt(double now) const;
    double nextRelease(double now) const;
    double speed() const { return speed_; }
private:
    struct Sample { double t, x; };
    struct Track {
        Note note;
        double seen, speed, fittedHead, measuredSpeed, modelTime;
        bool hit{}, fitted{};
        std::optional<bool> isLong;
        std::optional<double> length;
        std::vector<bool> votes;
        std::vector<Sample> history, lengths;
        Track(Note n, double at, double v)
          : note(n), seen(at), speed(v), fittedHead(n.head), measuredSpeed(v), modelTime(at) {}
        double predict(double at) const { return fittedHead - speed * (at - modelTime); }
        double judgeAt() const { return modelTime + (fittedHead - judgeX) / speed; }
        void observe(Note n, double at);
    };
    struct Hold {
        unsigned keys;
        std::optional<Color> color;
        double releaseAt, estimated;
        bool uncertain;
        std::vector<Sample> tails{};
    };
    void clampRelease(double lead);
    std::vector<Track> tracks_;
    std::vector<Hold> holds_;
    double speed_{720.0}, lastHit_{-std::numeric_limits<double>::infinity()};
};

} // namespace lite::rhythm
