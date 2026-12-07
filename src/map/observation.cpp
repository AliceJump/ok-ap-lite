#include "observation.h"
#include "../components/catalog_internal.h"
#include "../components/verified_file.h"
#include "../jenga/vision_module.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>

namespace lite::map {
namespace {
namespace fs = std::filesystem;
using components::PackId;
struct Input {
    static constexpr int logicalW = 1920, logicalH = 1080, pitch = 4, guardW = logicalW / pitch;
    int area{}, w{}, h{};
    bool player{}, recentered{};
    std::vector<std::uint32_t> pixels, guard;
    bool matches(int id, bool pose, bool center) const {
        return area == id && player == pose && recentered == center;
    }
    void remember(const Image& image) {
        guard.resize(guardW * (logicalH / pitch));
        for (int y = 0; y < logicalH; y += pitch)
            for (int x = 0; x < logicalW; x += pitch)
                guard[guardW * (y / pitch) + x / pitch] = image.at(x, y);
    }
    bool copy(const Image& image) {
        if (!image || image.rect.x || image.rect.y || image.rect.w <= 0 || image.rect.h <= 0 ||
            image.stride < image.rect.w || image.rect.w > 16384 || image.rect.h > 16384 ||
            std::uint64_t(image.rect.w) * image.rect.h > 64000000)
            return false;
        w = image.rect.w;
        h = image.rect.h;
        pixels.resize(std::size_t(w) * h);
        for (int y = 0; y < h; ++y)
            std::copy_n(image.pixels + std::size_t(y) * image.stride, w, pixels.data() + std::size_t(y) * w);
        return true;
    }
    Image image() const {
        return {pixels.data(), w, {0, 0, w, h}};
    }
};
bool different(std::uint32_t a, std::uint32_t b) {
    for (int shift : {0, 8, 16})
        if (std::abs(int((a >> shift) & 255) - int((b >> shift) & 255)) > 18)
            return true;
    return false;
}
bool stillVisible(const Input& input, const Image& fresh, const std::optional<Marker>& arrow) {
    int checked = 0, changed = 0;
    for (int y = 80; y < 980; y += 32)
        for (int x = 80; x < 1792; x += 36) {
            const auto a = input.guard[Input::guardW * (y / Input::pitch) + x / Input::pitch], b = fresh.at(x, y);
            if (!(a & 0x00f0f0f0) && !(b & 0x00f0f0f0))
                continue;
            ++checked;
            changed += different(a, b);
        }
    if (changed * 20 > std::max(10, checked))
        return false;
    if (arrow) {
        checked = 0;
        changed = 0;
        const int cx = static_cast<int>(arrow->x * Input::logicalW / input.w) / Input::pitch * Input::pitch;
        const int cy = static_cast<int>(arrow->y * Input::logicalH / input.h) / Input::pitch * Input::pitch;
        for (int y = std::max(0, cy - 20); y < std::min(Input::logicalH, cy + 20); y += Input::pitch)
            for (int x = std::max(0, cx - 20); x < std::min(Input::logicalW, cx + 20); x += Input::pitch) {
                ++checked;
                changed +=
                    different(input.guard[Input::guardW * (y / Input::pitch) + x / Input::pitch], fresh.at(x, y));
            }
        if (changed * 10 > checked)
            return false;
    }
    return true;
}
class Backend {
  public:
    ~Backend() {
        releaseIndexes();
        vision_.reset();
        for (auto handle : pins_)
            CloseHandle(handle);
    }
    const Catalog& catalog() const {
        return catalog_;
    }
    void releaseIndexes() {
        if (context_ && destroy_)
            destroy_(context_);
        registered_.clear();
        context_ = nullptr;
    }
    bool open() {
        const auto id = PackId::maps;
        if (!lease_.acquire(id))
            return false;
        const auto* description = components::description(id);
        if (!description)
            return false;
        root_ = components::installedRoot(id);
        if (root_.empty())
            return false;
        // Read all data via the expected immutable layout and keep its verified files pinned
        // while the decoder/loader can still access them by name.
        auto pin = [&](const fs::path& name) {
            const auto i = std::find_if(description->members.begin(), description->members.end(),
                                        [&](const auto& entry) { return entry.path == name; });
            if (i == description->members.end())
                return false;
            auto file = components::installedFile(id, name);
            if (file.empty())
                return false;
            HANDLE handle = components::openVerifiedFile(file, i->bytes, i->sha256);
            if (handle == INVALID_HANDLE_VALUE)
                return false;
            pins_.push_back(handle);
            return true;
        };
        if (!pin(L"lang/map_names.json") || !pin(L"lang/map_ui.json"))
            return false;
        std::vector<std::wstring> folders;
        for (const auto& member : description->members) {
            if (member.path.filename() != L"map.json")
                continue;
            const auto dir = member.path.parent_path();
            if (dir.empty() || dir.has_parent_path() || !pin(member.path) || !pin(dir / L"reference.sift"))
                return false;
            folders.push_back(dir.wstring());
        }
        if (folders.empty() || !catalog_.load(root_, folders))
            return false;
        if (!vision_.load())
            return false;
        const auto abi = vision_.symbol<decltype(&okap_map_abi)>("okap_map_abi");
        if (!abi || abi() != 3)
            return false;
        create_ = vision_.symbol<decltype(create_)>("okap_map_create");
        destroy_ = vision_.symbol<decltype(destroy_)>("okap_map_destroy");
        reference_ = vision_.symbol<decltype(reference_)>("okap_map_reference");
        view_ = vision_.symbol<decltype(view_)>("okap_map_view");
        arrow_ = vision_.symbol<decltype(arrow_)>("okap_map_arrow");
        return create_ && destroy_ && reference_ && view_ && arrow_;
    }
    bool scan(const Input& input, std::atomic<bool>& stop, Scan& result, std::optional<Marker>& marker) {
        if (!context_)
            context_ = create_([](void* p) { return static_cast<std::atomic<bool>*>(p)->load(); }, &stop);
        if (!context_)
            return false;
        for (const auto& area : catalog_.areas()) {
            if (input.area && input.area != area.id)
                continue;
            if (std::find(registered_.begin(), registered_.end(), area.id) != registered_.end())
                continue;
            if (stop.load())
                return false;
            std::vector<unsigned char> bank;
            if (!readReferenceBank(root_ / std::to_wstring(area.id) / L"reference.sift", bank) ||
                !reference_(context_, area.id, area.width, area.height, bank.data(),
                            static_cast<unsigned>(bank.size())))
                return false;
            registered_.push_back(area.id);
        }
        auto image = input.image();
        View view;
        const int status = view_(context_, &image, input.area, &view);
        if (status < 0)
            return false;
        if (!status)
            return true;
        result.view = view;
        if (input.player) {
            Marker arrow;
            const int visible = arrow_(&image, 0, &arrow);
            if (visible < 0)
                return false;
            if (visible) {
                marker = arrow;
                result.player = position(catalog_, view, arrow, input.w, input.h, input.recentered);
            } else {
                Marker offscreen{};
                const int btn = arrow_(&image, 1, &offscreen);
                if (btn < 0)
                    return false;
                if (btn) {
                    marker = offscreen;
                    result.recenterButton = Point{static_cast<int>(std::nearbyint(offscreen.x * 1920. / input.w)),
                                                  static_cast<int>(std::nearbyint(offscreen.y * 1080. / input.h))};
                }
            }
        }
        return true;
    }

  private:
    components::Lease lease_;
    fs::path root_;
    Catalog catalog_;
    std::vector<HANDLE> pins_;
    VisionModule vision_;
    void* context_{};
    decltype(&okap_map_create) create_{};
    decltype(&okap_map_destroy) destroy_{};
    decltype(&okap_map_reference) reference_{};
    decltype(&okap_map_view) view_{};
    decltype(&okap_map_arrow) arrow_{};
    std::vector<int> registered_;
};
class NativeObservation final : public Observation {
  public:
    ~NativeObservation() override {
        {
            std::lock_guard<std::mutex> guard(lock_);
            stop_ = true;
        }
        wake_.notify_one();
        if (worker_.joinable())
            worker_.join();
    }
    bool open() override {
        return backend_.open();
    }
    const Catalog& catalog() const override {
        return backend_.catalog();
    }
    void suspend() override {
        std::lock_guard<std::mutex> guard(lock_);
        ++revision_;
        done_ = false;
        ready_ = false;
        discard_ = true;
        wake_.notify_one();
    }
    Scan read(daily::Frame& frame, int area, bool pose, bool recentered) override {
        auto image = frame.pixels().read({0, 0, 1920, 1080});
        if (!image || image.rect.x || image.rect.y || image.rect.w != 1920 || image.rect.h != 1080)
            return {};
        std::unique_lock<std::mutex> guard(lock_);
        if (failed_)
            throw RecognitionFailed{};
        if (done_) {
            done_ = false;
            if (input_.matches(area, pose, recentered) && stillVisible(input_, image, marker_))
                return result_;
        }
        if (!ready_ && !busy_) {
            input_.area = area;
            input_.player = pose;
            input_.recentered = recentered;
            input_.remember(image);
            // The chevron and landmark fit use the physical client pixels, including
            // non-1080p windows. Input positions are normalized after registration.
            if (!frame.pixels().snapshotPhysical([&](const Image& pixels) { return input_.copy(pixels); }))
                return {};
            ready_ = true;
            if (!worker_.joinable()) {
                try {
                    worker_ = std::thread(&NativeObservation::work, this);
                } catch (const std::system_error&) {
                    ready_ = false;
                    failed_ = true;
                    throw RecognitionFailed{};
                }
            }
            wake_.notify_one();
        }
        throw Pending{!hasScan_};
    }

  private:
    void work() {
        std::unique_lock<std::mutex> guard(lock_);
        for (;;) {
            const bool signaled =
                wake_.wait_for(guard, std::chrono::seconds(4), [&] { return ready_ || discard_ || stop_.load(); });
            if (stop_)
                return;
            if (discard_ || !signaled) {
                // Do not retain SIFT descriptors or a full screen while paused or waiting
                // at the arrival HUD. The small immutable catalogue remains valid.
                discard_ = false;
                hasScan_ = false;
                done_ = false;
                if (!ready_) {
                    Input empty;
                    input_ = std::move(empty);
                }
                guard.unlock();
                backend_.releaseIndexes();
                guard.lock();
                if (!ready_)
                    wake_.wait(guard, [&] { return ready_ || discard_ || stop_.load(); });
                if (stop_)
                    return;
                if (!ready_)
                    continue;
            }
            const auto revision = revision_;
            busy_ = true;
            ready_ = false;
            guard.unlock();
            Scan result;
            std::optional<Marker> marker;
            bool ok = false;
            try {
                ok = backend_.scan(input_, stop_, result, marker);
            } catch (const std::exception&) {
            }
            guard.lock();
            busy_ = false;
            if (revision != revision_)
                continue;
            result_ = std::move(result);
            marker_ = marker;
            done_ = true;
            hasScan_ = true;
            failed_ = !ok;
            if (!ok)
                return;
        }
    }
    std::atomic<bool> stop_{};
    Backend backend_;
    std::mutex lock_;
    std::condition_variable wake_;
    std::thread worker_;
    Input input_;
    Scan result_;
    std::optional<Marker> marker_;
    unsigned revision_{};
    bool ready_{}, busy_{}, done_{}, failed_{}, hasScan_{}, discard_{};
};
} // namespace
std::unique_ptr<Observation> observeMaps() {
    return std::make_unique<NativeObservation>();
}
} // namespace lite::map
