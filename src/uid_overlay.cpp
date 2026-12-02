#include "uid_overlay.h"
#include "uid_patch.h"
#include "capture.h"
#include "jenga/vision_module.h"
#include <algorithm>
#include <atomic>
#include <memory>

namespace lite::uid {
bool readSurroundings(POINT origin, Rect area, Rect mask, Patch& out);
}
namespace lite {
namespace {
struct Source {
    HWND game{};
    DWORD pid{};
    POINT origin{};
    int w{}, h{};
    bool valid() const {
        RECT client{};
        POINT point{};
        DWORD current{};
        return game && GetForegroundWindow() == game && !IsIconic(game) &&
               GetWindowThreadProcessId(game, &current) && current == pid && GetClientRect(game, &client) &&
               ClientToScreen(game, &point) && point.x == origin.x && point.y == origin.y && client.right == w &&
               client.bottom == h;
    }
};
struct Backend {
    VisionModule module;
    uid::Processor patch{};
    bool ready() {
        if (!patch && module.load())
            patch = module.symbol<uid::Processor>("okap_uid_patch");
        return patch != nullptr;
    }
};
struct Work {
    Source source;
    Rect mask;
    bool inpaint = true;
    std::atomic<bool> canceled{false}, ready{false};
    uid::Patch patch;
};
struct Call {
    std::shared_ptr<Work> work;
    std::shared_ptr<Backend> backend;
};
void CALLBACK compute(PTP_CALLBACK_INSTANCE, void* context) {
    std::unique_ptr<Call> call(static_cast<Call*>(context));
    auto& work = *call->work;
    try {
        if (!work.canceled.load() && work.source.valid() && call->backend->ready()) {
            const auto& s = work.source;
            const auto area = uid::contextRect(work.mask, s.w, s.h, work.inpaint);
            uid::Patch raw;
            const bool got = work.inpaint ? uid::readSurroundings(s.origin, area, work.mask, raw)
                                          : uid::readWindowPatch(s.game, area, raw);
            if (got && !work.canceled.load() && s.valid()) {
                const Image img{raw.data(), area.w, area};
                uid::Patch result(size_t(work.mask.w) * work.mask.h);
                if (call->backend->patch(&img, &work.mask, work.inpaint ? 1 : 0, result.data(), work.mask.w) &&
                    !work.canceled.load() && s.valid())
                    work.patch = std::move(result);
            }
        }
    } catch (const std::exception&) { /* keep the safe cover and retry at the configured interval */
    }
    work.ready.store(true, std::memory_order_release);
}
} // namespace
struct UidOverlay::State {
    Source source;
    uid::Cache cache;
    uid::Window window;
    std::shared_ptr<Work> work;
    std::shared_ptr<Backend> backend;
    bool visible = false, inpaint = true, painted = false;
    unsigned interval = 1000;
    std::uint64_t next = 0, submitted = 0;
    ~State() { cancel(); }
    void cancel() {
        if (work)
            work->canceled.store(true);
        work.reset();
        backend.reset();
        next = 0;
    }
    void hide() {
        if (visible || work || backend) {
            visible = false;
            window.hide();
            cancel();
        }
    }
    void submit(std::uint64_t now) {
        auto job = std::make_shared<Work>();
        job->source = source;
        job->mask = cache.mask;
        job->inpaint = inpaint;
        if (!backend)
            backend = std::make_shared<Backend>();
        auto call = std::make_unique<Call>(Call{job, backend});
        if (TrySubmitThreadpoolCallback(compute, call.get(), nullptr)) {
            call.release();
            work = std::move(job);
            submitted = now;
        }
        next = now + std::max(10u, interval);
    }
};
UidOverlay::UidOverlay() = default;
UidOverlay::~UidOverlay() = default;
void UidOverlay::hide() {
    if (state_)
        state_->hide();
}
void UidOverlay::reset() { state_.reset(); }
HWND UidOverlay::window() const { return state_ ? state_->window.handle() : nullptr; }
unsigned UidOverlay::nextDelay(std::uint64_t now) const {
    if (!state_ || !state_->visible)
        return 0;
    if (state_->work)
        return now - state_->submitted < 1000 ? 25 : std::max(100u, std::min(1000u, state_->interval));
    return state_->next > now ? static_cast<unsigned>(std::min<std::uint64_t>(0x7fffffffu, state_->next - now))
                              : 10;
}
void UidOverlay::update(HWND game, bool enabled, bool inpaint, unsigned interval, std::uint64_t now) {
    if (!enabled) {
        reset();
        return;
    }
    if (!game || GetForegroundWindow() != game || !isGameWindow(game)) {
        hide();
        return;
    }
    Source s{};
    s.game = game;
    GetWindowThreadProcessId(game, &s.pid);
    RECT client{};
    if (!GetClientRect(game, &client) || client.right <= 0 || client.bottom <= 0 ||
        !ClientToScreen(game, &s.origin)) {
        hide();
        return;
    }
    s.w = client.right;
    s.h = client.bottom;
    if (!state_)
        state_ = std::make_unique<State>();
    auto& st = *state_;
    const bool switched = st.source.game != s.game || st.source.pid != s.pid || st.inpaint != inpaint;
    if (switched) {
        st.cancel();
        st.cache = {};
        st.painted = false;
    }
    const bool resize = st.cache.configure(s.w, s.h);
    if (resize || st.interval != interval) {
        st.cancel();
        if (resize)
            st.painted = false;
    }
    st.visible = true;
    st.source = s;
    st.inpaint = inpaint;
    st.interval = interval;
    if (st.cache.mask.w <= 0 || st.cache.mask.h <= 0) {
        st.hide();
        return;
    }
    bool repaint = !st.painted;
    if (st.work && st.work->ready.load(std::memory_order_acquire)) {
        const auto job = std::move(st.work);
        if (!job->canceled.load() && job->source.valid())
            repaint = st.cache.publish(job->source.w, job->source.h, std::move(job->patch)) || repaint;
    }
    st.painted = st.window.present(s.origin, st.cache.mask, st.cache.pixels, repaint);
    if(!st.painted){
        st.cancel();
        st.next=now+std::max(250u,interval);
        return;
    }
    if (!st.work && now >= st.next)
        st.submit(now);
}
} // namespace lite
