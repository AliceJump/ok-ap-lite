#include "rhythm.h"
#include "rhythm_player.h"
#include "rhythm_vision.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace lite {
namespace {
using Clock=std::chrono::steady_clock;
constexpr double infinity=std::numeric_limits<double>::infinity();
double seconds(Clock::duration elapsed) { return std::chrono::duration<double>(elapsed).count(); }
unsigned wakeIn(double now, double deadline) {
    return static_cast<unsigned>(std::clamp(std::ceil((deadline-now)*1000),1.,100.));
}

// GDI has no frame timestamp. Use the midpoint of the actual ROI capture,
// before HSV conversion or matching. The final read is the moving track.
class TimedReader final : public Reader {
public:
    TimedReader(Reader& source,double base) : source_(source), base_(base), start_(Clock::now()) {}
    double time() const { return base_+seconds(Clock::now()-start_); }
    Image read(Rect region) override {
        const double begin=time();
        auto image=source_.read(region);
        const double end=time();
        const auto generated=source_.captureTimeSeconds();
        captured=image && generated && std::isfinite(*generated) && std::abs(*generated-end)<=.2
            ? *generated : (begin+end)*.5;
        return image;
    }
    double captured{};
private:
    Reader& source_;
    double base_;
    Clock::time_point start_;
};
} // namespace

struct RhythmSession::State {
    rhythm::Detector detector;
    rhythm::Player player;
    std::vector<std::uint32_t> band, previous;
    double changed{}, lastFrame{}, horizon{}, deadline{infinity}, gapUntil{}, pollAt{};
    unsigned sent{}, waiting{}, wanted{};
    std::uint64_t capturedMs{};
    bool live{}, stalled{};

    void apply(const rhythm::Input& input,double now) {
        wanted=input.held;
        if (input.hit) {
            const unsigned retrigger=sent & input.hit->keys() & wanted;
            if (retrigger) {
                // Keep unrelated keys down. Releasing and pressing a shared
                // key in the same message turn can turn two notes into a hold.
                sent &= ~retrigger;
                waiting = wanted & ~sent;
                gapUntil=now+.015;
            }
        }
        waiting &= wanted;
        if (now>=gapUntil) waiting=0;
        sent=wanted & ~waiting;
    }

    RhythmTick schedule(double now,double lead) {
        deadline=player.nextDeadline(lead);
        if (waiting) deadline=std::min(deadline,gapUntil);
        // Service a predicted hit or release first if the next capture could
        // cross it. Each horizon belongs to one capture, never to a timer tick.
        const double next=deadline<=horizon ? deadline : now+.001;
        pollAt=next;
        return {live,sent,wakeIn(now,std::min(next,lastFrame+.75))};
    }
};

RhythmSession::RhythmSession()=default;
RhythmSession::~RhythmSession()=default;
std::uint64_t RhythmSession::lastFrameMs() const {
    return state_ && state_->live ? state_->capturedMs : 0;
}
void RhythmSession::reset() { state_.reset(); nextProbe_=0; }

RhythmTick RhythmSession::pendingFrame(std::uint64_t nowMs,int inputDelayMs) {
    if (!state_ || !state_->live) return {};
    auto& s=*state_;
    const double now=nowMs*.001, lead=std::clamp(inputDelayMs,0,150)*.001;
    if(now-s.lastFrame>=.75) {
        s.live=false;s.stalled=true;s.sent=s.wanted=s.waiting=0;s.player={};
        s.deadline=infinity;s.pollAt=now+.1;
        return {};
    }
    if (s.deadline<=s.horizon && now>=s.deadline && now<=s.horizon+.020) {
        s.apply(s.player.update({},now,lead,now),now);
        return s.schedule(now,lead);
    }
    // Only release known holds after the old capture's prediction horizon.
    // Never invent a new note or refresh a stalled-capture heartbeat.
    s.sent &= s.player.heldAt(now);
    double next=std::min({now+.010,s.lastFrame+.75,s.player.nextRelease(now)});
    if(s.deadline>now && s.deadline<=s.horizon)next=std::min(next,s.deadline);
    return {true,s.sent,wakeIn(now,next)};
}

RhythmTick RhythmSession::step(Reader& reader,std::uint64_t nowMs,int delay,int captureWidth,int captureHeight) {
    if (nowMs<nextProbe_) return {false,0,static_cast<unsigned>(std::min<std::uint64_t>(nextProbe_-nowMs,100))};
    if (!state_) state_=std::make_unique<State>();
    auto& s=*state_;
    const double entered=static_cast<double>(nowMs)*.001;
    const double lead=std::clamp(delay,0,150)*.001;
    if (s.live && entered-s.lastFrame>.75) {
        s.live=false; s.stalled=true; s.sent=s.wanted=s.waiting=0;
        s.player={}; s.deadline=infinity; s.pollAt=entered+.100;
        return {};
    }
    if (entered<s.pollAt) return {s.live,s.sent,wakeIn(entered,s.pollAt)};
    if (s.live && s.deadline<=s.horizon && entered>=s.deadline && entered<=s.horizon+.020) {
        s.apply(s.player.update({},entered,lead,entered),entered);
        return s.schedule(entered,lead);
    }
    TimedReader timed(reader,entered);
    if (!s.detector.active(timed,captureWidth,captureHeight)) {
        reset(); nextProbe_=nowMs+100; return {};
    }
    auto notes=s.detector.detect(timed,s.band,captureWidth,captureHeight);
    const double now=timed.time();
    if (s.band.empty() || now-entered>.75) { reset(); return {}; }
    if (s.band!=s.previous) {
        s.previous.swap(s.band);
        s.changed=now; s.stalled=false;
    } else if (s.stalled || now-s.changed>.75) {
        s.stalled=true; s.live=false; s.sent=s.wanted=s.waiting=0;
        s.player={}; s.deadline=infinity; s.pollAt=now+.100;
        return {};
    }
    s.live=true; s.lastFrame=timed.captured;
    s.capturedMs = static_cast<std::uint64_t>(timed.captured * 1000);
    s.apply(s.player.update(notes,now,lead,timed.captured),now);
    s.horizon=now+std::clamp(now-entered+.010,.035,.250);
    return s.schedule(now,lead);
}

} // namespace lite
