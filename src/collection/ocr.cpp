#include "ocr.h"
#include "ocr_freshness.h"
#include "ocr_model.h"
#include "rules.h"
#include "requirements.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <iterator>
#include <mutex>
#include <thread>

namespace lite {
namespace {
using Clock = std::chrono::steady_clock;
constexpr auto idle = std::chrono::seconds(3);
constexpr auto reuse = std::chrono::milliseconds(350);
constexpr auto refreshText = std::chrono::milliseconds(800);
struct Crop {
    Rect r;
    CollectionLanguage lang;
    double scale;
    bool transactional;
    // Set under the worker mutex as soon as a later capture contradicts this
    // request. Even if the old glyph reappears, that transaction needs a new read.
    bool superseded{};
    std::vector<std::uint32_t> pixels;
    std::vector<std::uint32_t> latestDisplay;
    std::vector<unsigned char> changedDuringRead;
    bool uncertainPending{};
    Crop(Image frame, CollectionLanguage language, double ratio, bool strict)
        : r(frame.rect), lang(language), scale(ratio), transactional(strict), pixels(std::size_t(r.w) * r.h) {
        for (int y = 0; y < r.h; ++y)
            std::copy_n(frame.pixels + y * frame.stride, r.w, pixels.data() + y * r.w);
    }
    bool sameRequest(Image im, CollectionLanguage l, double s) const {
        return lang == l && scale == s && r.x == im.rect.x && r.y == im.rect.y && r.w == im.rect.w &&
               r.h == im.rect.h;
    }
    bool stillVisible(Image im, const std::vector<OcrLine>& lines) const {
        int changed = 0;
        for (int y = 0; y < r.h; ++y) {
            auto* a = pixels.data() + r.w * y;
            auto* b = im.pixels + im.stride * y;
            for (int x = 0; x < r.w; ++x)
                if ((a[x] ^ b[x]) & 0xffffff) {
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
    collection::freshness::Match observe(Image live, const std::vector<OcrLine>& lines, bool reading) {
        using namespace collection::freshness;
        if(printedChanged(image(),live,lines)) {
            superseded = true;
            return Match::changedInk;
        }
        const Image previous = latestDisplay.empty() ? image() : Image{latestDisplay.data(), r.w, r};
        const auto match = compare(previous, live, lines, false);
        if (match == Match::changedInk && !reading) {
            superseded = true;
            return match;
        }
        if (match == Match::identical)
            return latestDisplay.empty() ? match : Match::sameInk;
        if (reading) {
            // The actual model boxes are unknown on a cold request. Keep an
            // local strength of each changing stroke until they become available, so a
            // number that changes and returns while inference runs cannot pass.
            uncertainPending |= match == Match::changedInk;
            if (changedDuringRead.empty())
                changedDuringRead.resize(pixels.size());
            const Exposure light(previous, live);
            for (int y = 0; y < r.h; ++y)
                for (int x = 0; x < r.w; ++x) {
                    const auto n = std::size_t(y) * r.w + x;
                    if (!light.same(previous.pixels[n], live.pixels[y * live.stride + x]))
                        changedDuringRead[n] =
                            std::max(changedDuringRead[n],
                                     static_cast<unsigned char>(inkEvidence(previous, live, x, y, 255, true)));
                }
        }
        if (latestDisplay.empty())
            latestDisplay.resize(pixels.size());
        for (int y = 0; y < r.h; ++y)
            std::copy_n(live.pixels + y * live.stride, r.w, latestDisplay.data() + y * r.w);
        return match;
    }
    void finishObservation(const std::vector<OcrLine>& lines) {
        using namespace collection::freshness;
        if (!changedDuringRead.empty()) {
            for (const auto& line : lines) {
                const auto area = line.box;
                const int scale = inkScale(image(), area);
                for (int y = std::max(0, area.y - r.y - 2);
                     !superseded && y < std::min(r.h, area.y - r.y + area.h + 2); ++y)
                    for (int x = std::max(0, area.x - r.x - 2); x < std::min(r.w, area.x - r.x + area.w + 2);
                         ++x) {
                        const auto n = std::size_t(y) * r.w + x;
                        if (changedDuringRead[n] >= scale) {
                            superseded = true;
                            break;
                        }
                    }
            }
            std::vector<unsigned char>().swap(changedDuringRead);
        }
        if (!superseded && uncertainPending && !latestDisplay.empty())
            superseded = compare(image(), {latestDisplay.data(), r.w, r}, lines) == Match::changedInk;
    }
};
struct Completed {
    std::shared_ptr<Crop> crop;
    OcrResult result;
    Clock::time_point at;
    bool corroborated{};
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
                    if (current == generation.load()) activeModel = model;
                }
                if (current == generation.load()) {
                    result = model->recognize(frame->image(), frame->scale, generation, current);
                } else {
                    // Cancellation may arrive while ONNX is constructing its sessions.
                    // Drop a superseded model outside the queue lock.
                    model.reset();
                    result = {OcrStatus::pending, {}};
                }
            } catch (const std::exception& ex) {
                auto msg = std::string(ex.what());
                result = {OcrStatus::unavailable, {}, std::wstring(msg.begin(), msg.end())};
            }
            guard.lock();
            if (current == generation.load() && !quit && result.status != OcrStatus::pending) {
                bool corroborated = false;
                if (frame->transactional) {
                    frame->finishObservation(result.lines);
                    const auto prior =
                        std::find_if(results.rbegin(), results.rend(), [&](const Completed& entry) {
                            return entry.crop->transactional &&
                                   entry.crop->sameRequest(frame->image(), frame->lang, frame->scale);
                        });
                    if (prior != results.rend()) {
                        corroborated = !frame->superseded && !prior->crop->superseded &&
                                       result.status == OcrStatus::ready &&
                                       prior->result.status == OcrStatus::ready &&
                                       collection::freshness::sameReading(prior->result.lines, result.lines);
                        results.erase(std::next(prior).base());
                    }
                }
                results.push_back({frame, std::move(result), Clock::now(), corroborated});
                // Also bound the memory retained by full-screen queries.
                std::size_t bytes = 0;
                for (auto i = results.rbegin(); i != results.rend(); ++i) {
                    bytes += (i->crop->pixels.size() + i->crop->latestDisplay.size()) * sizeof(std::uint32_t);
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
void GameOcr::shutdown() {
    std::unique_ptr<Impl> state;
    {
        std::lock_guard<std::mutex> lock(initMutex_);
        state = std::move(impl_);
    }
    state.reset();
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
    const Completed* accepted = nullptr;
    const std::vector<OcrLine>* knownLines = nullptr;
    for (auto i = state.results.begin(); i != state.results.end();) {
        if (!same(i->crop) || (exact && !i->crop->transactional)) {
            ++i;
            continue;
        }
        if (i->result.status == OcrStatus::unavailable && now - i->at < idle)
            return i->result;
        if (exact) {
            using namespace collection::freshness;
            knownLines = &i->result.lines;
            if (!i->crop->superseded && i->result.status == OcrStatus::ready && now - i->at < idle) {
                const auto match = i->crop->observe(source, i->result.lines, false);
                if (match == Match::identical || (match == Match::sameInk && i->corroborated)) {
                    if (now - i->at < refreshText)
                        return i->result;
                    accepted = &*i;
                }
            }
            // Keep this independent reading until the worker can compare it with
            // a recognition of the next captured image, including empty regions.
            break;
        }
        if (now - i->at <= reuse && i->crop->stillVisible(source, i->result.lines))
            return i->result;
        if (i->crop->transactional)
            ++i;
        else
            i = state.results.erase(i);
    }
    const auto usable = [&](const std::shared_ptr<Crop>& c) { return same(c) && (!exact || c->transactional); };
    if (exact) {
        const std::vector<OcrLine> empty;
        const auto inspect = [&](const std::shared_ptr<Crop>& candidate) {
            if (usable(candidate) && !candidate->superseded)
                candidate->observe(source, knownLines ? *knownLines : empty, true);
        };
        inspect(state.inFlight);
        for (const auto& candidate : state.pending)
            inspect(candidate);
    }
    if (!usable(state.inFlight) && std::none_of(state.pending.begin(), state.pending.end(), usable) &&
        state.pending.size() < 12) {
        if (!state.activeModel || !state.activeModel->supports(lang)) {
            const auto missing = collection::missingTextPacks(lang, false);
            if (!missing.empty())
                return {OcrStatus::unavailable, {}, L"请在组件管理中安装当前语言的文字识别引擎和模型。"};
        }
        state.pending.push_back(std::make_shared<Crop>(source, lang, scale, exact));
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
    return accepted ? accepted->result : OcrResult{OcrStatus::pending, {}};
}
} // namespace lite
