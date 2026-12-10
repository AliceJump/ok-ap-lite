#pragma once

#include "vision.h"
#include <string>
#include <vector>

namespace lite::daily {
enum class Filter { color, gray, white, inverseWhite, red, contrast };
enum class Page { unknown, main, menu, home, buildings, crafting, pot, restaurant, commission,
                  material, boss, equipment, mail, shop, activity, pass, login, smallMonthCard, homeOrder, count };

struct TextHit { std::wstring text; double confidence; Rect box; };
struct OcrPending {};
struct OcrUnavailable {};

class Frame {
public:
    virtual ~Frame() = default;
    virtual std::optional<Rect> find(const char* feature, Rect area = {}, Filter filter = Filter::color,
                                     double threshold = .8) = 0;
    virtual std::vector<TextHit> ocr(Rect area) = 0;
    virtual Reader& pixels() = 0;
    virtual bool maskSnapshotLogin(const Image&) { return false; }
    virtual bool loading() = 0;
    virtual std::optional<Rect> geometry(const char*) { return {}; }
    virtual std::vector<TextHit> ocrExact(Rect area) { return ocr(area); }
    virtual std::vector<TextHit> ocrEnlarged(Rect area) { return ocr(area); }
};

struct Action {
    enum class Kind { none, key, click, scroll, fight, drag, altClick };
    Kind kind{};
    Point position{};
    int value{};
    unsigned holdMs = 10;
    std::uint64_t activeDeadline{};
    Point end{};
    static Action key(int vk, unsigned holdMs = 10) { return {Kind::key, {}, vk, holdMs}; }
    static Action click(Point p) { return {Kind::click, p, 0}; }
    static Action drag(Point from, Point to, unsigned durationMs) { return {Kind::drag, from, 0, durationMs, 0, to}; }
    static Action altClick(Point p) { return {Kind::altClick, p}; }
    static Action scroll(Point p, int notches) { return {Kind::scroll, p, notches}; }
    static Action fight(std::uint64_t deadline) { return {Kind::fight, {}, 0, 0, deadline}; }
};

enum class Status { running, done, failed };
struct Tick {
    Status status = Status::running;
    Action action{};
    unsigned nextMs = 100;
    const wchar_t* detail = L"";
};

inline Point center(Rect r) { return {r.x + r.w / 2, r.y + r.h / 2}; }
inline Rect relative(double x1, double y1, double x2, double y2) {
    const int x = static_cast<int>(1920 * x1), y = static_cast<int>(1080 * y1);
    return {x, y, static_cast<int>(1920 * x2) - x, static_cast<int>(1080 * y2) - y};
}
} // namespace lite::daily
