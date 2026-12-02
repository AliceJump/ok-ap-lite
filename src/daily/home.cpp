#include "home.h"

namespace lite::daily {
namespace {
bool levelUp(Frame& frame) {
    Rect search{};
    if (auto b = frame.geometry("home_levelup_popup")) {
        const int dx = b->w / 4, dy = b->h / 4;
        search = {b->x - dx, b->y - dy, b->w + dx * 2, b->h + dy * 2};
    }
    return frame.find("home_levelup_popup", search, Filter::contrast, .70).has_value();
}
}

Tick Home::step(Frame& frame, Navigation& nav, std::uint64_t now) {
    if (phase_ == Phase::enter) {
        if (!levelUp(frame)) {
            auto tick = nav.go(frame, Page::home, now);
            if (tick.status != Status::done) return tick;
        }
        phase_ = Phase::harvest;
        start_ = now;
        nav.reset();
    }
    if (phase_ == Phase::harvest) {
        if (now - start_ >= 10000) return {Status::failed, {}, 0, L"家园收获超时"};
        std::optional<Point> point;
        if (levelUp(frame)) point = center(relative(.4786,.8722,.5245,.9120));
        else for (const char* name : {"home_claim_cross","home_building_claim","home_ranch_claim"}) {
            if (auto hit = frame.find(name)) { point = center(*hit); break; }
        }
        if (point) { idleSince_.reset(); return {Status::running,Action::click(*point),100,L"家园收获"}; }
        if (!Navigation::visible(frame,Page::home)) idleSince_.reset();
        else if (!idleSince_) idleSince_ = now;
        else if (now - *idleSince_ >= 1000) phase_ = Phase::leave;
        if (phase_ == Phase::harvest) return {Status::running,{},100,L"等待家园收获完成"};
    }
    if (phase_ == Phase::leave) {
        const auto tick = nav.go(frame, Page::main, now);
        if (tick.status != Status::done) return tick;
        phase_ = Phase::done;
    }
    return {Status::done,{},0,L"家园收获完成"};
}
} // namespace lite::daily
