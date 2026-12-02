#include "jenga.h"
#include "hud.h"
#include "vision_api.h"
#include "vision_module.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>

namespace lite {
namespace {
using namespace jenga;
using Clock = std::chrono::steady_clock;
constexpr Rect full{0, 0, 1920, 1080};
constexpr double restoreOrbit = 2 * 3.14159265358979323846 / 1.6;

bool validFrame(Image frame) {
    return frame && frame.rect.x == 0 && frame.rect.y == 0 && frame.rect.w == full.w && frame.rect.h == full.h &&
           frame.stride >= full.w;
}

bool sameSample(const std::vector<std::uint32_t>& sample, Image image) {
    if (!validFrame(image) || sample.size() != 240 * 135) return false;
    std::size_t i = 0;
    for (int y = 0; y < 1080; y += 8)
        for (int x = 0; x < 1920; x += 8)
            if ((image.pixels[y * image.stride + x] & 0xffffffu) != sample[i++]) return false;
    return true;
}

void sampleFrame(std::vector<std::uint32_t>& sample, Image image) {
    sample.resize(240 * 135);
    std::size_t i = 0;
    for (int y = 0; y < 1080; y += 8)
        for (int x = 0; x < 1920; x += 8)
            sample[i++] = image.pixels[y * image.stride + x] & 0xffffffu;
}

struct Engine {
    VisionModule module;
    void *detector{}, *player{};
    CreateDetector createDetector{};
    DestroyDetector destroyDetector{};
    ResetDetector resetDetector{};
    Detect detect{};
    Placement placement{};
    SetScale scale{};
    Remember remember{};
    Learn learn{};
    CreatePlayer createPlayer{};
    DestroyPlayer destroyPlayer{};
    UpdatePlayer update{};
    ReleasePlayer release{};
    ConfirmPlayer confirm{};

    bool open() {
        if (!module.load()) return false;
        createDetector = module.symbol<CreateDetector>("okap_jenga_create");
        destroyDetector = module.symbol<DestroyDetector>("okap_jenga_destroy");
        resetDetector = module.symbol<ResetDetector>("okap_jenga_reset");
        detect = module.symbol<Detect>("okap_jenga_detect");
        placement = module.symbol<Placement>("okap_jenga_placement");
        scale = module.symbol<SetScale>("okap_jenga_set_scale");
        remember = module.symbol<Remember>("okap_jenga_remember");
        learn = module.symbol<Learn>("okap_jenga_learn");
        createPlayer = module.symbol<CreatePlayer>("okap_jenga_player_create");
        destroyPlayer = module.symbol<DestroyPlayer>("okap_jenga_player_destroy");
        update = module.symbol<UpdatePlayer>("okap_jenga_player_update");
        release = module.symbol<ReleasePlayer>("okap_jenga_player_release");
        confirm = module.symbol<ConfirmPlayer>("okap_jenga_player_confirm");
        if (!createDetector || !destroyDetector || !resetDetector || !detect || !placement || !scale || !remember ||
            !learn || !createPlayer || !destroyPlayer || !update || !release || !confirm)
            return false;
        detector = createDetector();
        player = createPlayer();
        return detector && player;
    }
    bool freshPlayer() {
        destroyPlayer(player);
        player = createPlayer();
        return player != nullptr;
    }
    ~Engine() {
        if (player) destroyPlayer(player);
        if (detector) destroyDetector(detector);
    }
};

enum class Job { none, frame, posted, cancel };
} // namespace

struct JengaSession {
    std::mutex mutex;
    std::condition_variable wake;
    bool stop{}, finished{}, ready{}, delivered{};
    Job job{};
    JengaEvent event{};
    std::optional<JengaDrop> offer;
    std::vector<std::uint32_t> pixels, frozen;
    double observed{}, captured{}, inputLead{}, posted{};
    Clock::time_point captureEnd{};

    std::optional<JengaDrop> claim(std::uint64_t now) {
        if (!offer || stop || finished) return {};
        if (now>offer->deadlineMs) {
            offer.reset(); job=Job::cancel; wake.notify_one();
        } else if (!delivered) {
            delivered=true;return offer;
        }
        return {};
    }

    void finish(JengaEvent reason, std::vector<std::uint32_t> stalled = {}) {
        std::lock_guard<std::mutex> hold(mutex);
        event = reason;
        finished = true;
        ready = false;
        offer.reset();
        frozen = std::move(stalled);
    }
};

namespace {
struct SessionWorker {
    JengaSession& session;
    explicit SessionWorker(JengaSession& shared) : session(shared) {}
    Engine engine;
    std::vector<std::uint32_t> lastPixels;
    double lastObserved = -std::numeric_limits<double>::infinity();
    double changed = -1;
    std::optional<double> missing, judging;
    std::array<int, 4> votes{};
    Piece offered{};
    JengaEvent event{};

    bool judge(Result result) {
        const bool confirmed = result == Result::good || result == Result::perfect;
        if (engine.learn(engine.detector, confirmed) < 0) return false;
        if (confirmed)
            engine.confirm(engine.player);
        else if (!engine.freshPlayer())
            return false;
        event = result == Result::good      ? JengaEvent::good
                : result == Result::perfect ? JengaEvent::perfect
                : result == Result::miss    ? JengaEvent::miss
                                            : JengaEvent::unconfirmed;
        judging.reset();
        missing.reset();
        lastPixels.clear();
        return true;
    }
    bool frame(std::optional<JengaDrop>& offer) {
        const Image frame{session.pixels.data(), full.w, full};
        if (!hudVisible(frame)) return false;
        const auto observed = session.observed, captured = session.captured;
        if (changed < 0) changed = captured;
        if (judging && captured - *judging >= 2.5) return judge(Result::none);
        bool fresh = std::isfinite(observed) && observed > lastObserved && captured - observed >= -.01 &&
                     captured - observed <= .18;
        if (fresh) lastObserved = observed;
        if (!fresh || sameSample(lastPixels, frame)) {
            if (!judging && captured - changed > .3) {
                if (lastPixels.empty()) sampleFrame(lastPixels, frame);
                session.finish(JengaEvent::stopped, std::move(lastPixels));
                return false;
            }
            return true;
        }
        changed = captured;
        sampleFrame(lastPixels, frame);
        if (judging) {
            const int result = engine.placement(engine.detector, frame.pixels, full.w, full.h, frame.stride);
            if (result < 0 || result > 3) return false;
            if (result && ++votes[result] >= 2) return judge(static_cast<Result>(result));
            return true;
        }
        Observation obs;
        const int found = engine.detect(engine.detector, frame.pixels, full.w, full.h, frame.stride, &obs);
        if (found < 0) return false;
        const double now = captured + std::chrono::duration<double>(Clock::now() - session.captureEnd).count();
        if (!found) {
            if (!missing)
                missing = now;
            else if (now - *missing >= restoreOrbit) {
                engine.resetDetector(engine.detector, 0);
                if (!engine.freshPlayer()) return false;
                missing = now;
                event = JengaEvent::reacquiring;
                return true;
            }
        } else
            missing.reset();
        Prediction prediction{};
        double scale{};
        const int ready = engine.update(engine.player, found ? &obs : nullptr, observed, now, session.inputLead,
                                        &prediction, &scale);
        if (ready < 0) return false;
        if (scale > 0) engine.scale(engine.detector, scale);
        if (ready) {
            const double at = now + prediction.delay;
            if (engine.remember(engine.detector, frame.pixels, full.w, full.h, frame.stride, &obs.carried) < 0)
                return false;
            offered = obs.carried;
            offer = JengaDrop{static_cast<std::uint64_t>(std::ceil(at * 1000)),
                              static_cast<std::uint64_t>(std::floor((at + .015) * 1000))};
        }
        return true;
    }

    void run() {
        if (!engine.open()) {
            session.finish(JengaEvent::unavailable);
            return;
        }
        std::unique_lock<std::mutex> guard(session.mutex);
        session.ready = true;
        for (;;) {
            session.wake.wait(guard, [&] { return session.stop || session.job != Job::none; });
            if (session.stop) return;
            const auto job = std::exchange(session.job, Job::none);
            const auto posted = session.posted;
            guard.unlock();
            std::optional<JengaDrop> offer;
            event = JengaEvent::none;
            if (job == Job::frame && !frame(offer)) {
                guard.lock();
                if (!session.finished) {
                    session.finished = true;
                    session.ready = false;
                    session.event = JengaEvent::stopped;
                }
                return;
            }
            if (job == Job::posted) {
                // The production upstream marks the release after its 40ms F pulse.
                engine.release(engine.player, posted + .040, &offered);
                judging = posted + .040;
                votes = {};
                lastPixels.clear();
                lastObserved = -std::numeric_limits<double>::infinity();
                event = JengaEvent::released;
            }
            guard.lock();
            if (session.stop) return;
            session.offer = offer;
            session.delivered = false;
            session.ready = !offer;
            if (event != JengaEvent::none) session.event = event;
        }
    }
};

void worker(std::shared_ptr<JengaSession> session) {
    try {
        SessionWorker task{*session};
        task.run();
    } catch (...) {
        session->finish(JengaEvent::unavailable);
    }
}
} // namespace

JengaState::~JengaState() { stop(); }
JengaState::JengaState(JengaState&& from) noexcept = default;
JengaState& JengaState::operator=(JengaState&& from) noexcept {
    if (this != &from) {
        stop();
        session_ = std::move(from.session_);
        stalled_ = std::move(from.stalled_);
        retryAt_ = from.retryAt_;
        event = from.event;
    }
    return *this;
}
void JengaState::stop() {
    auto session = std::move(session_);
    if (!session) return;
    {
        std::lock_guard<std::mutex> hold(session->mutex);
        session->stop = true;
        session->offer.reset();
    }
    session->wake.notify_one();
}

std::optional<JengaDrop> jengaStep(Reader& reader, JengaState& state, std::uint64_t nowMs,
                                   const JengaOptions& options) {
    state.event = JengaEvent::none;
    if (!state.session_) {
        if (nowMs < state.retryAt_) return {};
        if (!hudVisible(reader)) {
            state.stalled_.clear();
            return {};
        }
        if (!state.stalled_.empty()) {
            const auto frame = reader.read(full);
            if (!validFrame(frame) || sameSample(state.stalled_, frame)) return {};
            state.stalled_.clear();
        }
        try {
            auto session = std::make_shared<JengaSession>();
            std::thread(worker, session).detach();
            state.session_ = std::move(session);
            state.event = JengaEvent::started;
        } catch (...) {
            state.event = JengaEvent::unavailable;
            state.retryAt_ = nowMs + 2000;
        }
        return {};
    }
    auto session = state.session_;
    {
        std::unique_lock<std::mutex> hold(session->mutex);
        state.event = std::exchange(session->event, JengaEvent::none);
        if (session->finished) {
            state.stalled_ = std::move(session->frozen);
            if (state.event == JengaEvent::unavailable) state.retryAt_ = nowMs + 2000;
            hold.unlock();
            state.stop();
            return {};
        }
        if (session->offer) return session->claim(nowMs);
        if (!session->ready) return {};
        session->ready = false;
    }
    const auto started = Clock::now();
    const Image frame = reader.read(full);
    const auto generated = reader.captureTimeSeconds();
    const auto ended = Clock::now();
    const double duration = std::chrono::duration<double>(ended - started).count();
    if (!validFrame(frame) || duration > 1.0) {
        state.stop();
        state.event = JengaEvent::stopped;
        return {};
    }
    try {
        session->pixels.resize(std::size_t(full.w) * full.h);
        for (int y = 0; y < full.h; ++y)
            std::copy_n(frame.pixels + y * frame.stride, full.w, session->pixels.data() + y * full.w);
    } catch (...) {
        state.stop();
        state.event = JengaEvent::unavailable;
        state.retryAt_ = nowMs + 2000;
        return {};
    }
    {
        std::lock_guard<std::mutex> hold(session->mutex);
        session->captureEnd = ended;
        session->captured = nowMs / 1000.0 + duration;
        session->observed = generated.value_or(nowMs / 1000.0 + duration / 2);
        session->inputLead = std::clamp(options.inputLeadMs, 0, 150) / 1000.0;
        session->job = Job::frame;
    }
    session->wake.notify_one();
    return {};
}

std::optional<JengaDrop> pollJengaDrop(JengaState& state,std::uint64_t nowMs) {
    if(!state.session_)return {};
    auto& session=*state.session_;
    std::lock_guard<std::mutex> lock(session.mutex);
    return session.claim(nowMs);
}
bool jengaDropValid(const JengaState& state, std::uint64_t nowMs) {
    if (!state.session_) return false;
    auto& session = *state.session_;
    std::lock_guard<std::mutex> hold(session.mutex);
    return session.offer && session.delivered && nowMs >= session.offer->atMs && nowMs <= session.offer->deadlineMs;
}
void jengaDropPosted(JengaState& state, std::uint64_t nowMs) {
    if (!state.session_) return;
    auto& s = *state.session_;
    std::lock_guard<std::mutex> hold(s.mutex);
    if (!s.offer || !s.delivered) return;
    s.offer.reset();
    s.posted = nowMs / 1000.0;
    s.job = Job::posted;
    s.wake.notify_one();
}
void jengaDropCancelled(JengaState& state) {
    if (!state.session_) return;
    auto& s = *state.session_;
    std::lock_guard<std::mutex> hold(s.mutex);
    if (!s.offer) return;
    s.offer.reset();
    s.job = Job::cancel;
    s.wake.notify_one();
}
} // namespace lite
