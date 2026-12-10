#include "runtime_bridge.h"
#include "../patrol/scheduler.h"

#include "kibo_hunt.h"
#include "vision_client.h"
#include "../combat/hud.h"
#include "../components/catalog_internal.h"
#include "../components/verified_file.h"
#include "../local_files.h"
#include "../map/teleport.h"
#include "../realtime/wake.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

namespace lite::route {
namespace {
namespace fs = std::filesystem;

class MemoryReader final : public Reader {
  public:
    explicit MemoryReader(const FrameBuffer& fb) : fb_(fb) {}

    Image read(Rect region) override {
        if (!fb_ || region.w <= 0 || region.h <= 0)
            return {};
        const int x = std::max(0, region.x);
        const int y = std::max(0, region.y);
        const int right = std::min(fb_.width, region.x + region.w);
        const int bottom = std::min(fb_.height, region.y + region.h);
        if (right <= x || bottom <= y)
            return {};
        return {fb_.bgra.data() + static_cast<std::size_t>(y) * fb_.width + x, fb_.width,
                {x, y, right - x, bottom - y}};
    }

  private:
    const FrameBuffer& fb_;
};

struct KeyBit {
    std::uint32_t bit;
    WORD vk;
};

constexpr KeyBit kKeyBits[]{
    {kKeyW, 'W'},
    {kKeyA, 'A'},
    {kKeyS, 'S'},
    {kKeyD, 'D'},
    {kKeySpace, VK_SPACE},
    {kKeyCtrl, VK_LCONTROL},
};

void syncHeldKeys(GameKeys& keys, std::uint32_t& current, std::uint32_t target) {
    for (const auto& kb : kKeyBits) {
        if ((current & kb.bit) && !(target & kb.bit))
            keys.setTaskKey(kb.vk, false);
    }
    for (const auto& kb : kKeyBits) {
        if (!(current & kb.bit) && (target & kb.bit))
            keys.setTaskKey(kb.vk, true);
    }
    current = target;
}

bool captureToBuffer(daily::Frame& frame, FrameBuffer& out) {
    const Image img = frame.pixels().read({0, 0, 1920, 1080});
    if (!img || img.rect.w <= 0 || img.rect.h <= 0 || !img.pixels || img.stride < img.rect.w)
        return false;
    out.width = img.rect.w;
    out.height = img.rect.h;
    out.bgra.resize(static_cast<std::size_t>(out.width) * out.height);
    for (int y = 0; y < out.height; ++y) {
        std::copy_n(img.pixels + static_cast<std::size_t>(y) * img.stride, out.width,
                    out.bgra.data() + static_cast<std::size_t>(y) * out.width);
    }
    return true;
}

bool sendMiddleMouse(bool down) {
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
    return SendInput(1, &input, sizeof(input)) == 1;
}

bool sendRelativeMouseTurn(HWND game, int dx, int dy) {
    if (!game || GetForegroundWindow() != game)
        return false;
    constexpr int kSteps = 3;
    int sentX = 0, sentY = 0;
    for (int step = 1; step <= kSteps; ++step) {
        if (GetForegroundWindow() != game)
            return false;
        const int targetX = (dx * step) / kSteps;
        const int targetY = (dy * step) / kSteps;
        const int stepX = targetX - sentX;
        const int stepY = targetY - sentY;
        sentX = targetX;
        sentY = targetY;
        if (stepX || stepY) {
            INPUT input{};
            input.type = INPUT_MOUSE;
            input.mi.dx = stepX;
            input.mi.dy = stepY;
            input.mi.dwFlags = MOUSEEVENTF_MOVE;
            if (SendInput(1, &input, sizeof(input)) != 1)
                return false;
        }
        if (step < kSteps)
            Sleep(2);
    }
    return true;
}

} // namespace

std::filesystem::path defaultRoutesRoot() {
    const auto base = files::dataRoot();
    return base.empty() ? std::filesystem::path{} : base / L"routes";
}

VerifiedMapAssets::~VerifiedMapAssets() {
    for (HANDLE h : pins)
        CloseHandle(h);
}

bool VerifiedMapAssets::open(bool requireVisionAssets) {
    const auto id = components::PackId::maps;
    if (!lease.acquire(id))
        return false;
    const auto* description = components::description(id);
    if (!description)
        return false;
    root = components::installedRoot(id);
    if (root.empty())
        return false;
    auto pin = [&](const fs::path& name) {
        const auto i = std::find_if(description->members.begin(), description->members.end(),
                                    [&](const auto& entry) { return entry.path == name; });
        if (i == description->members.end())
            return false;
        const auto file = components::installedFile(id, name);
        if (file.empty())
            return false;
        HANDLE handle = components::openVerifiedFile(file, i->bytes, i->sha256);
        if (handle == INVALID_HANDLE_VALUE)
            return false;
        pins.push_back(handle);
        return true;
    };
    if (!pin(L"lang/map_names.json") || !pin(L"lang/map_ui.json"))
        return false;
    std::vector<std::wstring> folders;
    for (const auto& member : description->members) {
        if (member.path.filename() != L"map.json")
            continue;
        const auto dir = member.path.parent_path();
        if (dir.empty() || dir.has_parent_path() || !pin(member.path))
            return false;
        if (requireVisionAssets) {
            if (!pin(dir / L"reference.sift"))
                return false;
            const auto refJpg = dir / L"reference.jpg";
            const bool hasRefJpg = std::any_of(description->members.begin(), description->members.end(),
                                               [&](const auto& e) { return e.path == refJpg; });
            if (hasRefJpg && !pin(refJpg))
                return false;
        }
        folders.push_back(dir.wstring());
    }
    return !folders.empty() && catalog.load(root, folders);
}

struct RouteRunner::Impl final : RouteHost {
    enum class RpcKind {
        none,
        capture,
        isMapHud,
        ocr,
        setHeldKeys,
        sendKey,
        middleClick,
        teleport,
        playerPos,
        returnHud,
        combatStep,
        endCombat,
    };

    RouteRequest request;
    VerifiedMapAssets maps;
    RouteVision vision;

    std::atomic<bool> started{false};
    std::atomic<bool> cancelled{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> finished{false};
    std::atomic<HWND> gameHwnd{nullptr};
    std::atomic<std::uint64_t> baseActiveMs{0};
    std::atomic<std::uint64_t> baseTickMs{0};
    std::atomic<bool> prevSpaceDown{false};

    mutable std::mutex mutex;
    std::condition_variable cv;
    std::condition_variable rpcCv;

    RouteResult finalResult;
    std::optional<Route> updatedRoute;
    std::wstring statusText = L"正在初始化路线";
    std::wstring uiStatus_;

    // Cooperative UI-thread RPC payload
    RpcKind rpcKind = RpcKind::none;
    bool rpcDone = false;
    bool rpcOk = false;
    bool rpcOcrUnavailable = false;
    Rect rpcRect{};
    std::vector<std::wstring> rpcOcrLines;
    FrameBuffer rpcFrame;
    std::uint32_t rpcKeyMask{};
    int rpcVk{};
    unsigned rpcDownMs{};
    unsigned rpcAfterMs{};
    int rpcAreaId{};
    int rpcWaypointId{};
    RouteOutcome rpcOutcome = RouteOutcome::completed;
    std::wstring rpcMessage;
    map::Position rpcPos{};
    bool rpcCombatExtraSignal = false;
    bool rpcCombatActive = false;
    std::wstring rpcCombatError;

    // UI-thread-only transient state (no locking needed beyond UI thread)
    std::uint32_t appliedHeldMask_{};
    std::uint64_t actionReleaseAt_{};
    std::uint64_t actionTailUntil_{};
    bool waitingMiddleRelease_{};
    int heldTransientVk_{};
    bool teleportAckPending_{};
    std::unique_ptr<map::Teleport> activeTeleport_;
    bool returnNavReset_{};

    std::thread worker;

    ~Impl() override { joinWorker(); }

    void joinWorker() {
        cancelled.store(true);
        paused.store(false);
        if (request.control)
            request.control->cancel.store(true);
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (rpcKind != RpcKind::none && !rpcDone) {
                rpcOk = false;
                rpcOutcome = RouteOutcome::cancelled;
                rpcMessage = L"已取消。";
                rpcDone = true;
            }
        }
        cv.notify_all();
        rpcCv.notify_all();
        if (worker.joinable())
            worker.join();
    }

    void setStatus(std::wstring_view phase, std::wstring_view text) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            statusText.assign(text);
        }
        if (request.onState)
            request.onState(phase, text);
    }

    // RouteHost overrides (called on worker thread)
    const map::Catalog& mapCatalog() const override { return maps.catalog; }

    double activeTimeSec() const override {
        const auto base = baseActiveMs.load();
        if (paused.load())
            return static_cast<double>(base) / 1000.0;
        const auto now = GetTickCount64();
        const auto ref = baseTickMs.load();
        const auto extra = (ref && now > ref) ? (now - ref) : 0;
        return static_cast<double>(base + extra) / 1000.0;
    }

    double monotonicSec() const override { return static_cast<double>(GetTickCount64()) / 1000.0; }

    void sleepSec(double seconds) override {
        if (seconds <= 0.0)
            return;
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                  std::chrono::duration<double>(seconds));
        std::unique_lock<std::mutex> lock(mutex);
        while (!cancelled.load()) {
            if (request.control && (request.control->cancel.load() || request.control->save.load()))
                break;
            if (!paused.load()) {
                if (cv.wait_until(lock, deadline) == std::cv_status::timeout)
                    break;
            } else {
                cv.wait(lock);
            }
        }
    }

    bool canDrive() const override {
        if (cancelled.load() || paused.load())
            return false;
        if (request.control && request.control->cancel.load())
            return false;
        const HWND g = gameHwnd.load();
        return g != nullptr && GetForegroundWindow() == g;
    }

    bool isCancelled() const override {
        return cancelled.load() || (request.control && request.control->cancel.load());
    }

    bool isPaused() const override { return paused.load(); }

    template <class Setup> bool callUiRpc(RpcKind kind, Setup&& setup) {
        if (isCancelled())
            return false;
        std::unique_lock<std::mutex> lock(mutex);
        rpcKind = kind;
        rpcDone = false;
        rpcOk = false;
        rpcOcrUnavailable = false;
        rpcOutcome = RouteOutcome::completed;
        rpcMessage.clear();
        setup();
        rpcCv.wait(lock, [&] { return rpcDone || cancelled.load() || (request.control && request.control->cancel.load()); });
        const bool ok = !isCancelled() && rpcOk;
        rpcKind = RpcKind::none;
        rpcDone = false;
        return ok;
    }

    bool captureNextFrame(FrameBuffer& out) override {
        return callUiRpc(RpcKind::capture, [&] { rpcFrame = FrameBuffer{}; }) &&
               ([&] {
                   std::lock_guard<std::mutex> lock(mutex);
                   out = std::move(rpcFrame);
                   return static_cast<bool>(out);
               })();
    }

    bool captureManualFrame(FrameBuffer& out) override { return captureNextFrame(out); }

    bool captureRecordingFrame(FrameBuffer& out, bool& transientWait) override {
        if (isPaused() || !canDrive()) {
            transientWait = true;
            return false;
        }
        transientWait = false;
        return captureNextFrame(out);
    }

    RecordingKeys sampleRecordingKeys() override {
        RecordingKeys rk{};
        if (!canDrive())
            return rk;
        const auto& km = globalKeyMapping();
        const SHORT spaceState = GetAsyncKeyState(km.recordingVk("space"));
        rk.spaceDown = (spaceState & 0x8000) != 0;
        const bool prev = prevSpaceDown.exchange(rk.spaceDown);
        rk.spacePressedEdge = (!prev && ((spaceState & 0x8001) != 0));
        rk.ctrlDown = (GetAsyncKeyState(km.recordingVk("ctrl")) & 0x8000) != 0;
        for (const char* name : {"w", "a", "s", "d"}) {
            if ((GetAsyncKeyState(km.recordingVk(name)) & 0x8000) != 0) {
                rk.wasdDown = true;
                break;
            }
        }
        return rk;
    }

    std::unique_ptr<Locator> createLocator(const map::Area& area, map::XY origin) override {
        struct HandleLocator final : Locator {
            MinimapLocatorHandle handle;
            map::XY position() const override { return handle.position(); }
            double areaRotationDeg() const override { return handle.rotationDeg(); }
            std::optional<map::XY> locate(const FrameBuffer& frame, int radius) override {
                return handle ? handle.locate(frame.image(), radius) : std::nullopt;
            }
        };
        auto h = vision.createLocator(area, origin);
        if (!h)
            return nullptr;
        auto loc = std::make_unique<HandleLocator>();
        loc->handle = std::move(h);
        return loc;
    }

    std::optional<double> minimapHeading(const FrameBuffer& frame, bool camera) override {
        return vision ? vision.minimapHeading(frame.image(), camera) : std::nullopt;
    }

    bool isMapHud(const FrameBuffer&) override { return callUiRpc(RpcKind::isMapHud, [] {}); }

    std::optional<bool> ocrRiding(const FrameBuffer&) override {
        std::vector<std::wstring> lines;
        const Rect ridingRect = daily::relative(0.79, 0.525, 0.992, 0.79);
        const bool ok = callUiRpc(RpcKind::ocr, [&] {
            rpcRect = ridingRect;
            rpcOcrLines.clear();
        });
        if (!ok)
            return std::nullopt;
        {
            std::lock_guard<std::mutex> lock(mutex);
            lines = rpcOcrLines;
        }
        for (const auto& text : lines) {
            if (maps.catalog.matches(map::Label::mount, text))
                return false;
        }
        for (const auto& text : lines) {
            if (maps.catalog.matches(map::Label::flying, text))
                return true;
        }
        return std::nullopt;
    }

    bool hasSkipDialog(const FrameBuffer& frame) override {
        MemoryReader reader(frame);
        return findTemplate(reader, "skip_dialog").has_value();
    }

    bool hasMarkerDistance(const FrameBuffer&, Rect box) override {
        std::vector<std::wstring> lines;
        const bool ok = callUiRpc(RpcKind::ocr, [&] {
            rpcRect = box;
            rpcOcrLines.clear();
        });
        if (!ok)
            return false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            lines = rpcOcrLines;
        }
        for (const auto& text : lines) {
            if (maps.catalog.matches(map::Label::markerDistance, text))
                return true;
        }
        return false;
    }

    std::array<double, 3> teamContrasts(const FrameBuffer& frame) override {
        MemoryReader reader(frame);
        return combat::badgeContrasts(reader);
    }

    bool battleVisible(const FrameBuffer& frame) override {
        MemoryReader reader(frame);
        return combat::battleVisible(reader);
    }

    bool onFootAttackVisible(const FrameBuffer& frame) override {
        MemoryReader reader(frame);
        return combat::onFootAttackVisible(reader);
    }

    std::optional<int> bossHealthWidth(const FrameBuffer& frame) override {
        MemoryReader reader(frame);
        return combat::bossHealthWidth(reader);
    }

    bool hasKiboTargetLock(const FrameBuffer& frame) override {
        return route::hasKiboTargetLock(frame.image());
    }

    std::optional<bool> detectShinyCnn(const FrameBuffer& frame) override {
        if (const auto* cnn = vision ? vision.shinyCnn() : nullptr)
            return !cnn->detect(frame.image()).empty();
        return std::nullopt;
    }

    std::vector<MarkerPoint> detectShinyMarkers(const FrameBuffer& frame) override {
        if (const auto* cnn = vision ? vision.shinyCnn() : nullptr)
            return cnn->detect(frame.image());
        const auto view = makeHuntView(frame.image());
        return specialKiboMarkers(view);
    }

    bool extractSceneJpeg(const FrameBuffer& frame, std::vector<unsigned char>& outJpeg) override {
        return vision && vision.extractSceneJpeg(frame.image(), outJpeg);
    }

    std::shared_ptr<void> captureScenery(const FrameBuffer& frame) override {
        if (!vision)
            return nullptr;
        auto h = vision.createSceneryFromFrame(frame.image());
        return h ? std::make_shared<SceneryHandle>(std::move(h)) : nullptr;
    }

    std::shared_ptr<void> decodeScenery(const std::vector<unsigned char>& sceneJpeg) override {
        if (!vision)
            return nullptr;
        auto h = vision.decodeSceneryJpeg(sceneJpeg);
        return h ? std::make_shared<SceneryHandle>(std::move(h)) : nullptr;
    }

    std::optional<SceneMatchInfo> matchScenery(const std::shared_ptr<void>& reference,
                                               const std::shared_ptr<void>& current) override {
        const auto* ref = static_cast<const SceneryHandle*>(reference.get());
        const auto* cur = static_cast<const SceneryHandle*>(current.get());
        if (!ref || !cur || !*ref || !*cur)
            return std::nullopt;
        auto m = ref->match(*cur);
        if (!m)
            return std::nullopt;
        SceneMatchInfo info;
        info.rotX = m.rotX();
        info.rotY = m.rotY();
        info.parallax = m.parallax();
        info.handle = std::make_shared<SceneMatchHandle>(std::move(m));
        return info;
    }

    std::optional<double> verticalSteps(const SceneMatchInfo& anchor, const SceneMatchInfo& after) override {
        const auto* a = static_cast<const SceneMatchHandle*>(anchor.handle.get());
        const auto* b = static_cast<const SceneMatchHandle*>(after.handle.get());
        return (a && b && *a && *b) ? a->verticalSteps(*b) : std::nullopt;
    }

    void setHeldKeys(std::uint32_t mask) override {
        callUiRpc(RpcKind::setHeldKeys, [&] { rpcKeyMask = mask; });
    }

    bool pulseKeys(std::uint32_t mask, double seconds, const std::function<void()>& waitSlice) override {
        setHeldKeys(mask);
        struct Release {
            Impl& self;
            ~Release() { self.setHeldKeys(kKeyNone); }
        } guard{*this};
        const double deadline = activeTimeSec() + std::max(0.0, seconds);
        while (activeTimeSec() < deadline) {
            if (!canDrive())
                return false;
            if (waitSlice)
                waitSlice();
            const double remaining = deadline - activeTimeSec();
            if (remaining > 0.0)
                sleepSec(std::min(0.035, remaining));
        }
        return true;
    }

    bool sendKey(int vk, unsigned downMs, unsigned afterMs) override {
        return callUiRpc(RpcKind::sendKey, [&] {
            rpcVk = vk;
            rpcDownMs = downMs;
            rpcAfterMs = afterMs;
        });
    }

    bool middleClick(unsigned downMs, unsigned afterMs) override {
        return callUiRpc(RpcKind::middleClick, [&] {
            rpcDownMs = downMs;
            rpcAfterMs = afterMs;
        });
    }

    bool routeTurn(int dx, int dy) override { return sendRelativeMouseTurn(gameHwnd.load(), dx, dy); }

    bool teleportTo(int areaId, int waypointId, RouteOutcome& errKind, std::wstring& err) override {
        const bool ok = callUiRpc(RpcKind::teleport, [&] {
            rpcAreaId = areaId;
            rpcWaypointId = waypointId;
        });
        std::lock_guard<std::mutex> lock(mutex);
        errKind = rpcOutcome;
        err = rpcMessage;
        return ok;
    }

    bool returnMapHud(std::wstring& err) override {
        const bool ok = callUiRpc(RpcKind::returnHud, [] {});
        std::lock_guard<std::mutex> lock(mutex);
        err = rpcMessage;
        return ok;
    }

    bool getPlayerPosition(map::Position& out, std::wstring& err) override {
        const bool ok = callUiRpc(RpcKind::playerPos, [] {});
        std::lock_guard<std::mutex> lock(mutex);
        out = rpcPos;
        err = rpcMessage;
        return ok;
    }

    CombatOnceResult runCombatOnce(ShinyBossProgress& progress,
                                   const std::function<void(const FrameBuffer&)>& inspectFrameFn) override {
        CombatOnceResult res{};
        const double startedAt = activeTimeSec();
        bool extraSignal = false;
        while (!isCancelled()) {
            FrameBuffer fb;
            bool active = false;
            std::wstring combatErr;
            const bool ok = callUiRpc(RpcKind::combatStep, [&] {
                rpcCombatExtraSignal = extraSignal;
                rpcCombatActive = false;
                rpcCombatError.clear();
                rpcFrame = FrameBuffer{};
            });
            if (!ok)
                break;
            {
                std::lock_guard<std::mutex> lock(mutex);
                active = rpcCombatActive;
                combatErr = rpcCombatError;
                fb = std::move(rpcFrame);
            }
            if (!combatErr.empty()) {
                res.fatalOutcome = RouteOutcome::combatTeamError;
                res.error = combatErr;
                callUiRpc(RpcKind::endCombat, [] {});
                return res;
            }
            if (fb && inspectFrameFn)
                inspectFrameFn(fb);
            if (active)
                res.entered = true;
            if (!active) {
                if (res.entered)
                    break;
                if (!fb || !hasKiboTargetLock(fb))
                    break;
                extraSignal = true;
                continue;
            }
            extraSignal = fb && hasKiboTargetLock(fb);
            if (res.entered && fb &&
                progress.checkShouldReposition(startedAt, activeTimeSec(), extraSignal,
                                               [&] { return bossHealthWidth(fb); })) {
                res.repositionRequested = true;
                callUiRpc(RpcKind::endCombat, [] {});
                return res;
            }
            sleepSec(0.03);
        }
        callUiRpc(RpcKind::endCombat, [] {});
        return res;
    }

    void onRecordingState(std::wstring_view phase, std::wstring_view text) override { setStatus(phase, text); }

    void onProgressInfo(ProgressKind kind, std::wstring_view value) override {
        if (kind == ProgressKind::route)
            setStatus(L"running", value);
    }

    void onShinyPaused(std::wstring_view message, const FrameBuffer&) override {
        setStatus(L"shiny", message);
    }

    void runWorkerMain() {
        RouteResult out;
        std::optional<Route> outRoute;
        const fs::path root = request.routesRoot.empty() ? defaultRoutesRoot() : request.routesRoot;
        if (root.empty()) {
            out = {RouteOutcome::navigationError, L"未能定位路线保存目录。"};
        } else {
            RouteStore store(root, root.parent_path() / L"route_plans.json");
            RouteEngine engine(*this);
            switch (request.mode) {
            case RouteRequest::Mode::queue:
                out = engine.runQueue(store, request.queue, request.repeat);
                break;
            case RouteRequest::Mode::singleRoute:
                out = engine.runQueue(store, {}, false, request.routeKey);
                break;
            case RouteRequest::Mode::createRoute: {
                if (!request.control)
                    request.control = std::make_shared<RecordingControl>();
                Route created;
                out = engine.createRoute(request.newName, request.newType, store, *request.control, created);
                if (out.ok())
                    outRoute = std::move(created);
                break;
            }
            case RouteRequest::Mode::editSegment: {
                if (!request.control)
                    request.control = std::make_shared<RecordingControl>();
                Route loaded, updated;
                std::wstring err;
                if (!store.load(request.routeKey, maps.catalog, loaded, err)) {
                    out = {RouteOutcome::navigationError, err};
                } else {
                    out = engine.editSegment(loaded, request.segmentIndex, store, *request.control, updated,
                                             request.subrouteIndex);
                    if (out.ok())
                        outRoute = std::move(updated);
                }
                break;
            }
            case RouteRequest::Mode::previewSegment: {
                if (!request.control)
                    request.control = std::make_shared<RecordingControl>();
                Route loaded;
                std::wstring err;
                if (!store.load(request.routeKey, maps.catalog, loaded, err)) {
                    out = {RouteOutcome::navigationError, err};
                } else {
                    out = engine.previewSegment(loaded, request.segmentIndex, *request.control, request.subrouteIndex);
                }
                break;
            }
            case RouteRequest::Mode::patrolQueue:
            case RouteRequest::Mode::patrolSingle: {
                patrol::PatrolStore pstore;
                const std::wstring single =
                    request.mode == RouteRequest::Mode::patrolSingle ? request.routeKey : L"";
                out = patrol::PatrolScheduler::runQueue(*this, pstore, request.queue, single, request.onPatrolProgress);
                break;
            }
            case RouteRequest::Mode::patrolCapturePoint: {
                patrol::PatrolPoint captured{};
                out = patrol::PatrolScheduler::capturePoint(*this, request.patrolAreaId, captured);
                if (request.onPatrolCaptured) {
                    if (out.ok())
                        request.onPatrolCaptured(captured, L"");
                    else
                        request.onPatrolCaptured(std::nullopt, out.message);
                }
                break;
            }
            }
        }
        setHeldKeys(kKeyNone);
        {
            std::lock_guard<std::mutex> lock(mutex);
            finalResult = out;
            updatedRoute = std::move(outRoute);
            if (!out.message.empty())
                statusText = out.message;
        }
        finished.store(true);
        if (request.onFinished)
            request.onFinished(finalResult, updatedRoute);
    }

    void resolveRpc(bool ok, RouteOutcome outcome = RouteOutcome::completed, std::wstring msg = {}) {
        std::lock_guard<std::mutex> lock(mutex);
        rpcOk = ok;
        rpcOutcome = outcome;
        rpcMessage = std::move(msg);
        rpcDone = true;
        rpcCv.notify_all();
    }

    void resetTransientUi(GameKeys& keys, ScreenReader&, Gameplay& gameplay) {
        if (waitingMiddleRelease_) {
            sendMiddleMouse(false);
            waitingMiddleRelease_ = false;
        }
        if (heldTransientVk_) {
            keys.setTaskKey(static_cast<WORD>(heldTransientVk_), false);
            heldTransientVk_ = 0;
        }
        teleportAckPending_ = false;
        if (appliedHeldMask_)
            syncHeldKeys(keys, appliedHeldMask_, kKeyNone);
        if (activeTeleport_)
            activeTeleport_->suspend();
        actionReleaseAt_ = actionTailUntil_ = 0;
        gameplay.reset(keys);
    }
};

RouteRunner::RouteRunner() = default;
RouteRunner::~RouteRunner() {
    if (impl_)
        impl_->joinWorker();
}

void RouteRunner::start(RouteRequest request) {
    impl_ = std::make_unique<Impl>();
    impl_->request = std::move(request);
}

void RouteRunner::notifyControl() {
    if (!impl_)
        return;
    impl_->cv.notify_all();
    impl_->rpcCv.notify_all();
}

bool RouteRunner::isRecording() const {
    if (!impl_)
        return false;
    return impl_->request.mode == RouteRequest::Mode::createRoute ||
           impl_->request.mode == RouteRequest::Mode::editSegment;
}

bool RouteRunner::isFinished() const { return impl_ && impl_->finished.load(); }

std::wstring RouteRunner::statusSnapshot() const {
    if (!impl_)
        return {};
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->statusText;
}

const RouteResult& RouteRunner::result() const {
    static const RouteResult kEmpty;
    return impl_ ? impl_->finalResult : kEmpty;
}

daily::Tick RouteRunner::step(HWND game, daily::Frame& frame, daily::Navigation& nav, GameKeys& keys,
                              ScreenReader& screen, Gameplay& gameplay, HWND owner, const TaskOptions& options,
                              combat::CharacterLibrary& library, std::uint64_t nowMs, std::uint64_t activeMs) {
    if (!impl_)
        return {daily::Status::failed, {}, 0, L"路线任务未初始化"};
    Impl& s = *impl_;
    s.gameHwnd.store(game);
    s.paused.store(false);
    s.baseActiveMs.store(activeMs);
    s.baseTickMs.store(GetTickCount64());
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.uiStatus_ = s.statusText;
    }

    if (s.finished.load()) {
        const bool ok = s.finalResult.outcome == RouteOutcome::completed ||
                        s.finalResult.outcome == RouteOutcome::shinyPaused;
        return {ok ? daily::Status::done : daily::Status::failed, {}, 0, s.uiStatus_.c_str()};
    }

    if (!s.started.exchange(true)) {
        if (!s.maps.open() || !s.vision.open()) {
            s.finished.store(true);
            s.finalResult = {RouteOutcome::navigationError, L"无法加载地图或路线视觉组件。"};
            s.uiStatus_ = s.finalResult.message;
            return {daily::Status::failed, {}, 0, s.uiStatus_.c_str()};
        }
        s.worker = std::thread([&s] { s.runWorkerMain(); });
    }

    if (s.actionReleaseAt_) {
        if (nowMs < s.actionReleaseAt_) {
            const unsigned left = static_cast<unsigned>(std::min<std::uint64_t>(50, s.actionReleaseAt_ - nowMs));
            return {daily::Status::running, {}, left, s.uiStatus_.c_str()};
        }
        if (s.waitingMiddleRelease_) {
            sendMiddleMouse(false);
            s.waitingMiddleRelease_ = false;
        }
        if (s.heldTransientVk_) {
            keys.setTaskKey(static_cast<WORD>(s.heldTransientVk_), false);
            s.heldTransientVk_ = 0;
        }
        s.actionReleaseAt_ = 0;
    }

    if (s.actionTailUntil_) {
        if (nowMs < s.actionTailUntil_) {
            const unsigned left = static_cast<unsigned>(std::min<std::uint64_t>(50, s.actionTailUntil_ - nowMs));
            return {daily::Status::running, {}, left, s.uiStatus_.c_str()};
        }
        s.actionTailUntil_ = 0;
        s.resolveRpc(true);
        return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
    }

    Impl::RpcKind kind = Impl::RpcKind::none;
    Rect ocrRect{};
    std::uint32_t targetKeyMask = 0;
    int vk = 0, areaId = 0, wpId = 0;
    unsigned downMs = 0, afterMs = 0;
    bool extraCombat = false;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.rpcKind != Impl::RpcKind::none && !s.rpcDone) {
            kind = s.rpcKind;
            ocrRect = s.rpcRect;
            targetKeyMask = s.rpcKeyMask;
            vk = s.rpcVk;
            downMs = s.rpcDownMs;
            afterMs = s.rpcAfterMs;
            areaId = s.rpcAreaId;
            wpId = s.rpcWaypointId;
            extraCombat = s.rpcCombatExtraSignal;
        }
    }

    switch (kind) {
    case Impl::RpcKind::none:
        return {daily::Status::running, {}, s.request.mode == RouteRequest::Mode::queue ? 16u : 25u,
                s.uiStatus_.c_str()};

    case Impl::RpcKind::capture: {
        FrameBuffer fb;
        if (captureToBuffer(frame, fb)) {
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                s.rpcFrame = std::move(fb);
            }
            s.resolveRpc(true);
        } else {
            s.resolveRpc(false);
        }
        return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
    }

    case Impl::RpcKind::isMapHud: {
        const bool onMain = daily::Navigation::visible(frame, daily::Page::main);
        s.resolveRpc(onMain);
        return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
    }

    case Impl::RpcKind::ocr: {
        try {
            const auto hits = frame.ocrExact(ocrRect);
            std::vector<std::wstring> lines;
            lines.reserve(hits.size());
            for (const auto& h : hits)
                lines.push_back(h.text);
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                s.rpcOcrLines = std::move(lines);
            }
            s.resolveRpc(true);
            return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
        } catch (const daily::OcrPending&) {
            return {daily::Status::running, {}, 25, s.uiStatus_.c_str()};
        } catch (const daily::OcrUnavailable&) {
            s.resolveRpc(false, RouteOutcome::navigationError, L"无法加载文字识别资源");
            return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
        }
    }

    case Impl::RpcKind::setHeldKeys:
        syncHeldKeys(keys, s.appliedHeldMask_, targetKeyMask);
        s.resolveRpc(true);
        return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};

    case Impl::RpcKind::sendKey:
        syncHeldKeys(keys, s.appliedHeldMask_, kKeyNone);
        if (!keys.setTaskKey(static_cast<WORD>(vk), true)) {
            s.resolveRpc(false);
            return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
        }
        s.heldTransientVk_ = vk;
        s.actionReleaseAt_ = nowMs + std::max(downMs, 10u);
        s.actionTailUntil_ = s.actionReleaseAt_ + afterMs;
        return {daily::Status::running, {}, std::min(downMs, 50u), s.uiStatus_.c_str()};

    case Impl::RpcKind::middleClick:
        syncHeldKeys(keys, s.appliedHeldMask_, kKeyNone);
        if (!screen.stillCurrent() || !sendMiddleMouse(true)) {
            s.resolveRpc(false);
            return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
        }
        s.waitingMiddleRelease_ = true;
        s.actionReleaseAt_ = nowMs + std::max(downMs, 10u);
        s.actionTailUntil_ = s.actionReleaseAt_ + afterMs;
        return {daily::Status::running, {}, std::min(downMs, 50u), s.uiStatus_.c_str()};

    case Impl::RpcKind::teleport:
    case Impl::RpcKind::playerPos: {
        syncHeldKeys(keys, s.appliedHeldMask_, kKeyNone);
        if (!s.activeTeleport_)
            s.activeTeleport_ = std::make_unique<map::Teleport>();
        const daily::Tick tick = (kind == Impl::RpcKind::teleport)
                                     ? s.activeTeleport_->travelTo(frame, areaId, std::to_wstring(wpId), activeMs)
                                     : s.activeTeleport_->measurePosition(frame, activeMs);
        if (tick.status == daily::Status::done) {
            if (kind == Impl::RpcKind::playerPos) {
                const auto pos = s.activeTeleport_->playerPosition();
                s.activeTeleport_.reset();
                if (pos) {
                    {
                        std::lock_guard<std::mutex> lock(s.mutex);
                        s.rpcPos = *pos;
                    }
                    s.resolveRpc(true);
                } else {
                    s.resolveRpc(false, RouteOutcome::navigationError, L"无法获取当前地图位置");
                }
            } else {
                s.activeTeleport_.reset();
                s.resolveRpc(true);
            }
            return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
        }
        if (tick.status == daily::Status::failed) {
            const auto failure = s.activeTeleport_->lastFailure();
            const std::wstring err = tick.detail ? tick.detail : L"地图操作失败";
            s.activeTeleport_.reset();
            RouteOutcome outcome = RouteOutcome::navigationError;
            if (failure == map::Teleport::Failure::lockedMap)
                outcome = RouteOutcome::mapLocked;
            else if (failure == map::Teleport::Failure::lockedPoint)
                outcome = RouteOutcome::waypointLocked;
            s.resolveRpc(false, outcome, err);
            return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
        }
        if (tick.action.kind != daily::Action::Kind::none)
            s.teleportAckPending_ = true;
        return {daily::Status::running, tick.action, std::clamp(tick.nextMs, 16u, 150u), s.uiStatus_.c_str()};
    }

    case Impl::RpcKind::returnHud: {
        syncHeldKeys(keys, s.appliedHeldMask_, kKeyNone);
        if (!s.returnNavReset_) {
            nav.reset();
            s.returnNavReset_ = true;
        }
        const daily::Tick tick = nav.go(frame, daily::Page::main, activeMs);
        if (tick.status == daily::Status::done) {
            s.returnNavReset_ = false;
            s.resolveRpc(true);
            return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
        }
        if (tick.status == daily::Status::failed) {
            s.returnNavReset_ = false;
            s.resolveRpc(false, RouteOutcome::navigationError, tick.detail ? tick.detail : L"无法返回主界面");
            return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
        }
        return {daily::Status::running, tick.action, std::clamp(tick.nextMs, 16u, 150u), s.uiStatus_.c_str()};
    }

    case Impl::RpcKind::combatStep: {
        syncHeldKeys(keys, s.appliedHeldMask_, kKeyNone);
        TaskSwitches combatOnly{};
        combatOnly.combat = true;
        const GameplayStep gstep = gameplay.step(owner, screen, keys, combatOnly, options, &library, nowMs, false,
                                                 extraCombat);
        FrameBuffer fb;
        captureToBuffer(frame, fb);
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            s.rpcCombatActive = gameplay.active();
            s.rpcCombatError = gstep.error ? gstep.error : L"";
            s.rpcFrame = std::move(fb);
        }
        s.resolveRpc(true);
        return {daily::Status::running, {}, std::clamp(gstep.nextMs, 16u, 120u), s.uiStatus_.c_str()};
    }

    case Impl::RpcKind::endCombat:
        gameplay.reset(keys);
        keys.setExclusive(true);
        s.resolveRpc(true);
        return {daily::Status::running, {}, 16, s.uiStatus_.c_str()};
    }

    return {daily::Status::running, {}, 25, s.uiStatus_.c_str()};
}

void RouteRunner::acknowledge(bool sent) {
    if (!impl_)
        return;
    if (impl_->teleportAckPending_ && impl_->activeTeleport_) {
        impl_->teleportAckPending_ = false;
        impl_->activeTeleport_->acknowledge(sent);
    }
}

void RouteRunner::suspend(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay) {
    if (!impl_)
        return;
    impl_->paused.store(true);
    impl_->gameHwnd.store(nullptr);
    impl_->resetTransientUi(keys, screen, gameplay);
}

void RouteRunner::cancel(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay) {
    if (!impl_)
        return;
    impl_->resetTransientUi(keys, screen, gameplay);
    impl_->joinWorker();
}

} // namespace lite::route
