#include "progress.h"
#include "../local_files.h"
#include "../native_png.h"
#include "../unit_interval.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace lite::patrol {
namespace {
namespace fs = std::filesystem;
using daily::json::Value;

constexpr std::uint32_t kInk = 0xff112234u;
constexpr std::uint32_t kGrid = 0xff1d3850u;
constexpr std::uint32_t kDone = 0xff40e39cu;
constexpr std::uint32_t kCurrent = 0xffffad39u;
constexpr std::uint32_t kPending = 0xffc9e2ffu;
constexpr std::uint32_t kPlayer = 0xff12dfffu;
constexpr std::uint32_t kShiny = 0xffffe04du;
constexpr std::uint32_t kSighting = 0xffff94dau;
constexpr std::uint32_t kWhite = 0xffffffffu;

std::wstring fmtNum(double value) {
    if (!std::isfinite(value))
        return L"0";
    if (value == 0.0)
        value = 0.0;
    const auto loc = unit_interval::numericLocale();
    if (!loc)
        return L"0";
    wchar_t buf[64]{};
    _swprintf_s_l(buf, std::size(buf), L"%.2f", loc, value);
    return buf;
}

std::wstring isoTimestampNow() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[64]{};
    std::swprintf(buf, std::size(buf), L"%04u-%02u-%02uT%02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute, st.wSecond);
    return buf;
}

std::wstring folderTimestampNow() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[32]{};
    std::swprintf(buf, std::size(buf), L"%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute, st.wSecond);
    return buf;
}

void drawDisc(std::vector<std::uint32_t>& buf, int w, int h, int cx, int cy, int r, std::uint32_t fill,
              std::uint32_t outline) {
    const int r2 = r * r;
    const int o2 = (r + 2) * (r + 2);
    for (int y = std::max(0, cy - r - 2); y <= std::min(h - 1, cy + r + 2); ++y) {
        for (int x = std::max(0, cx - r - 2); x <= std::min(w - 1, cx + r + 2); ++x) {
            const int d2 = (x - cx) * (x - cx) + (y - cy) * (y - cy);
            if (d2 <= r2)
                buf[static_cast<std::size_t>(y) * w + x] = fill;
            else if (d2 <= o2)
                buf[static_cast<std::size_t>(y) * w + x] = outline;
        }
    }
}

void drawSegment(std::vector<std::uint32_t>& buf, int w, int h, int x0, int y0, int x1, int y1, int radius,
                 std::uint32_t color) {
    const int steps = std::max(1, std::max(std::abs(x1 - x0), std::abs(y1 - y0)));
    for (int i = 0; i <= steps; ++i) {
        const int x = x0 + (x1 - x0) * i / steps;
        const int y = y0 + (y1 - y0) * i / steps;
        for (int dy = -radius; dy <= radius; ++dy) {
            const int yy = y + dy;
            if (yy < 0 || yy >= h)
                continue;
            for (int dx = -radius; dx <= radius; ++dx) {
                const int xx = x + dx;
                if (xx >= 0 && xx < w && dx * dx + dy * dy <= radius * radius)
                    buf[static_cast<std::size_t>(yy) * w + xx] = color;
            }
        }
    }
}

void renderReportMap(const Patrol& plan, const PatrolProgress& progress, const std::vector<AreaTrack>& tracks,
                     const map::Catalog& catalog, const fs::path& outputPng) {
    constexpr int W = 960, H = 540;
    std::vector<std::uint32_t> img(static_cast<std::size_t>(W) * H, kInk);
    for (int y = 0; y < H; y += 36)
        for (int x = 0; x < W; ++x)
            img[static_cast<std::size_t>(y) * W + x] = kGrid;
    for (int x = 0; x < W; x += 36)
        for (int y = 0; y < H; ++y)
            img[static_cast<std::size_t>(y) * W + x] = kGrid;

    const int areaId = plan.areaId;
    const auto* area = catalog.area(areaId);
    if (!area)
        return;

    std::vector<map::XY> extent;
    for (const auto& sub : plan.subroutes) {
        if (sub.areaId != areaId)
            continue;
        if (const auto* wp = area->waypoint(sub.waypointId); wp && wp->spawn)
            extent.push_back(*wp->spawn);
        for (const auto& pt : sub.points)
            extent.push_back(pt.xz());
    }
    for (const auto& tr : tracks)
        if (tr.areaId == areaId)
            extent.insert(extent.end(), tr.points.begin(), tr.points.end());
    for (const auto& d : progress.discoveries)
        if (d.areaId == areaId)
            extent.push_back(d.xz);
    if (extent.empty())
        return;

    double minX = 1e18, maxX = -1e18, minY = 1e18, maxY = -1e18;
    for (const auto& wpt : extent) {
        const auto p = area->pixel(wpt);
        minX = std::min(minX, p.x);
        maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
    }
    const double scale = std::max({(maxX - minX) / std::max(1, W - 120), (maxY - minY) / std::max(1, H - 100), 0.1});
    const double left = (minX + maxX - W * scale) * 0.5;
    const double top = (minY + maxY - H * scale) * 0.5;
    auto toScreen = [&](map::XY world) -> std::pair<int, int> {
        const auto p = area->pixel(world);
        return {static_cast<int>(std::lround((p.x - left) / scale)),
                static_cast<int>(std::lround((p.y - top) / scale))};
    };

    auto isDone = [&](int idx) {
        return std::find(progress.completed.begin(), progress.completed.end(), idx) != progress.completed.end();
    };

    int globalOffset = 0;
    for (const auto& sub : plan.subroutes) {
        if (sub.areaId == areaId) {
            const auto* wp = area->waypoint(sub.waypointId);
            if (wp && wp->spawn) {
                auto prev = toScreen(*wp->spawn);
                for (std::size_t li = 0; li < sub.points.size(); ++li) {
                    const int gi = globalOffset + static_cast<int>(li);
                    const auto cur = toScreen(sub.points[li].xz());
                    const std::uint32_t col =
                        isDone(gi) ? kDone : (progress.segment && *progress.segment == gi ? kCurrent : kPending);
                    drawSegment(img, W, H, prev.first, prev.second, cur.first, cur.second, 3, col);
                    prev = cur;
                }
            }
        }
        globalOffset += static_cast<int>(sub.points.size());
    }

    for (const auto& tr : tracks) {
        if (tr.areaId != areaId || tr.points.size() < 2)
            continue;
        for (std::size_t i = 1; i < tr.points.size(); ++i) {
            const auto a = toScreen(tr.points[i - 1]), b = toScreen(tr.points[i]);
            drawSegment(img, W, H, a.first, a.second, b.first, b.second, 1, kPlayer);
        }
    }

    for (const auto& sub : plan.subroutes) {
        if (sub.areaId != areaId)
            continue;
        if (const auto* wp = area->waypoint(sub.waypointId); wp && wp->spawn) {
            const auto s = toScreen(*wp->spawn);
            drawDisc(img, W, H, s.first, s.second, 9, kDone, kInk);
        }
        for (const auto& pt : sub.points) {
            const auto p = toScreen(pt.xz());
            drawDisc(img, W, H, p.first, p.second, 7, kWhite, kInk);
        }
    }

    if (progress.position) {
        const auto p = toScreen(*progress.position);
        drawDisc(img, W, H, p.first, p.second, 5, kPlayer, kInk);
    }

    for (const auto& d : progress.discoveries) {
        if (d.areaId != areaId)
            continue;
        const auto p = toScreen(d.xz);
        drawDisc(img, W, H, p.first, p.second, 8, d.source == L"minimap" ? kShiny : kSighting, kInk);
    }

    NativePng png;
    png.write(outputPng, img.data(), W, H, W);
}
} // namespace

std::pair<map::XY, std::wstring> markerPosition(map::XY playerWorld, const map::Area& area, double locatorScale,
                                                double locatorRatio, int x960, int y960) {
    const double dx = 2.0 * (x960 - 2.6) - 145.0;
    const double dy = 2.0 * (y960 + 1.3) - 123.0;
    if (std::hypot(dx, dy) > 68.0 || locatorScale <= 0.0 || locatorRatio <= 0.0)
        return {playerWorld, L"sighting"};
    const auto p = area.pixel(playerWorld);
    const double scale = locatorScale / locatorRatio;
    const double mx = p.x + dx * scale;
    const double my = p.y + dy * scale;
    if (mx < 0.0 || mx >= area.width || my < 0.0 || my >= area.height)
        return {playerWorld, L"sighting"};
    return {area.world({mx, my}), L"minimap"};
}

std::optional<Discovery> Discoveries::add(map::XY xz, std::wstring_view source, int segment, double seconds,
                                          int areaId, int subroute) {
    std::optional<std::pair<double, std::size_t>> nearest;
    for (std::size_t i = 0; i < items_.size(); ++i) {
        const auto& item = items_[i];
        if (item.areaId != areaId)
            continue;
        const double dist = map::distance(item.xz, xz);
        const bool recent = (seconds - lastSeen_[i]) < 4.0;
        bool match = false;
        if (item.source == L"minimap" && source == L"minimap")
            match = dist <= 7.0;
        else if (item.source == source)
            match = dist <= 10.0 || recent;
        else
            match = recent && dist < 65.0;
        if (match && (!nearest || dist < nearest->first))
            nearest = {dist, i};
    }
    Discovery found{xz, std::wstring(source), segment, std::round(seconds * 100.0) / 100.0, areaId, subroute};
    if (!nearest) {
        lastSeen_.push_back(seconds);
        items_.push_back(found);
        return found;
    }
    const std::size_t idx = nearest->second;
    lastSeen_[idx] = seconds;
    if (source == L"minimap" && items_[idx].source == L"sighting") {
        items_[idx] = found;
        return found;
    }
    return std::nullopt;
}

std::filesystem::path defaultPatrolReportsRoot() {
    const auto root = files::dataRoot();
    return root.empty() ? fs::path{} : root / L"reports" / L"patrol";
}

bool savePatrolReport(const Patrol& plan, const PatrolProgress& progress, double activeSeconds,
                      const std::vector<AreaTrack>& tracks, const map::Catalog& catalog,
                      const std::filesystem::path& reportsRoot, std::filesystem::path& outDir, std::wstring& error) {
    const fs::path base = reportsRoot.empty() ? defaultPatrolReportsRoot() : reportsRoot;
    if (base.empty()) {
        error = L"无法确定巡游报告目录。";
        return false;
    }
    const std::string uid = files::uniqueId();
    const std::wstring suffix = files::fromUtf8(uid.substr(0, std::min<std::size_t>(8, uid.size())));
    const fs::path folder = base / (folderTimestampNow() + L"-" + suffix);
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) {
        error = L"无法创建巡游报告目录。";
        return false;
    }

    Value doc = Value::object();
    doc.members[L"patrol"] = plan.document();
    doc.members[L"finished"] = Value::text(isoTimestampNow());
    doc.members[L"active_seconds"] = Value::number(fmtNum(activeSeconds));
    doc.members[L"status"] = Value::text(progress.state);
    doc.members[L"error"] = Value::text(progress.error);
    if (progress.position) {
        Value p = Value::array();
        p.values.push_back(Value::number(fmtNum(progress.position->x)));
        p.values.push_back(Value::number(fmtNum(progress.position->y)));
        doc.members[L"position"] = std::move(p);
    }
    Value completedArr = Value::array();
    auto sortedCompleted = progress.completed;
    std::sort(sortedCompleted.begin(), sortedCompleted.end());
    for (int idx : sortedCompleted)
        completedArr.values.push_back(Value::number(std::to_wstring(idx + 1)));
    doc.members[L"completed_segments"] = std::move(completedArr);
    if (progress.segment)
        doc.members[L"current_segment"] = Value::number(std::to_wstring(*progress.segment + 1));
    Value discArr = Value::array();
    for (const auto& d : progress.discoveries) {
        Value item = Value::object();
        Value xz = Value::array();
        xz.values.push_back(Value::number(fmtNum(d.xz.x)));
        xz.values.push_back(Value::number(fmtNum(d.xz.y)));
        item.members[L"xz"] = std::move(xz);
        item.members[L"source"] = Value::text(d.source);
        item.members[L"segment"] = Value::number(std::to_wstring(d.segment));
        item.members[L"seconds"] = Value::number(fmtNum(d.seconds));
        item.members[L"area_id"] = Value::number(std::to_wstring(d.areaId));
        item.members[L"subroute"] = Value::number(std::to_wstring(d.subroute));
        discArr.values.push_back(std::move(item));
    }
    doc.members[L"discoveries"] = std::move(discArr);
    doc.members[L"map"] = Value::text(L"map.png");

    renderReportMap(plan, progress, tracks, catalog, folder / L"map.png");

    const std::string encoded = files::utf8(daily::json::stringify(doc));
    if (encoded.empty() || !files::write(folder / L"report.json", encoded)) {
        error = L"无法写入巡游报告。";
        return false;
    }
    outDir = folder;
    return true;
}

} // namespace lite::patrol
