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
        if (levelUp(frame)) {
            pendingSince_.reset();
            idleSince_.reset();
            return {Status::running,Action::click(center(relative(.4786,.8722,.5245,.9120))),100,L"家园升级"};
        }
        if (const auto cross=frame.find("home_claim_cross")) {
            pendingSince_.reset();
            idleSince_.reset();
            return {Status::running,Action::click(center(*cross)),100,L"家园收获"};
        }
        if (!Navigation::visible(frame,Page::home)) {
            pendingSince_.reset();
            idleSince_.reset();
            return {Status::running,{},100,L"等待家园收获完成"};
        }
        if (pendingSince_ && now-*pendingSince_<1000) {
            if (!idleSince_) idleSince_=now;
            return {Status::running,{},100,L"等待家园收获完成"};
        }
        pendingSince_.reset();
        constexpr const char* spots[]{"home_building_claim","home_ranch_claim"};
        for (unsigned i=0;i<std::size(spots);++i) {
            const auto bit=1u<<i;
            if (claimed_ & bit) continue;
            if (const auto hit=frame.find(spots[i])) {
                offered_=bit; offeredAt_=now;
                idleSince_.reset();
                return {Status::running,Action::click(center(*hit)),100,L"家园收获"};
            }
        }
        if (!idleSince_) idleSince_=now;
        else if (now-*idleSince_>=1000) phase_=Phase::leave;
        if (phase_ == Phase::harvest) return {Status::running,{},100,L"等待家园收获完成"};
    }
    if (phase_ == Phase::leave) {
        const auto tick = nav.go(frame, Page::main, now);
        if (tick.status != Status::done) return tick;
        phase_ = Phase::done;
    }
    return {Status::done,{},0,L"家园收获完成"};
}
void Home::acknowledge(bool sent) {
    if (offered_ && sent) {
        claimed_|=offered_;
        pendingSince_=offeredAt_;
    }
    offered_=0;
}
} // namespace lite::daily
