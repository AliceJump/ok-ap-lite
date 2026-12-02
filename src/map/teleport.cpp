#include "teleport.h"
#include "../daily/navigation.h"
#include "../i18n/text.h"
#include "../text_button.h"
#include "../unit_interval.h"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <new>

namespace lite::map {
namespace {
using daily::Action;
using daily::Frame;
using daily::Status;
using daily::TextHit;
using daily::Tick;
using Moment = std::uint64_t;
constexpr int W = 1920, H = 1080;
constexpr double pi = 3.14159265358979323846;
const Rect title = daily::relative(.015, .009, .24, .079), worldButton = daily::relative(.86, .915, .995, .985);
const Rect panelTitle = daily::relative(.782, .028, .992, .097),
           panelActions = daily::relative(.754, .835, .991, .976);
const Rect markerList = daily::relative(.595, .475, .805, .765), notices = daily::relative(.16, .18, .84, .82);
const Rect homePrompt = daily::relative(.31, .44, .69, .55);
const TextButtonStyle travelStyle{{0, 0, 170, 180, 100, 255}, {0, 0, 24, 180, 100, 110}, .12, .88, .65, 1.2};
enum class Mode { travel, position, region };
enum class Stage {
    begin,
    clearHud,
    openMap,
    firstView,
    worldButton,
    worldPick,
    awaitView,
    homeKey,
    homeDialog,
    homeMap,
    arriving,
    regionReady,
    reveal,
    details,
    retryZoom,
    readPose,
    startRoad,
    roadMove,
    roadMeasured,
    inspectArrival,
    finishPose,
    reconcile,
    success,
    failure
};
enum class Failure { unavailable, lockedMap, lockedPoint, localization };
Point point(double x, double y) {
    return {static_cast<int>(std::nearbyint(x)), static_cast<int>(std::nearbyint(y))};
}
Point relativePoint(double x, double y) {
    return point(x * W, y * H);
}
bool hud(Frame& f) {
    return daily::Navigation::visible(f, daily::Page::main);
}
std::wstring decimal(double value, int digits) {
    wchar_t text[64]{};
    const auto locale = unit_interval::numericLocale();
    if (locale)
        _swprintf_s_l(text, std::size(text), L"%.*f", locale, digits, value);
    return text;
}
std::optional<Point> badge(int area) {
    if (area == 100000)
        return relativePoint(.47, .47);
    if (area == 101000)
        return relativePoint(.585, .67);
    if (area == 200000)
        return relativePoint(.418, .70);
    return {};
}
std::optional<Label> roadLabel(int id) {
    switch (id) {
    case 70103:
        return Label::ranch;
    case 70104:
        return Label::house;
    case 70105:
        return Label::garden;
    case 70106:
        return Label::square;
    default:
        return {};
    }
}
} // namespace

struct Teleport::State {
    explicit State(std::unique_ptr<Observation> backend) : source(std::move(backend)) {}
    std::unique_ptr<Observation> source;
    Mode mode = Mode::travel;
    Stage stage = Stage::begin, afterHud{}, afterOpen{}, afterArrival{}, afterRegion{}, afterRead{}, onSent{};
    Moment now{}, since{}, mPress{}, roadStart{}, coldTime{}, coldStreak{}, previousInputClock{};
    bool cold{}, pending{}, cleaning{}, switching{}, trackOnly{}, reoffered{};
    Stage interrupted{}, intended{};
    int requestedArea{}, poseArea{}, adjustments{}, attempts{}, stalls{};
    const Area* area{};
    const Waypoint* target{};
    std::optional<Moment> hudSince;
    std::optional<View> view;
    std::optional<Position> pose, previousPose, from;
    std::optional<XY> lastReveal;
    std::optional<double> camera;
    double speed = 4., walkSeconds{};
    int direction{};
    std::vector<TextHit> priorLocks;
    std::vector<std::wstring> otherNames;
    struct Readback {
        Rect area;
        std::uint64_t imageHash;
        std::vector<TextHit> hits;
    };
    std::vector<Readback> readbacks;
    std::wstring detail, error;
    bool expired(Moment budget) const {
        return now >= since && now - since >= budget;
    }
    void enter(Stage next) {
        stage = next;
        since = now;
    }
    Tick wait(unsigned ms = 120, const wchar_t* label = L"正在核对地图画面") {
        readbacks.clear();
        return {Status::running, {}, ms, i18n::tr(label)};
    }
    Tick move(Stage next) {
        enter(next);
        return wait(1);
    }
    Tick offer(Action a, Stage next, unsigned delay) {
        readbacks.clear();
        pending = true;
        onSent = next;
        return {Status::running, a, delay, i18n::tr(L"正在操作地图")};
    }
    Tick clearTo(Stage next) {
        afterHud = next;
        return move(Stage::clearHud);
    }
    Tick openTo(Stage next) {
        afterOpen = next;
        mPress = 0;
        return clearTo(Stage::openMap);
    }
    Tick startRegion(Stage next) {
        afterRegion = next;
        return openTo(Stage::firstView);
    }
    Tick readTo(int id, Stage next) {
        poseArea = id;
        afterRead = next;
        adjustments = 0;
        previousPose.reset();
        return move(Stage::readPose);
    }
    std::vector<TextHit> text(Frame& f, Rect r) {
        // Some decisions need several OCR crops. If the engine suspends half way
        // through the decision, reuse its earlier lines only on identical live pixels.
        const Image image = f.pixels().read(r);
        if (!image || image.rect.x != r.x || image.rect.y != r.y || image.rect.w != r.w || image.rect.h != r.h)
            return f.ocrExact(r);
        std::uint64_t hash = 14695981039346656037ULL;
        for (int y = 0; y < r.h; ++y)
            for (int x = 0; x < r.w; ++x) {
                hash ^= image.pixels[std::size_t(y) * image.stride + x] & 0xffffff;
                hash *= 1099511628211ULL;
            }
        auto i = std::find_if(readbacks.begin(), readbacks.end(), [&](const Readback& old) {
            return old.area.x == r.x && old.area.y == r.y && old.area.w == r.w && old.area.h == r.h;
        });
        if (i != readbacks.end() && i->imageHash == hash)
            return i->hits;
        auto hits = f.ocrExact(r);
        if (i != readbacks.end())
            *i = {r, hash, hits};
        else
            readbacks.push_back({r, hash, hits});
        return hits;
    }
    std::vector<TextHit> matches(Frame& f, Label label, Rect r) {
        auto hits = text(f, r);
        const auto& cat = source->catalog();
        hits.erase(
            std::remove_if(hits.begin(), hits.end(), [&](const auto& h) { return !cat.matches(label, h.text); }),
            hits.end());
        return hits;
    }
    bool seen(Frame& f, Label label, Rect r) {
        return !matches(f, label, r).empty();
    }
    Tick terminal(bool ok) {
        readbacks.clear();
        enter(ok ? Stage::success : Stage::failure);
        return {ok ? Status::done : Status::failed, {}, 0, i18n::tr(ok ? detail.c_str() : error.c_str())};
    }
    Tick fail(Failure why) {
        if (cleaning)
            return terminal(false);
        if (why == Failure::lockedMap && area)
            error = i18n::format(L"地图「{0}」尚未解锁。", {i18n::tr(area->name.c_str())});
        else if (why == Failure::lockedPoint && target)
            error = i18n::format(L"传送点「{0}」未解锁或仅支持追踪。", {i18n::tr(target->name.c_str())});
        else if (why == Failure::localization)
            error = i18n::tr(L"无法确认地图或玩家位置。");
        else if (target)
            error = i18n::format(L"未能确认传送到「{0}」。", {i18n::tr(target->name.c_str())});
        else
            error = i18n::tr(L"未能确认地图操作。");
        cleaning = true;
        return clearTo(Stage::failure);
    }
    Tick completePose() {
        if (!pose)
            return fail(Failure::localization);
        const auto* arrived = source->catalog().area(pose->area);
        if (!arrived)
            return fail(Failure::localization);
        if (mode == Mode::travel) {
            if (arrived->scene != target->targetScene || distance(pose->world, *target->spawn) > 3)
                return fail(Failure::unavailable);
            detail =
                i18n::format(L"已传送至「{0}」。当前地图为{1}，X={2}，Z={3}，朝向{4}°。",
                             {i18n::tr(target->name.c_str()), i18n::tr(arrived->name.c_str()),
                              decimal(pose->world.x, 2), decimal(pose->world.y, 2), decimal(pose->heading, 0)});
        } else
            detail = i18n::format(L"当前地图为{0}，X={1}，Z={2}，朝向{3}°。",
                                  {i18n::tr(arrived->name.c_str()), decimal(pose->world.x, 2),
                                   decimal(pose->world.y, 2), decimal(pose->heading, 0)});
        return terminal(true);
    }
    Tick initialize(Mode m, std::wstring_view key, int id) {
        mode = m;
        if (!source || !source->open()) {
            error = L"地图定位组件或区域数据不可用，请在功能组件中修复。";
            return terminal(false);
        }
        const auto& catalog = source->catalog();
        if (mode == Mode::position) {
            poseArea = 0;
            afterRead = Stage::finishPose;
            return openTo(Stage::inspectArrival);
        }
        if (mode == Mode::region) {
            requestedArea = id;
            area = catalog.area(id);
            if (id && !area) {
                error = L"地图不在目录中。";
                return terminal(false);
            }
        } else {
            if (id) {
                area = catalog.area(id);
                target = area ? area->waypoint(key) : nullptr;
            } else
                target = catalog.destination(key, area);
            if (!target || !target->spawn) {
                error = i18n::tr(L"请重新选择有效的目标传送点。");
                return terminal(false);
            }
            requestedArea = area->id;
            for (const auto& p : area->points)
                if (p.id != target->id)
                    otherNames.insert(otherNames.end(), p.names.begin(), p.names.end());
        }
        return startRegion(Stage::regionReady);
    }
    Tick region(Frame& f) {
        if (stage == Stage::firstView) {
            if (!expired(3000)) {
                auto v = source->read(f, 0, false, false).view;
                if (v && (!requestedArea || v->area == requestedArea)) {
                    view = v;
                    return move(afterRegion);
                }
                if (!v)
                    return wait();
            }
            if (!area)
                return fail(Failure::localization);
            if (area->home)
                return clearTo(Stage::homeKey);
            return move(Stage::worldButton);
        }
        if (stage == Stage::worldButton) {
            if (expired(4000))
                return fail(Failure::unavailable);
            const auto found = matches(f, Label::world, worldButton);
            return found.empty() ? wait()
                                 : offer(Action::click(daily::center(found.front().box)), Stage::worldPick, 350);
        }
        if (stage == Stage::worldPick) {
            if (expired(5000))
                return fail(Failure::unavailable);
            if (!seen(f, Label::world, title))
                return wait();
            auto selected = named(text(f, daily::relative(.10, .16, .90, .84)), area->names);
            auto pos = selected ? std::optional<Point>{daily::center(selected->box)} : badge(area->id);
            if (!pos)
                return fail(Failure::unavailable);
            auto locks = matches(f, Label::locked, notices);
            for (const auto& lock : locks) {
                auto c = daily::center(lock.box);
                const int dy = c.y - pos->y;
                if (std::abs(c.x - pos->x) < .065 * W && dy > -.09 * H && dy < .055 * H)
                    return fail(Failure::lockedMap);
            }
            priorLocks = std::move(locks);
            switching = true;
            return offer(Action::click(*pos), Stage::awaitView, 120);
        }
        if (expired(7000))
            return fail(Failure::localization);
        auto scan = source->read(f, area->id, false, false);
        if (scan.view) {
            view = scan.view;
            switching = false;
            return move(afterRegion);
        }
        if (switching)
            for (const auto& lock : matches(f, Label::locked, notices)) {
                const Point a = daily::center(lock.box);
                bool old = std::any_of(priorLocks.begin(), priorLocks.end(), [&](const auto& previous) {
                    Point b = daily::center(previous.box);
                    return previous.text == lock.text && std::hypot(a.x - b.x, a.y - b.y) < lock.box.h;
                });
                if (!old)
                    return fail(Failure::lockedMap);
            }
        return wait();
    }
    Tick buttonOrList(Frame& f) {
        if (expired(4000)) {
            if (++attempts >= 2)
                return fail(Failure::unavailable);
            return startRegion(Stage::retryZoom);
        }
        if (named(text(f, panelTitle), target->names, otherNames)) {
            if (seen(f, Label::locked, panelActions))
                return fail(Failure::lockedPoint);
            const auto travel = matches(f, Label::travel, panelActions);
            if (!travel.empty()) {
                const auto box = travel.front().box;
                const Point c = daily::center(box);
                const int bw = std::max(int(std::nearbyint(.09 * W)), int(std::nearbyint(1.6 * box.w))),
                          bh = int(std::nearbyint(.043 * H));
                if (findTextButton(f.pixels(), {c.x - bw / 2, c.y - bh / 2, bw, bh}, travelStyle)) {
                    afterArrival = Stage::inspectArrival;
                    hudSince.reset();
                    return offer(Action::click(c), Stage::arriving, 600);
                }
                trackOnly = false;
            } else {
                const bool tracking = seen(f, Label::track, panelActions);
                if (tracking && trackOnly)
                    return fail(Failure::lockedPoint);
                trackOnly = tracking;
            }
        } else {
            trackOnly = false;
            if (auto item = named(text(f, markerList), target->names, otherNames))
                return offer(Action::click(daily::center(item->box)), Stage::details, 400);
        }
        return wait(100);
    }
    Tick pan(double dx, double dy, Stage next) {
        const auto start = relativePoint(.405, .42);
        auto d = point(dx, dy);
        return offer(Action::drag(start, {start.x + d.x, start.y + d.y}, 450), next, 1400);
    }
    Tick reveal(Frame& f) {
        if (expired(18000))
            return fail(Failure::unavailable);
        auto scan = source->read(f, area->id, false, false);
        if (!scan.view)
            return wait();
        view = scan.view;
        const double sx = view->screenWidth ? double(W) / view->screenWidth : 1.;
        const double sy = view->screenHeight ? double(H) / view->screenHeight : 1.;
        XY dest{(target->pixel.x - view->left) / view->scale * sx,
                (target->pixel.y - view->top) / view->scale * sy};
        if (dest.x > .12 * W && dest.x < .84 * W && dest.y > .14 * H && dest.y < .85 * H) {
            trackOnly = false;
            return offer(Action::click(point(dest.x, dest.y)), Stage::details, 400);
        }
        const bool clamped = lastReveal && distance(*lastReveal, dest) < 8;
        lastReveal = dest;
        if (clamped)
            return offer(Action::click(relativePoint(.393, .933)), Stage::reveal, 450);
        return pan(std::clamp(W / 2. - dest.x, -.33 * W, .33 * W), std::clamp(H / 2. - dest.y, -.30 * H, .30 * H),
                   Stage::reveal);
    }
    Tick read(Frame& f) {
        if (expired(12000))
            return fail(Failure::localization);
        auto scan = source->read(f, poseArea, true, adjustments == 0);
        if (scan.view)
            view = scan.view;
        if (scan.player && previousPose && previousPose->area == scan.player->area &&
            distance(previousPose->world, scan.player->world) < .60 &&
            std::abs(std::remainder(previousPose->heading - scan.player->heading, 360.)) < 8) {
            pose = scan.player;
            return clearTo(afterRead);
        }
        previousPose = scan.player;
        if (!scan.player && adjustments < 2 && expired(3500 * (adjustments + 1)) &&
            seen(f, Label::region, title)) {
            if (++adjustments == 1)
                return pan(.16 * W, -.12 * H, Stage::readPose);
            return offer(Action::click(relativePoint(.607, .933)), Stage::readPose, 450);
        }
        return wait();
    }
    Tick road(Frame& f) {
        if (!pose || !area || !target || !target->spawn)
            return fail(Failure::localization);
        if (stage == Stage::startRoad) {
            roadStart = now;
            return move(Stage::roadMove);
        }
        if (stage == Stage::roadMeasured) {
            if (!from || pose->area != area->id)
                return fail(Failure::localization);
            const double dx = pose->world.x - from->world.x, dz = pose->world.y - from->world.y,
                         d = std::hypot(dx, dz);
            if (d > .45) {
                const int offset = direction == 'D' ? 90 : direction == 'S' ? 180 : direction == 'A' ? -90 : 0;
                camera = std::atan2(dx, dz) - offset * pi / 180;
                speed = std::clamp(d / walkSeconds, 2., 8.);
                stalls = 0;
            } else if (++stalls >= 3)
                return fail(Failure::unavailable);
            return move(Stage::roadMove);
        }
        if (distance(pose->world, *target->spawn) < 1)
            return completePose();
        if (now - roadStart >= 90000 || !hud(f))
            return fail(Failure::unavailable);
        const auto key = roadLabel(target->id);
        if (!key)
            return fail(Failure::unavailable);
        auto choices = matches(f, *key, markerList);
        if (!choices.empty()) {
            afterArrival = Stage::inspectArrival;
            hudSince.reset();
            return offer(Action::altClick(daily::center(choices.front().box)), Stage::arriving, 550);
        }
        const Waypoint* nearest = nullptr;
        for (const auto& p : area->points)
            if (p.sign && (!nearest || distance(p.pixel, pose->pixel) < distance(nearest->pixel, pose->pixel)))
                nearest = &p;
        if (!nearest)
            return fail(Failure::unavailable);
        const auto goal = nearest->id == target->id ? *target->spawn : area->world(nearest->pixel);
        direction = 'W';
        walkSeconds = .55;
        if (camera) {
            const double dx = goal.x - pose->world.x, dz = goal.y - pose->world.y;
            const double s = std::sin(*camera), c = std::cos(*camera), forward = dx * s + dz * c,
                         right = dx * c - dz * s;
            const bool vertical = std::abs(forward) > std::abs(right);
            const double delta = vertical ? forward : right;
            direction = vertical ? (delta > 0 ? 'W' : 'S') : (delta > 0 ? 'D' : 'A');
            walkSeconds = std::clamp(std::abs(delta) / speed, .12, 2.8);
        }
        from = pose;
        afterOpen = Stage::readPose;
        poseArea = area->id;
        afterRead = Stage::roadMeasured;
        adjustments = 0;
        previousPose.reset();
        afterHud = Stage::openMap;
        mPress = 0;
        const auto hold = static_cast<unsigned>(std::nearbyint(walkSeconds * 1000));
        return offer(Action::key(direction, hold), Stage::clearHud, hold + 250);
    }
    Tick advance(Frame& f, Mode m, std::wstring_view key, int id, Moment active) {
        if (cold && previousInputClock <= active) {
            coldTime += active - previousInputClock;
            coldStreak += active - previousInputClock;
        } else
            coldStreak = 0;
        previousInputClock = active;
        now = active >= coldTime ? active - coldTime : 0;
        cold = false;
        if (pending)
            return wait(20);
        try {
            switch (stage) {
            case Stage::begin:
                return initialize(m, key, id);
            case Stage::clearHud:
                if (hud(f))
                    return move(afterHud);
                if (expired(9000))
                    return fail(Failure::unavailable);
                if (seen(f, Label::region, title) || seen(f, Label::world, title) ||
                    seen(f, Label::leaveHome, homePrompt) || seen(f, Label::enterHome, homePrompt) ||
                    source->read(f, 0, false, false).view)
                    return offer(Action::key(0x1b, 80), Stage::clearHud, 530);
                return wait();
            case Stage::openMap:
                if (expired(9000))
                    return fail(Failure::unavailable);
                if (seen(f, Label::region, title) || seen(f, Label::world, worldButton))
                    return move(afterOpen);
                if (hud(f) && (!mPress || now >= mPress)) {
                    mPress = now + 1700;
                    return offer(Action::key('M', 90), Stage::openMap, 120);
                }
                return wait();
            case Stage::firstView:
            case Stage::worldButton:
            case Stage::worldPick:
            case Stage::awaitView:
                return region(f);
            case Stage::homeKey:
                return offer(Action::key('H', 90), Stage::homeDialog, 120);
            case Stage::homeDialog:
                if (expired(6000))
                    return fail(Failure::unavailable);
                if (seen(f, Label::leaveHome, homePrompt)) {
                    switching = false;
                    return openTo(Stage::awaitView);
                }
                if (seen(f, Label::locked, daily::relative(.20, .20, .80, .66)))
                    return fail(Failure::lockedMap);
                if (seen(f, Label::enterHome, homePrompt)) {
                    const auto boxes = text(f, daily::relative(.56, .58, .73, .65));
                    if (auto button = named(boxes, {L"确认", L"確認", L"Confirm", L"확인", L"Confirmar"})) {
                        afterArrival = Stage::homeMap;
                        hudSince.reset();
                        return offer(Action::click(daily::center(button->box)), Stage::arriving, 500);
                    }
                }
                return wait();
            case Stage::homeMap:
                switching = false;
                return openTo(Stage::awaitView);
            case Stage::arriving:
                if (expired(65000))
                    return fail(Failure::unavailable);
                if (hud(f) && !f.loading()) {
                    if (!hudSince)
                        hudSince = now;
                    if (now - *hudSince >= 1000) {
                        if (afterArrival == Stage::inspectArrival)
                            return openTo(Stage::inspectArrival);
                        return move(afterArrival);
                    }
                } else
                    hudSince.reset();
                return wait();
            case Stage::regionReady:
                if (mode == Mode::region) {
                    detail = L"已确认区域地图";
                    return terminal(true);
                }
                if (target->sign)
                    return readTo(area->id, Stage::startRoad);
                lastReveal.reset();
                return move(Stage::reveal);
            case Stage::retryZoom:
                lastReveal.reset();
                return offer(Action::click(relativePoint(.607, .933)), Stage::reveal, 450);
            case Stage::reveal:
                return reveal(f);
            case Stage::details:
                return buttonOrList(f);
            case Stage::inspectArrival:
                return readTo(0, Stage::finishPose);
            case Stage::readPose:
                return read(f);
            case Stage::startRoad:
            case Stage::roadMove:
            case Stage::roadMeasured:
                return road(f);
            case Stage::finishPose:
                return completePose();
            case Stage::reconcile:
                return reconcile(f);
            case Stage::success:
                return terminal(true);
            case Stage::failure:
                return terminal(false);
            }
        } catch (const Pending& p) {
            cold = p.cold;
            if (coldStreak > 45000 && cold) {
                if (!cleaning)
                    error = L"地图定位组件初始化超时";
                return terminal(false);
            }
            return {Status::running, {}, 50, i18n::tr(L"正在比对地图地形")};
        } catch (const RecognitionFailed&) {
            if (!cleaning)
                error = L"地图定位组件无法读取底图或处理画面，请在功能组件中修复。";
            return terminal(false);
        } catch (const std::bad_alloc&) {
            enter(Stage::failure);
            return {Status::failed, {}, 0, i18n::tr(L"地图定位内存不足。")};
        }
        return fail(Failure::unavailable);
    }
    void ack(bool sent) {
        if (!pending)
            return;
        pending = false;
        if (!sent) {
            fail(Failure::unavailable);
            return;
        }
        if (onSent != stage)
            enter(onSent);
    }
    void suspend() {
        if (source)
            source->suspend();
        readbacks.clear();
        previousPose.reset();
        hudSince.reset();
        trackOnly = false;
        lastReveal.reset();
        cold = false;
        if (pending && onSent == Stage::arriving) {
            pending = false;
            interrupted = stage;
            intended = onSent;
            enter(Stage::reconcile);
            return;
        }
        const bool finishing =
            stage == Stage::finishPose || (stage == Stage::clearHud && afterHud == Stage::finishPose);
        const bool onRoad =
            stage == Stage::startRoad || stage == Stage::roadMove || stage == Stage::roadMeasured ||
            (stage == Stage::clearHud && (afterHud == Stage::startRoad || afterHud == Stage::roadMeasured));
        if (finishing || onRoad) {
            // The user may have moved or switched scenes while paused, even if we had
            // two agreeing observations before losing focus. Never confirm a cached pose.
            const bool beginRoad =
                stage == Stage::startRoad || (stage == Stage::clearHud && afterHud == Stage::startRoad);
            pending = false;
            pose.reset();
            from.reset();
            camera.reset();
            stalls = 0;
            speed = 4.;
            poseArea = finishing ? 0 : area->id;
            afterRead = finishing ? Stage::finishPose : (beginRoad ? Stage::startRoad : Stage::roadMove);
            adjustments = 0;
            openTo(Stage::readPose);
            return;
        }
        if (stage == Stage::regionReady && mode == Mode::region) {
            view.reset();
            startRegion(Stage::regionReady);
            return;
        }
        if (!pending)
            return;
        pending = false;
        interrupted = stage;
        intended = onSent;
        enter(Stage::reconcile);
    }
    Tick reconcile(Frame& f) {
        if (intended == Stage::arriving) {
            // A mouse-up or Alt release may have reached the game before focus was
            // lost. Never replay it from the recorded position.
            if (hud(f) || f.loading())
                return move(Stage::arriving);
            if (!expired(1200))
                return wait();
            if (!reoffered && interrupted == Stage::details &&
                named(text(f, panelTitle), target->names, otherNames)) {
                reoffered = true;
                return move(Stage::details);
            }
            if (!reoffered && interrupted == Stage::homeDialog && seen(f, Label::enterHome, homePrompt)) {
                reoffered = true;
                return move(Stage::homeDialog);
            }
            return fail(Failure::unavailable);
        }
        if (intended == Stage::details) {
            if (named(text(f, panelTitle), target->names, otherNames) ||
                named(text(f, markerList), target->names, otherNames))
                return move(Stage::details);
            if (hud(f))
                return startRegion(Stage::regionReady);
            return move(Stage::reveal);
        }
        if (interrupted == Stage::worldButton || interrupted == Stage::worldPick) {
            if (seen(f, Label::world, title))
                return move(Stage::worldPick);
            if (intended == Stage::awaitView)
                return move(Stage::awaitView);
            return move(Stage::worldButton);
        }
        // Key transitions and pans already re-observe the map/HUD before offering
        // another action. A potentially partial walk is measured before continuing.
        return move(intended);
    }
};

Teleport::Teleport() : Teleport(observeMaps()) {}
Teleport::Teleport(std::unique_ptr<Observation> source) : state_(std::make_unique<State>(std::move(source))) {}
Teleport::~Teleport() = default;
daily::Tick Teleport::step(Frame& f, std::wstring_view dest, Moment active) {
    return state_->advance(f, Mode::travel, dest, 0, active);
}
daily::Tick Teleport::travelTo(Frame& f, int areaId, std::wstring_view pointNameOrId, Moment active) {
    return state_->advance(f, Mode::travel, pointNameOrId, areaId, active);
}
daily::Tick Teleport::measurePosition(Frame& f, Moment active) {
    return state_->advance(f, Mode::position, {}, 0, active);
}
daily::Tick Teleport::openRegion(Frame& f, int area, Moment active) {
    return state_->advance(f, Mode::region, {}, area, active);
}
std::optional<Position> Teleport::playerPosition() const {
    return state_->pose;
}
std::optional<View> Teleport::regionView() const {
    return state_->view;
}
void Teleport::acknowledge(bool sent) {
    state_->ack(sent);
}
void Teleport::suspend() {
    state_->suspend();
}
void Teleport::cancel() {
    state_->pending = false;
    state_->error = L"任务已停止";
    state_->terminal(false);
    state_->source.reset();
}
} // namespace lite::map
