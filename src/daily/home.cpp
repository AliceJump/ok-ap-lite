#include "home.h"
#include "perceptual_hash.h"

namespace lite::daily {
namespace {
const Rect hatchListArea = relative(.0880, .1213, .7995, .8694);
const Rect hatchClaimArea = relative(.18, .49, .25, .90);
const Rect hatchCloseBox = relative(.63, .79, .69, .89);
const Point hatchResultClose{960, 1004};

int hamming(std::uint64_t a, std::uint64_t b) {
    std::uint64_t x = a ^ b;
    int count = 0;
    while (x) {
        x &= x - 1;
        ++count;
    }
    return count;
}

bool levelUp(Frame& frame) {
    Rect search{};
    if (auto b = frame.geometry("home_levelup_popup")) {
        const int dx = b->w / 4, dy = b->h / 4;
        search = {b->x - dx, b->y - dy, b->w + dx * 2, b->h + dy * 2};
    }
    return frame.find("home_levelup_popup", search, Filter::contrast, .70).has_value();
}
} // namespace

Tick Home::step(Frame& frame, Navigation& nav, std::uint64_t now, bool hatch) {
    if (now < next_)
        return {Status::running, {}, static_cast<unsigned>(next_ - now), L""};
    auto wait = [&](unsigned ms, Action a = {}, const wchar_t* detail = L"") -> Tick {
        next_ = now + ms;
        return {Status::running, a, ms, detail};
    };
    auto startScanRow = [&](double top, double bottom) {
        hatchRowTop_ = top;
        hatchRowBottom_ = bottom;
        hatchStations_ = {};
        hatchCol_ = 0;
        phase_ = Phase::hatchScanRow;
        phaseDeadline_ = now + 2000;
    };
    auto advanceAfterRow = [&]() {
        if (hatchMatched_ >= kMaxStations) {
            phase_ = Phase::leave;
            nav.reset();
            return;
        }
        if (hatchTailStage_ == 1) {
            hatchTailStage_ = 2;
            startScanRow(.25, .49);
            return;
        }
        if (hatchTailStage_ == 2 || hatchScrolls_ >= kMaxScrolls) {
            phase_ = Phase::leave;
            nav.reset();
            return;
        }
        phase_ = Phase::hatchScroll;
    };
    auto nextStationOrAdvance = [&]() {
        while (hatchCol_ < 4 && !hatchStations_[static_cast<std::size_t>(hatchCol_)])
            ++hatchCol_;
        if (hatchCol_ < 4) {
            phase_ = Phase::hatchOpenStation;
            phaseDeadline_ = now + 10000;
        } else {
            advanceAfterRow();
        }
    };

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
        else if (now-*idleSince_>=1000) {
            if (hatch) {
                phase_ = Phase::hatchOpen;
                phaseDeadline_ = now + 10000;
                hatchScrolls_ = hatchMatched_ = hatchTailStage_ = 0;
                nav.reset();
            } else {
                phase_ = Phase::leave;
            }
        }
        if (phase_ == Phase::harvest) return {Status::running,{},100,L"等待家园收获完成"};
    }

    for (;;) {
        switch (phase_) {
        case Phase::hatchOpen: {
            if (Navigation::visible(frame, Page::buildings)) {
                startScanRow(.14, .43);
                break;
            }
            if (auto btn = frame.find("home_building_manage")) {
                phase_ = Phase::hatchBuildings;
                nav.reset();
                return wait(1000, Action::click(center(*btn)), L"打开家园建筑");
            }
            if (now >= phaseDeadline_) {
                phase_ = Phase::leave;
                nav.reset();
                break;
            }
            return wait(100, {}, L"查找家园建筑管理");
        }
        case Phase::hatchBuildings: {
            auto tick = nav.go(frame, Page::buildings, now);
            if (tick.status == Status::failed) return tick;
            if (tick.status != Status::done) return tick;
            nav.reset();
            startScanRow(.14, .43);
            break;
        }
        case Phase::hatchScanRow: {
            int count = 0;
            for (int col = 0; col < 4; ++col) {
                if (hatchStations_[static_cast<std::size_t>(col)]) {
                    ++count;
                    continue;
                }
                const double x0 = 0.08 + col * 0.18;
                const Rect colBox = relative(x0, hatchRowTop_, x0 + 0.18, hatchRowBottom_);
                if (auto hit = frame.find("home_hatch_station", colBox, Filter::color, .80)) {
                    hatchStations_[static_cast<std::size_t>(col)] = center(*hit);
                    ++count;
                }
            }
            if (count == 4 || now >= phaseDeadline_) {
                hatchCol_ = 0;
                nextStationOrAdvance();
                break;
            }
            return wait(100, {}, L"扫描孵化柱");
        }
        case Phase::hatchOpenStation: {
            if (frame.find("tutorial_close", hatchCloseBox)) {
                hatchClaims_ = 0;
                phase_ = Phase::hatchClaimFind;
                phaseDeadline_ = now + 2000;
                break;
            }
            if (now >= phaseDeadline_)
                return {Status::failed, {}, 0, L"打开孵化柱超时"};
            const Point target = *hatchStations_[static_cast<std::size_t>(hatchCol_)];
            return wait(1000, Action::click(target), L"打开孵化柱");
        }
        case Phase::hatchClaimFind: {
            if (hatchClaims_ >= kMaxClaims) {
                phase_ = Phase::hatchExitStation;
                return wait(1000, Action::key(0x1b), L"返回建筑列表");
            }
            if (auto collect = frame.find("home_hatch_collect", hatchClaimArea)) {
                phase_ = Phase::hatchClaimWaitResult;
                phaseDeadline_ = now + 10000;
                return wait(1000, Action::click(center(*collect)), L"领取孵化奇波");
            }
            if (now >= phaseDeadline_) {
                phase_ = Phase::hatchExitStation;
                return wait(1000, Action::key(0x1b), L"返回建筑列表");
            }
            return wait(100, {}, L"检查孵化完成");
        }
        case Phase::hatchClaimWaitResult: {
            if (frame.find("home_hatch_result")) {
                phase_ = Phase::hatchClaimCloseResult;
                phaseDeadline_ = now + 10000;
                break;
            }
            if (now >= phaseDeadline_)
                return {Status::failed, {}, 0, L"等待孵化领取结果超时"};
            if (auto collect = frame.find("home_hatch_collect", hatchClaimArea))
                return wait(1000, Action::click(center(*collect)), L"重试领取孵化奇波");
            return wait(150, {}, L"等待孵化领取结果");
        }
        case Phase::hatchClaimCloseResult: {
            if (frame.find("tutorial_close", hatchCloseBox)) {
                ++hatchClaims_;
                phase_ = Phase::hatchClaimFind;
                phaseDeadline_ = now + 2000;
                break;
            }
            if (now >= phaseDeadline_)
                return {Status::failed, {}, 0, L"关闭孵化结果页超时"};
            // Only click the bottom close hint while the result screen is visible, avoiding left activity icons.
            if (frame.find("home_hatch_result"))
                return wait(1000, Action::click(hatchResultClose), L"关闭孵化结果页");
            return wait(100, {}, L"等待返回孵化柱");
        }
        case Phase::hatchExitStation: {
            auto tick = nav.go(frame, Page::buildings, now);
            if (tick.status == Status::failed) return tick;
            if (tick.status != Status::done) return tick;
            nav.reset();
            ++hatchMatched_;
            ++hatchCol_;
            if (hatchMatched_ >= kMaxStations) {
                phase_ = Phase::leave;
                break;
            }
            nextStationOrAdvance();
            break;
        }
        case Phase::hatchScroll: {
            hatchBeforeScrollHash_ = perceptualHash(frame.pixels(), hatchListArea);
            ++hatchScrolls_;
            phase_ = Phase::hatchScrollCheck;
            return wait(200, Action::scroll(center(relative(.5, .5, .5, .5)), -9), L"滚动建筑列表");
        }
        case Phase::hatchScrollCheck: {
            const auto afterHash = perceptualHash(frame.pixels(), hatchListArea);
            const bool atEnd = hatchBeforeScrollHash_ && afterHash && hamming(*hatchBeforeScrollHash_, *afterHash) <= 3;
            if (atEnd) {
                hatchTailStage_ = 1;
                startScanRow(.54, .78);
            } else {
                startScanRow(.14, .43);
            }
            break;
        }
        case Phase::leave: {
            const auto tick = nav.go(frame, Page::main, now);
            if (tick.status != Status::done) return tick;
            phase_ = Phase::done;
            return {Status::done, {}, 0, L"家园收获完成"};
        }
        case Phase::done:
            return {Status::done, {}, 0, L"家园收获完成"};
        default:
            return {Status::done, {}, 0, L"家园收获完成"};
        }
    }
}
void Home::acknowledge(bool sent) {
    if (offered_ && sent) {
        claimed_|=offered_;
        pendingSince_=offeredAt_;
    }
    offered_=0;
}
} // namespace lite::daily
