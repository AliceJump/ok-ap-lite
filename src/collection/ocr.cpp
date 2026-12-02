#include "ocr.h"
#include "ocr_model.h"
#include "rules.h"
#include "requirements.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace lite {
namespace {
using Clock = std::chrono::steady_clock;
constexpr auto idle = std::chrono::seconds(3);
constexpr auto reuse = std::chrono::milliseconds(350);
struct Crop {
    Rect r;
    CollectionLanguage lang;
    double scale;
    std::vector<std::uint32_t> pixels;
    Crop(Image frame, CollectionLanguage language, double ratio)
        : r(frame.rect), lang(language), scale(ratio), pixels(std::size_t(r.w) * r.h) {
        for (int y = 0; y < r.h; ++y)
            std::copy_n(frame.pixels + y * frame.stride, r.w, pixels.data() + y * r.w);
    }
    bool sameRequest(Image im, CollectionLanguage l, double s) const {
        return lang == l && scale == s && r.x == im.rect.x && r.y == im.rect.y && r.w == im.rect.w &&
               r.h == im.rect.h;
    }
    bool stillVisible(Image im, const std::vector<OcrLine>& lines, bool exact) const {
        int changed = 0;
        for (int y = 0; y < r.h; ++y) {
            auto* a = pixels.data() + r.w * y;
            auto* b = im.pixels + im.stride * y;
            for (int x = 0; x < r.w; ++x)
                if ((a[x] ^ b[x]) & 0xffffff) {
                    if (exact) return false;
                    ++changed;
                }
        }
        if (!changed)
            return true;
        // Revalidate foreground text on a moving, translucent background. Any
        // added or substantially altered bright glyph anywhere invalidates the
        // result. A newly selected different row is also a different request.
        if (lines.empty())
            return false;
        auto stroke = [](const std::uint32_t* row, int x) {
            auto value = [](std::uint32_t p) {
                return int((77 * ((p >> 16) & 255) + 150 * ((p >> 8) & 255) + 29 * (p & 255)) >> 8);
            };
            const int mid = value(row[x]);
            return mid >= 145 && mid - std::min(value(row[x - 2]), value(row[x + 2])) >= 42;
        };
        int stable = 0;
        for (int top = 0; top < r.h; top += 12)
            for (int left = 2; left < r.w - 2; left += 12) {
                int disagree = 0, feature = 0;
                for (int y = top; y < std::min(top + 12, r.h); ++y)
                    for (int x = left; x < std::min(left + 12, r.w - 2); ++x) {
                        const bool a = stroke(pixels.data() + y * r.w, x),
                                   b = stroke(im.pixels + y * im.stride, x);
                        disagree += a != b;
                        feature += a || b;
                    }
                if (disagree > 3 && disagree * 8 > feature)
                    return false;
                stable += feature - disagree;
            }
        return stable >= 14;
    }
    Image image() const { return {pixels.data(), r.w, r}; }
};
struct Completed {
    std::shared_ptr<Crop> crop;
    OcrResult result;
    Clock::time_point at;
};
} // namespace

struct GameOcr::Impl {
    std::mutex mutex;
    std::condition_variable wake;
    std::thread thread;
    std::atomic<std::uint64_t> generation{1};
    bool running{}, quit{}, unload{};
    std::deque<std::shared_ptr<Crop>> pending;
    std::shared_ptr<Crop> inFlight;
    std::deque<Completed> results;
    std::shared_ptr<collection::OcrModel> activeModel;

    void cancel(bool stop) {
        std::shared_ptr<collection::OcrModel> model;
        {
            std::lock_guard<std::mutex> guard(mutex);
            ++generation;
            pending.clear();
            results.clear();
            inFlight.reset();
            unload = true;
            quit = stop;
            model = activeModel;
        }
        if (model)
            model->cancel();
        wake.notify_all();
    }
    ~Impl() {
        cancel(true);
        if (thread.joinable())
            thread.join();
    }
    void work() {
        std::unique_lock<std::mutex> guard(mutex);
        for (;;) {
            if (pending.empty())
                wake.wait_for(guard, idle, [&] { return quit || unload || !pending.empty(); });
            if (quit || pending.empty()) {
                // Session destruction and CRT unload can take time. Release the
                // UI mutex before destroying either model.
                auto last = std::move(activeModel);
                results.clear();
                inFlight.reset();
                unload = false;
                guard.unlock();
                last.reset();
                guard.lock();
                if (!quit && !pending.empty())
                    continue;
                running = false;
                return;
            }
            unload = false;
            auto frame = pending.front();
            pending.pop_front();
            inFlight = frame;
            const auto current = generation.load();
            auto model = activeModel;
            const bool changeLanguage = model && !model->supports(frame->lang);
            if (changeLanguage)
                activeModel.reset();
            guard.unlock();
            OcrResult result;
            try {
                if (changeLanguage)
                    model.reset();
                if (!model) {
                    model = std::make_shared<collection::OcrModel>(frame->lang);
                    std::lock_guard<std::mutex> save(mutex);
                    activeModel = model;
                }
                result = model->recognize(frame->image(), frame->scale, generation, current);
            } catch (const std::exception& ex) {
                auto msg = std::string(ex.what());
                result = {OcrStatus::unavailable, {}, std::wstring(msg.begin(), msg.end())};
            }
            guard.lock();
            if (current == generation.load() && !quit && result.status != OcrStatus::pending) {
                results.push_back({frame, std::move(result), Clock::now()});
                // Also bound the memory retained by full-screen queries.
                std::size_t bytes = 0;
                for (auto i = results.rbegin(); i != results.rend(); ++i) {
                    bytes += i->crop->pixels.size() * sizeof(std::uint32_t);
                    if (bytes > 16 * 1024 * 1024 && i != results.rbegin()) {
                        results.erase(results.begin(), i.base());
                        break;
                    }
                }
                if (results.size() > 12)
                    results.pop_front();
            }
            if (inFlight == frame)
                inFlight.reset();
        }
    }
};
GameOcr::GameOcr() = default;
GameOcr::~GameOcr() = default;
void GameOcr::cancel() {
    Impl* state;
    {
        std::lock_guard<std::mutex> lock(initMutex_);
        state = impl_.get();
    }
    if (state)
        state->cancel(false);
    collection::releaseRules();
}
OcrResult GameOcr::read(Image source, CollectionLanguage lang, double scale) {
    return readSource(source,lang,scale,false);
}
OcrResult GameOcr::readExact(Image source, CollectionLanguage lang, double scale) {
    return readSource(source,lang,scale,true);
}
OcrResult GameOcr::readSource(Image source, CollectionLanguage lang, double scale, bool exact) {
    if (!source || !std::isfinite(scale) || scale <= 0 || source.rect.w < 1 || source.rect.h < 1 ||
        source.stride < source.rect.w || source.rect.w > 16384 || source.rect.h > 16384)
        return {};
    Impl* selected;
    {
        std::lock_guard<std::mutex> lock(initMutex_);
        if (!impl_)
            impl_ = std::make_unique<Impl>();
        selected = impl_.get();
    }
    auto& state = *selected;
    std::unique_lock<std::mutex> guard(state.mutex);
    auto same = [&](const std::shared_ptr<Crop>& c) { return c && c->sameRequest(source, lang, scale); };
    const auto now = Clock::now();
    for (auto i = state.results.begin(); i != state.results.end();) {
        if (!same(i->crop)) {
            ++i;
            continue;
        }
        if (i->result.status == OcrStatus::unavailable && now - i->at < idle)
            return i->result;
        if (now - i->at <= reuse && i->crop->stillVisible(source, i->result.lines, exact))
            return i->result;
        i = state.results.erase(i);
    }
    if (!same(state.inFlight) && std::none_of(state.pending.begin(), state.pending.end(), same) &&
        state.pending.size() < 12) {
        if(!state.activeModel || !state.activeModel->supports(lang)) {
            const auto missing=collection::missingTextPacks(lang,false);
            if(!missing.empty())return {OcrStatus::unavailable,{},L"请在组件管理中安装当前语言的文字识别引擎和模型。"};
        }
        state.pending.push_back(std::make_shared<Crop>(source, lang, scale));
        state.unload = false;
        if (!state.running) {
            if (state.thread.joinable())
                state.thread.join();
            state.running = true;
            try {
                state.thread = std::thread([&state] { state.work(); });
            } catch (...) {
                state.running = false;
                state.pending.clear();
                return {};
            }
        }
        state.wake.notify_one();
    }
    return {OcrStatus::pending, {}};
}
} // namespace lite
