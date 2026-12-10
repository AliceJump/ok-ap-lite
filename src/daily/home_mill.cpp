#include "home_mill.h"
#include "perceptual_hash.h"
#include "../orders/names.h"
#include "../text_button.h"
#include "../vision_color.h"

#include <algorithm>
#include <cmath>
#include <cwctype>

namespace lite::daily {
namespace {

constexpr int kW = 1920;
constexpr int kH = 1080;
constexpr int kMaxScrolls = 5;
constexpr double kCardDimLevel = 215.0;
constexpr double kCardDimDelta = 10.0;

const Rect kMillIconBox = relative(0.1224, 0.3454, 0.2010, 0.4389);
const Rect kBuildingListArea = relative(0.0880, 0.1213, 0.7995, 0.8694);
const Rect kRecipeGrid = relative(0.24, 0.14, 0.63, 0.82);
const Rect kDetailTitle = relative(0.655, 0.186, 0.765, 0.225);
const Point kIngredientPt{static_cast<int>(std::lround(0.676 * kW)), static_cast<int>(std::lround(0.334 * kH))};
const Rect kIngredientCount = relative(0.633, 0.342, 0.716, 0.432);
const Point kQuantityMaxPt{static_cast<int>(std::lround(0.866 * kW)), static_cast<int>(std::lround(0.770 * kH))};
const Point kQuantityMinPt{static_cast<int>(std::lround(0.665 * kW)), static_cast<int>(std::lround(0.770 * kH))};
const Rect kQuantityBox = relative(0.730, 0.747, 0.797, 0.789);
const Point kStartButtonPt{static_cast<int>(std::lround(0.766 * kW)), static_cast<int>(std::lround(0.839 * kH))};
const Rect kPickerCounts = relative(0.28, 0.422, 0.72, 0.485);
const Point kPickerConfirmPt{static_cast<int>(std::lround(0.729 * kW)), static_cast<int>(std::lround(0.694 * kH))};
const Point kPickerClosePt{static_cast<int>(std::lround(0.822 * kW)), static_cast<int>(std::lround(0.264 * kH))};
const Rect kPickerButtonBox = relative(0.640, 0.665, 0.820, 0.725);
const Rect kQueueBox = relative(0.149, 0.500, 0.237, 0.874);
constexpr std::array<double, 4> kQueueCenters{0.553, 0.645, 0.737, 0.829};

int hamming(std::uint64_t a, std::uint64_t b) {
    std::uint64_t x = a ^ b;
    int count = 0;
    while (x) {
        x &= x - 1;
        ++count;
    }
    return count;
}

std::wstring lowerClean(std::wstring_view text) {
    std::wstring s = orders::names::clean(text);
    for (wchar_t& c : s) {
        if (c >= L'A' && c <= L'Z')
            c = static_cast<wchar_t>(c - L'A' + L'a');
        else if (c == L'Í')
            c = L'í';
        else if (c == L'É')
            c = L'é';
    }
    return s;
}

std::wstring lowerItem(std::wstring_view text) {
    std::wstring s = orders::names::item(text);
    for (wchar_t& c : s) {
        if (c >= L'A' && c <= L'Z')
            c = static_cast<wchar_t>(c - L'A' + L'a');
        else if (c == L'Í')
            c = L'í';
        else if (c == L'É')
            c = L'é';
    }
    return s;
}

bool endsWith(std::wstring_view s, std::wstring_view tail) {
    return s.size() >= tail.size() && s.substr(s.size() - tail.size()) == tail;
}

bool matchToken(std::wstring_view value, std::wstring_view pat, bool suffix) {
    return value == pat || (suffix && endsWith(value, pat));
}

bool matchTomatoJp(std::wstring_view value, bool suffix) {
    // 潤いトマトソ(?:ース|[.]{2,})
    constexpr std::wstring_view prefix = L"潤いトマトソ";
    auto checkFrom = [&](std::size_t pos) {
        if (pos + prefix.size() > value.size() || value.substr(pos, prefix.size()) != prefix)
            return false;
        const std::wstring_view rest = value.substr(pos + prefix.size());
        if (rest == L"ース")
            return true;
        if (rest.size() >= 2 && std::all_of(rest.begin(), rest.end(), [](wchar_t c) { return c == L'.'; }))
            return true;
        return false;
    };
    if (!suffix)
        return checkFrom(0);
    for (std::size_t pos = value.find(prefix); pos != std::wstring_view::npos; pos = value.find(prefix, pos + 1))
        if (checkFrom(pos))
            return true;
    return false;
}

bool matchMillValue(MillKey key, std::wstring_view value, bool suffix) {
    if (value.empty())
        return false;
    auto anyOf = [&](std::initializer_list<std::wstring_view> list) {
        for (auto tok : list)
            if (matchToken(value, tok, suffix))
                return true;
        return false;
    };
    switch (key) {
    case MillKey::working:
        return anyOf({L"工作中", L"working", L"作業中", L"작업중", L"trabajando"});
    case MillKey::ready:
        return anyOf({L"待收取", L"ready", L"受取待ち", L"수령대기", L"listo"});
    case MillKey::crafted: {
        std::wstring_view v = value;
        if (!v.empty() && (v.back() == L'!' || v.back() == L'！'))
            v.remove_suffix(1);
        for (auto tok : {L"制作完成", L"製作完成", L"complete", L"completed", L"done", L"生産完了", L"製作完了",
                         L"完成", L"제작완료", L"완료", L"completado", L"listo"}) {
            if (matchToken(v, tok, suffix))
                return true;
        }
        return false;
    }
    case MillKey::queueIdle:
        return orders::names::idle(value);
    case MillKey::salt:
        return anyOf({L"盐", L"鹽", L"salt", L"塩", L"소금", L"sal"});
    case MillKey::wheatFlour:
        return anyOf({L"金麦面粉", L"金麥麵粉", L"wheatflour", L"goldwheatflour", L"goldenwheatflour", L"金麦粉",
                      L"金小麦粉", L"금밀가루", L"harinadetrigo"});
    case MillKey::moonPotato:
        return anyOf({L"新月薯泥", L"crescentpotatomash", L"moonpotatomash", L"potatomash", L"イモペースト",
                      L"초승달감자", L"purédepatatamedialuna"});
    case MillKey::wolfPepper:
        return anyOf({L"狼椒粉", L"wolfpepperpowder", L"wolfpepper", L"レッチルフの粉", L"늑대후추",
                      L"pimientadelobo"});
    case MillKey::tomatoSauce:
        return anyOf({L"红茄酱", L"紅茄醬", L"tomatosauce", L"tomatopaste", L"토마토소스", L"salsadetomate"}) ||
               matchTomatoJp(value, suffix);
    case MillKey::cornFlour:
        return anyOf({L"玉米粉", L"cornflour", L"cornmeal", L"コーンミール", L"옥수수가루", L"harinademaíz"});
    case MillKey::pieFlour:
        return anyOf({L"派派粉", L"pieflour", L"paiflour", L"ペペパウダー", L"파이가루", L"harinadetarta"});
    }
    return false;
}

bool validGroupedInteger(std::wstring_view s) {
    if (s.empty())
        return false;
    if (s.find(L',') == std::wstring_view::npos) {
        return std::all_of(s.begin(), s.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
    }
    std::size_t pos = 0;
    std::size_t comma = s.find(L',');
    if (comma < 1 || comma > 3)
        return false;
    for (std::size_t i = 0; i < comma; ++i)
        if (s[i] < L'0' || s[i] > L'9')
            return false;
    pos = comma + 1;
    while (pos < s.size()) {
        std::size_t next = s.find(L',', pos);
        const std::size_t len = (next == std::wstring_view::npos ? s.size() : next) - pos;
        if (len != 3)
            return false;
        for (std::size_t i = pos; i < pos + 3; ++i)
            if (s[i] < L'0' || s[i] > L'9')
                return false;
        if (next == std::wstring_view::npos)
            return true;
        pos = next + 1;
    }
    return false;
}

double regionChannelMedian(Reader& reader, Rect r) {
    const Image im = reader.read(r);
    if (!im || im.rect.w <= 0 || im.rect.h <= 0)
        return -1.0;
    std::array<int, 256> hist{};
    const int total = im.rect.w * im.rect.h * 3;
    for (int y = 0; y < im.rect.h; ++y) {
        const auto* row = im.pixels + static_cast<std::size_t>(y) * im.stride;
        for (int x = 0; x < im.rect.w; ++x) {
            const auto p = row[x];
            ++hist[p & 255u];
            ++hist[(p >> 8) & 255u];
            ++hist[(p >> 16) & 255u];
        }
    }
    const double rank = (total - 1) * 0.5;
    const int first = static_cast<int>(rank), second = static_cast<int>(std::ceil(rank));
    int acc = 0, low = -1;
    for (int i = 0; i < 256; ++i) {
        acc += hist[i];
        if (low < 0 && acc > first)
            low = i;
        if (acc > second)
            return low + (i - low) * (rank - first);
    }
    return -1.0;
}

double pointLevel(Reader& reader, double x, double y) {
    const int x0 = static_cast<int>(std::lround((x - 0.002) * kW));
    const int y0 = static_cast<int>(std::lround((y - 0.002) * kH));
    const int x1 = static_cast<int>(std::lround((x + 0.002) * kW));
    const int y1 = static_cast<int>(std::lround((y + 0.002) * kH));
    return regionChannelMedian(reader, {x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)});
}

bool hasMaterialChoiceDialog(Reader& reader) {
    const double grey = pointLevel(reader, 0.624, 0.680);
    if (!(grey > 194.0 && grey < 236.0 && pointLevel(reader, 0.198, 0.257) > 228.0 &&
          pointLevel(reader, 0.797, 0.287) > 228.0 && pointLevel(reader, 0.775, 0.691) < 95.0))
        return false;
    const Rect r = relative(0.321, 0.469, 0.788, 0.520);
    const Image im = reader.read(r);
    if (!im || im.rect.w <= 0 || im.rect.h <= 0)
        return false;
    const int w = im.rect.w, h = im.rect.h;
    std::vector<std::uint8_t> dark(static_cast<std::size_t>(w) * h);
    for (int y = 0; y < h; ++y) {
        const auto* row = im.pixels + static_cast<std::size_t>(y) * im.stride;
        for (int x = 0; x < w; ++x) {
            const auto p = row[x];
            const int g = (4899 * int((p >> 16) & 255) + 9617 * int((p >> 8) & 255) + 1868 * int(p & 255) + 8192) >> 14;
            dark[static_cast<std::size_t>(y) * w + x] = g < 167 ? 1 : 0;
        }
    }
    int matched = 0;
    std::vector<int> q;
    for (int i = 0; i < w * h; ++i) {
        if (!dark[i])
            continue;
        q.assign(1, i);
        dark[i] = 0;
        int minX = i % w, maxX = minX, minY = i / w, maxY = minY;
        for (std::size_t qi = 0; qi < q.size(); ++qi) {
            const int cx = q[qi] % w, cy = q[qi] / w;
            minX = std::min(minX, cx);
            maxX = std::max(maxX, cx);
            minY = std::min(minY, cy);
            maxY = std::max(maxY, cy);
            for (int ny = std::max(0, cy - 1); ny <= std::min(h - 1, cy + 1); ++ny)
                for (int nx = std::max(0, cx - 1); nx <= std::min(w - 1, cx + 1); ++nx) {
                    const int nidx = ny * w + nx;
                    if (dark[nidx]) {
                        dark[nidx] = 0;
                        q.push_back(nidx);
                    }
                }
        }
        const int cw = maxX - minX + 1, ch = maxY - minY + 1;
        const double aspect = static_cast<double>(cw) / ch;
        const double fill = static_cast<double>(q.size()) / (cw * ch);
        if (ch > 0.025 * kH && ch < 0.036 * kH && aspect > 0.88 && aspect < 1.12 && fill > 0.58 && fill < 0.87)
            ++matched;
    }
    return matched == 1;
}

const wchar_t* productDisplayName(MillKey key) {
    switch (key) {
    case MillKey::salt:
        return L"生产·盐";
    case MillKey::wheatFlour:
        return L"生产·金麦面粉";
    case MillKey::moonPotato:
        return L"生产·新月薯泥";
    case MillKey::wolfPepper:
        return L"生产·狼椒粉";
    case MillKey::tomatoSauce:
        return L"生产·红茄酱";
    case MillKey::cornFlour:
        return L"生产·玉米粉";
    case MillKey::pieFlour:
        return L"生产·派派粉";
    default:
        return L"磨坊产物";
    }
}

int countIdle(const std::array<MillSlot, 4>& q) {
    return static_cast<int>(std::count(q.begin(), q.end(), MillSlot::idle));
}

int firstReady(const std::array<MillSlot, 4>& q) {
    for (int i = 0; i < 4; ++i)
        if (q[i] == MillSlot::ready)
            return i;
    return -1;
}

} // namespace

std::optional<MillAmount> parseMillAmounts(std::wstring_view raw, std::optional<int> unitCost) {
    std::wstring s = lowerClean(raw);
    for (wchar_t& c : s) {
        if (c == L'\u2044' || c == L'\u2215') // ⁄ or ∕
            c = L'/';
    }
    if (unitCost && s.find(L'/') == std::wstring::npos) {
        s += L'/';
        s += std::to_wstring(*unitCost);
    }
    const std::size_t slash = s.find(L'/');
    if (slash == std::wstring::npos || slash == 0 || slash + 1 >= s.size() ||
        s.find(L'/', slash + 1) != std::wstring::npos)
        return std::nullopt;

    std::wstring_view lhs(s.data(), slash);
    std::wstring_view rhs(s.data() + slash + 1, s.size() - slash - 1);
    if (!validGroupedInteger(rhs))
        return std::nullopt;

    int required = 0;
    for (wchar_t c : rhs) {
        if (c == L',')
            continue;
        if (required > 200000000)
            return std::nullopt;
        required = required * 10 + (c - L'0');
    }
    if (required <= 0)
        return std::nullopt;

    double scale = 1.0;
    bool hasUnit = false;
    if (!lhs.empty()) {
        const wchar_t last = lhs.back();
        if (last == L'k') {
            scale = 1000.0;
            hasUnit = true;
            lhs.remove_suffix(1);
        } else if (last == L'm') {
            scale = 1000000.0;
            hasUnit = true;
            lhs.remove_suffix(1);
        } else if (last == L'万' || last == L'萬') {
            scale = 10000.0;
            hasUnit = true;
            lhs.remove_suffix(1);
        }
    }
    if (lhs.empty())
        return std::nullopt;

    std::wstring_view whole = lhs;
    std::wstring_view frac;
    const std::size_t dot = lhs.find(L'.');
    if (dot != std::wstring_view::npos) {
        if (!hasUnit || dot == 0 || dot + 1 >= lhs.size() || lhs.find(L'.', dot + 1) != std::wstring_view::npos)
            return std::nullopt;
        whole = lhs.substr(0, dot);
        frac = lhs.substr(dot + 1);
        if (!std::all_of(frac.begin(), frac.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
            return std::nullopt;
    }
    if (!validGroupedInteger(whole))
        return std::nullopt;

    double value = 0.0;
    for (wchar_t c : whole) {
        if (c != L',')
            value = value * 10.0 + (c - L'0');
    }
    if (!frac.empty()) {
        double place = 0.1;
        for (wchar_t c : frac) {
            value += (c - L'0') * place;
            place *= 0.1;
        }
    }
    return MillAmount{value * scale, required};
}

bool matchesMillKey(MillKey key, std::wstring_view text, bool suffix) {
    const std::wstring clean = lowerClean(text);
    if (matchMillValue(key, clean, suffix))
        return true;
    const std::wstring simp = lowerItem(text);
    return simp != clean && matchMillValue(key, simp, suffix);
}

std::vector<TextHit> joinMillWords(std::vector<TextHit> words) {
    std::sort(words.begin(), words.end(), [](const TextHit& a, const TextHit& b) { return a.box.x < b.box.x; });
    std::vector<TextHit> lines;
    for (auto& word : words) {
        if (word.text.empty())
            continue;
        bool merged = false;
        const double wy = word.box.y + word.box.h * 0.5;
        for (auto& line : lines) {
            const double height = static_cast<double>(std::max(line.box.h, word.box.h));
            const double gap = static_cast<double>(word.box.x - (line.box.x + line.box.w));
            const double ly = line.box.y + line.box.h * 0.5;
            if (gap < -height * 0.3 || gap > height || std::abs(ly - wy) > height * 0.45)
                continue;
            const int x1 = line.box.x;
            const int y1 = std::min(line.box.y, word.box.y);
            const int x2 = std::max(line.box.x + line.box.w, word.box.x + word.box.w);
            const int y2 = std::max(line.box.y + line.box.h, word.box.y + word.box.h);
            line.box = {x1, y1, x2 - x1, y2 - y1};
            line.text += word.text;
            line.confidence = std::min(line.confidence, word.confidence);
            merged = true;
            break;
        }
        if (!merged)
            lines.push_back(std::move(word));
    }
    return lines;
}

bool HomeMill::inMill(Frame& frame) {
    return frame.find("home_building_mill", kMillIconBox, Filter::color, 0.6).has_value() &&
           !Navigation::visible(frame, Page::buildings);
}

bool HomeMill::inPicker(Frame& frame) {
    auto& reader = frame.pixels();
    if (hasMaterialChoiceDialog(reader))
        return true;
    const double mid = regionChannelMedian(reader, relative(0.49, 0.41, 0.51, 0.43));
    if (mid < 200.0)
        return false;
    for (auto [px, py] : {std::pair{0.30, 0.20}, std::pair{0.05, 0.50}}) {
        const int cx = static_cast<int>(px * kW), cy = static_cast<int>(py * kH);
        const double med = regionChannelMedian(reader, {cx - 3, cy - 3, 6, 6});
        if (med < 0.0 || med >= 120.0)
            return false;
    }
    return findTextButton(reader, kPickerButtonBox, darkTextButton(0.20, 0.80, 0.45)).has_value() ||
           findTextButton(reader, kPickerButtonBox, goldTextButton(0.20, 0.80)).has_value();
}

bool HomeMill::isDetail(Frame& frame) {
    auto& reader = frame.pixels();
    const double bottom = pointLevel(reader, 0.500, 0.669);
    return pointLevel(reader, 0.300, 0.325) < 90.0 && pointLevel(reader, 0.720, 0.321) > 228.0 && bottom > 194.0 &&
           bottom < 228.0;
}

bool HomeMill::slotSelected(Frame& frame, Point pt) {
    const int x0 = std::max(0, pt.x - static_cast<int>(std::lround(0.019 * kW)));
    const int x1 = std::min(kW, pt.x + static_cast<int>(std::lround(0.019 * kW)));
    const int y0 = std::max(0, pt.y - static_cast<int>(std::lround(0.126 * kH)));
    const int y1 = std::min(kH, pt.y - static_cast<int>(std::lround(0.086 * kH)));
    if (x1 <= x0 || y1 <= y0)
        return false;
    const Image strip = frame.pixels().read({x0, y0, x1 - x0, y1 - y0});
    if (!strip)
        return false;
    for (int y = 0; y < strip.rect.h; ++y) {
        int gold = 0;
        const auto* row = strip.pixels + static_cast<std::size_t>(y) * strip.stride;
        for (int x = 0; x < strip.rect.w; ++x) {
            const auto c = color::hsv(row[x]);
            gold += (c.h >= 12 && c.h <= 35 && c.s >= 32 && c.v >= 190);
        }
        if (gold * 2 > strip.rect.w)
            return true;
    }
    return false;
}

std::optional<double> HomeMill::cardLevel(Frame& frame, const Rect& box) {
    const int cx = box.x + box.w / 2, cy = box.y + box.h / 2;
    const int x1 = std::max(0, static_cast<int>(cx - 0.02 * kW));
    const int x2 = std::min(kW, std::max(0, static_cast<int>(cx + 0.02 * kW)));
    const int y1 = std::max(0, static_cast<int>(cy - 0.035 * kH));
    const int y2 = std::min(kH, std::max(0, static_cast<int>(cy - 0.012 * kH)));
    if (x2 <= x1 || y2 <= y1)
        return std::nullopt;
    const Image roi = frame.pixels().read({x1, y1, x2 - x1, y2 - y1});
    if (!roi)
        return std::nullopt;
    std::uint64_t sum = 0;
    const std::uint64_t count = static_cast<std::uint64_t>(roi.rect.w) * roi.rect.h * 3;
    for (int y = 0; y < roi.rect.h; ++y) {
        const auto* row = roi.pixels + static_cast<std::size_t>(y) * roi.stride;
        for (int x = 0; x < roi.rect.w; ++x) {
            const auto p = row[x];
            sum += (p & 255u) + ((p >> 8) & 255u) + ((p >> 16) & 255u);
        }
    }
    return count ? std::optional<double>{static_cast<double>(sum) / static_cast<double>(count)} : std::nullopt;
}

bool HomeMill::cardDimmed(Frame& frame, const Rect& box, const std::vector<TextHit>& words, bool relativeDim) {
    const auto level = cardLevel(frame, box);
    if (!level)
        return false;
    if (!relativeDim)
        return *level < kCardDimLevel;
    static constexpr MillKey kAllProducts[]{MillKey::salt,       MillKey::wheatFlour, MillKey::moonPotato,
                                            MillKey::wolfPepper, MillKey::tomatoSauce, MillKey::cornFlour,
                                            MillKey::pieFlour};
    std::vector<double> peers;
    for (const auto& w : words) {
        if (w.box.x == box.x && w.box.y == box.y && w.box.w == box.w && w.box.h == box.h)
            continue;
        bool isProduct = false;
        for (auto pk : kAllProducts) {
            if (matchesMillKey(pk, w.text)) {
                isProduct = true;
                break;
            }
        }
        if (!isProduct)
            continue;
        if (auto peer = cardLevel(frame, w.box))
            peers.push_back(*peer);
    }
    if (peers.size() < 2)
        return false;
    std::sort(peers.begin(), peers.end());
    const std::size_t n = peers.size();
    const double median = (n % 2) ? peers[n / 2] : 0.5 * (peers[n / 2 - 1] + peers[n / 2]);
    return *level < median - kCardDimDelta;
}

std::vector<TextHit> HomeMill::readWords(Frame& frame, Rect box, bool enlarge) {
    auto raw = enlarge ? frame.ocrEnlarged(box) : frame.ocr(box);
    raw.erase(std::remove_if(raw.begin(), raw.end(), [](const TextHit& h) { return h.confidence < 0.35; }), raw.end());
    return joinMillWords(std::move(raw));
}

std::optional<HomeMill::Queue> HomeMill::readQueue(Frame& frame, bool enlarge) {
    std::array<unsigned, 4> masks{};
    for (const auto& word : readWords(frame, kQueueBox, enlarge)) {
        const double y = (word.box.y + word.box.h * 0.5) / kH;
        int idx = 0;
        double bestDist = std::abs(y - kQueueCenters[0]);
        for (int i = 1; i < 4; ++i) {
            const double d = std::abs(y - kQueueCenters[i]);
            if (d < bestDist) {
                bestDist = d;
                idx = i;
            }
        }
        if (bestDist > 0.043)
            continue;
        if (const auto amt = parseMillAmounts(word.text)) {
            const double whole = std::floor(amt->owned);
            if (amt->owned <= amt->required && std::abs(amt->owned - whole) < 1e-6) {
                const bool done = static_cast<int>(std::lround(amt->owned)) == amt->required;
                masks[idx] |= done ? 4u : 2u;
            }
        } else if (matchesMillKey(MillKey::queueIdle, word.text)) {
            masks[idx] |= 1u;
        } else if (matchesMillKey(MillKey::crafted, word.text) || matchesMillKey(MillKey::ready, word.text)) {
            masks[idx] |= 4u;
        } else if (matchesMillKey(MillKey::working, word.text)) {
            masks[idx] |= 2u;
        }
    }
    Queue q{};
    for (int i = 0; i < 4; ++i) {
        if (masks[i] == 1u)
            q[i] = MillSlot::idle;
        else if (masks[i] == 2u)
            q[i] = MillSlot::busy;
        else if (masks[i] == 4u)
            q[i] = MillSlot::ready;
        else
            return std::nullopt;
    }
    return q;
}

std::optional<int> HomeMill::readQuantity(Frame& frame, bool enlarge) {
    const auto words = readWords(frame, kQuantityBox, enlarge);
    if (words.size() != 1)
        return std::nullopt;
    const std::wstring val = lowerClean(words[0].text);
    if (val.empty() || !std::all_of(val.begin(), val.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
        return std::nullopt;
    int out = 0;
    for (wchar_t c : val) {
        if (out > 1000000)
            return std::nullopt;
        out = out * 10 + (c - L'0');
    }
    return out;
}

std::optional<MillAmount> HomeMill::readIngredientAmounts(Frame& frame, bool enlarge) {
    for (const auto& word : readWords(frame, kIngredientCount, enlarge))
        if (const auto amt = parseMillAmounts(word.text))
            return amt;
    return std::nullopt;
}

bool HomeMill::detailMatches(Frame& frame, MillKey key) {
    for (const auto& word : readWords(frame, kDetailTitle, false))
        if (matchesMillKey(key, word.text, /*suffix=*/true))
            return true;
    return false;
}

bool HomeMill::batchMatches(Frame& frame, int unitCost, bool useMax, bool enlarge) {
    const auto qty = readQuantity(frame, enlarge);
    const auto amt = readIngredientAmounts(frame, enlarge);
    if (!qty || *qty <= 0 || !amt)
        return false;
    if (amt->required != (*qty) * unitCost || amt->owned < amt->required)
        return false;
    if (useMax)
        return *qty > 1 || amt->owned < 2.0 * unitCost;
    return *qty == 1;
}

std::vector<MillKey> HomeMill::enabledProducts(const HomeMillOptions& opt) const {
    std::vector<MillKey> out;
    if (opt.salt) out.push_back(MillKey::salt);
    if (opt.wheatFlour) out.push_back(MillKey::wheatFlour);
    if (opt.moonPotato) out.push_back(MillKey::moonPotato);
    if (opt.wolfPepper) out.push_back(MillKey::wolfPepper);
    if (opt.tomatoSauce) out.push_back(MillKey::tomatoSauce);
    if (opt.cornFlour) out.push_back(MillKey::cornFlour);
    if (opt.pieFlour) out.push_back(MillKey::pieFlour);
    return out;
}

void HomeMill::acknowledge(bool sent) {
    if (phase_ == Phase::claimHome) {
        home_.acknowledge(sent);
        return;
    }
    if (awaitingAck_) {
        awaitingAck_ = false;
        if (!sent)
            clickFailed_ = true;
    }
}

Tick HomeMill::step(Frame& frame, Navigation& nav, const HomeMillOptions& options, std::uint64_t now) {
    if (clickFailed_) {
        clickFailed_ = false;
        return {Status::failed, {}, 0, L"磨坊操作未确认，请检查游戏画面和生产队列。"};
    }
    if (now < next_)
        return {Status::running, {}, static_cast<unsigned>(next_ - now), L""};

    auto wait = [&](unsigned ms, Action a = {}, const wchar_t* detail = L"") -> Tick {
        next_ = now + ms;
        return {Status::running, a, ms, detail};
    };
    auto tap = [&](Point p, unsigned ms, const wchar_t* detail) -> Tick {
        awaitingAck_ = true;
        next_ = now + ms;
        return {Status::running, Action::click(p), ms, detail};
    };
    auto recipeErr = [&](MillKey key) -> Tick {
        statusBuf_ = std::wstring(L"无法确认磨坊配方或原料数量（") + productDisplayName(key) + L"）。";
        return {Status::failed, {}, 0, statusBuf_.c_str()};
    };
    const auto keys = enabledProducts(options);
    auto beginRound = [&]() {
        roundStarted_ = 0;
        initialQueueValid_ = false;
        expectedIdleMin_ = -1;
        expectedIdleExact_ = -1;
        enlarge_ = false;
        phase_ = Phase::collectWait;
        deadline_ = now + 5000;
    };
    auto beginNextProduct = [&]() {
        if (freeSlots_ <= 0 || keys.empty() || produceStep_ >= static_cast<int>(keys.size())) {
            expectedIdleMin_ = -1;
            expectedIdleExact_ = -1;
            enlarge_ = false;
            phase_ = Phase::postCollectWait;
            deadline_ = now + 5000;
            return;
        }
        const int idx = (productOffset_ + produceStep_) % static_cast<int>(keys.size());
        activeProduct_ = keys[idx];
        enlarge_ = false;
        phase_ = Phase::findRecipe;
        deadline_ = now + 3000;
    };

    for (;;) {
        switch (phase_) {
        case Phase::init:
            totalStarted_ = 0;
            productOffset_ = 0;
            millFound_ = false;
            scrolls_ = 0;
            if (inPicker(frame)) {
                phase_ = Phase::initClosePicker;
                deadline_ = now + 3000;
                return tap(kPickerClosePt, 150, L"关闭磨坊选料弹窗");
            }
            if (inMill(frame)) {
                phase_ = Phase::initLeaveMill;
                break;
            }
            phase_ = options.claimHomeFirst ? Phase::claimHome : Phase::goHome;
            if (phase_ == Phase::claimHome)
                home_.reset();
            nav.reset();
            break;

        case Phase::initClosePicker:
            if (!inPicker(frame)) {
                phase_ = inMill(frame) ? Phase::initLeaveMill : (options.claimHomeFirst ? Phase::claimHome : Phase::goHome);
                if (phase_ == Phase::claimHome)
                    home_.reset();
                nav.reset();
                break;
            }
            if (now >= deadline_)
                return {Status::failed, {}, 0, L"磨坊操作未确认，请检查游戏画面和生产队列。"};
            return wait(150, {}, L"关闭磨坊选料弹窗");

        case Phase::initLeaveMill:
            phase_ = Phase::initEnsureBuildings;
            nav.reset();
            return wait(1000, Action::key(0x1b), L"退出上次中断的磨坊界面");

        case Phase::initEnsureBuildings: {
            auto t = nav.go(frame, Page::buildings, now);
            if (t.status == Status::failed)
                return t;
            if (t.status != Status::done)
                return t;
            nav.reset();
            phase_ = options.claimHomeFirst ? Phase::claimHome : Phase::goHome;
            if (phase_ == Phase::claimHome)
                home_.reset();
            break;
        }

        case Phase::claimHome: {
            auto t = home_.step(frame, nav, now, /*hatch=*/false);
            if (t.status == Status::running)
                return t;
            // Home daily failure does not block mill production, matching upstream.
            nav.reset();
            phase_ = Phase::goHome;
            break;
        }

        case Phase::goHome: {
            auto t = nav.go(frame, Page::home, now);
            if (t.status != Status::done)
                return t;
            nav.reset();
            phase_ = Phase::openBuildings;
            deadline_ = now + 10000;
            break;
        }

        case Phase::openBuildings:
            if (Navigation::visible(frame, Page::buildings)) {
                scrolls_ = 0;
                phase_ = Phase::scanGrid;
                deadline_ = now + 2000;
                break;
            }
            if (auto btn = frame.find("home_building_manage")) {
                phase_ = Phase::ensureBuildings;
                nav.reset();
                return wait(1000, Action::click(center(*btn)), L"打开家园建筑");
            }
            if (now >= deadline_)
                return {Status::failed, {}, 0, L"未找到家园建筑管理入口"};
            return wait(100, {}, L"查找家园建筑管理");

        case Phase::ensureBuildings: {
            auto t = nav.go(frame, Page::buildings, now);
            if (t.status != Status::done)
                return t;
            nav.reset();
            scrolls_ = 0;
            phase_ = Phase::scanGrid;
            deadline_ = now + 2000;
            break;
        }

        case Phase::scanGrid: {
            // 2 rows x 4 columns in reverse order (matching upstream HomeBuildingTask).
            constexpr double rowBounds[3]{0.20, 0.49, 0.78};
            constexpr double colBounds[5]{0.08, 0.26, 0.44, 0.62, 0.80};
            for (int r = 1; r >= 0; --r) {
                for (int c = 3; c >= 0; --c) {
                    const Rect cell = relative(colBounds[c], rowBounds[r], colBounds[c + 1], rowBounds[r + 1]);
                    if (auto hit = frame.find("home_building_mill", cell, Filter::color, 0.80)) {
                        millStation_ = center(*hit);
                        phase_ = Phase::openMill;
                        deadline_ = now + 10000;
                        return wait(1000, Action::click(millStation_), L"打开磨坊");
                    }
                }
            }
            if (now >= deadline_) {
                if (scrolls_ >= kMaxScrolls)
                    return {Status::failed, {}, 0, L"未在建筑管理中找到磨坊，请确认磨坊建在「生产建筑」里"};
                phase_ = Phase::scrollGrid;
                break;
            }
            return wait(100, {}, L"扫描磨坊建筑");
        }

        case Phase::openMill:
            if (inMill(frame)) {
                millFound_ = true;
                beginRound();
                break;
            }
            if (now >= deadline_)
                return {Status::failed, {}, 0, L"打开磨坊超时"};
            if (Navigation::visible(frame, Page::buildings))
                return wait(1000, Action::click(millStation_), L"打开磨坊");
            return wait(100, {}, L"等待进入磨坊");

        case Phase::scrollGrid:
            beforeScrollHash_ = perceptualHash(frame.pixels(), kBuildingListArea);
            ++scrolls_;
            phase_ = Phase::scrollCheck;
            return wait(200, Action::scroll(center(relative(0.5, 0.5, 0.5, 0.5)), -18), L"滚动建筑列表");

        case Phase::scrollCheck: {
            const auto afterHash = perceptualHash(frame.pixels(), kBuildingListArea);
            const bool atEnd = beforeScrollHash_ && afterHash && hamming(*beforeScrollHash_, *afterHash) <= 3;
            if (atEnd)
                return {Status::failed, {}, 0, L"未在建筑管理中找到磨坊，请确认磨坊建在「生产建筑」里"};
            phase_ = Phase::scanGrid;
            deadline_ = now + 2000;
            break;
        }

        case Phase::collectWait: {
            if (inMill(frame)) {
                const auto q = readQueue(frame, enlarge_);
                if (q && (expectedIdleMin_ < 0 || countIdle(*q) > expectedIdleMin_)) {
                    if (!initialQueueValid_) {
                        initialQueue_ = *q;
                        initialQueueValid_ = true;
                    }
                    const int rIdx = firstReady(*q);
                    if (rIdx >= 0) {
                        expectedIdleMin_ = countIdle(*q);
                        enlarge_ = false;
                        deadline_ = now + 5000;
                        const Point slotPt{static_cast<int>(std::lround(0.132 * kW)),
                                           static_cast<int>(std::lround(kQueueCenters[rIdx] * kH))};
                        return tap(slotPt, 150, L"领取磨坊成品");
                    }
                    // Done pre-collecting; begin producing into free slots.
                    freeSlots_ = countIdle(*q);
                    produceStep_ = 0;
                    beginNextProduct();
                    break;
                }
                enlarge_ = !q && !enlarge_;
            }
            if (now >= deadline_)
                return {Status::failed, {}, 0, L"磨坊操作未确认，请检查游戏画面和生产队列。"};
            return wait(150, {}, L"读取磨坊队列");
        }

        case Phase::findRecipe: {
            if (inMill(frame)) {
                const auto words = readWords(frame, kRecipeGrid, enlarge_);
                for (const auto& w : words) {
                    if (matchesMillKey(activeProduct_, w.text)) {
                        if (cardDimmed(frame, w.box, words, options.relativeDim)) {
                            ++produceStep_;
                            beginNextProduct();
                            goto next_iter;
                        }
                        recipeCenter_ = center(w.box);
                        selectAttempt_ = 0;
                        phase_ = Phase::selectRecipe;
                        deadline_ = now + 1500;
                        const Point clickPt{recipeCenter_.x + static_cast<int>(0.09 * kW), recipeCenter_.y};
                        return tap(clickPt, 150, L"选择磨坊配方");
                    }
                }
                enlarge_ = true;
            }
            if (now >= deadline_)
                return recipeErr(activeProduct_);
            return wait(150, {}, L"查找磨坊配方");
        }

        case Phase::selectRecipe:
            if (inMill(frame) && detailMatches(frame, activeProduct_)) {
                phase_ = Phase::tapMin;
                break;
            }
            if (now >= deadline_) {
                if (selectAttempt_ == 0) {
                    selectAttempt_ = 1;
                    deadline_ = now + 1500;
                    return tap(recipeCenter_, 150, L"重试选择磨坊配方");
                }
                return recipeErr(activeProduct_);
            }
            return wait(150, {}, L"确认磨坊配方详情");

        case Phase::tapMin:
            enlarge_ = false;
            phase_ = Phase::readUnit;
            deadline_ = now + 3000;
            return tap(kQuantityMinPt, 250, L"读取单份原料用量");

        case Phase::readUnit:
            if (inMill(frame) && detailMatches(frame, activeProduct_)) {
                if (readQuantity(frame, enlarge_) == 1) {
                    if (const auto amt = readIngredientAmounts(frame, enlarge_)) {
                        currentUnitCost_ = amt->required;
                        phase_ = Phase::openPicker;
                        deadline_ = now + 2000;
                        return tap(kIngredientPt, 150, L"选择磨坊原料品质");
                    }
                }
                enlarge_ = !enlarge_;
            }
            if (now >= deadline_)
                return recipeErr(activeProduct_);
            return wait(150, {}, L"读取磨坊原料用量");

        case Phase::openPicker:
            if (inPicker(frame)) {
                enlarge_ = false;
                phase_ = Phase::readPicker;
                deadline_ = now + 2000;
                break;
            }
            if (isDetail(frame)) {
                // Fixed ingredient (e.g. Salt) opens item detail instead of material picker.
                enlarge_ = false;
                phase_ = Phase::verifyUnit;
                deadline_ = now + 3000;
                return wait(400, Action::key(0x1b), L"固定原料确认");
            }
            if (now >= deadline_)
                return recipeErr(activeProduct_);
            return wait(150, {}, L"等待原料选择弹窗");

        case Phase::readPicker: {
            if (inPicker(frame)) {
                std::vector<Point> available;
                bool sawAnySlot = false;
                for (const auto& w : readWords(frame, kPickerCounts, enlarge_)) {
                    if (const auto amt = parseMillAmounts(w.text, currentUnitCost_)) {
                        sawAnySlot = true;
                        if (amt->owned >= amt->required)
                            available.push_back(center(w.box));
                    }
                }
                if (sawAnySlot) {
                    if (available.empty()) {
                        phase_ = Phase::closePickerSkip;
                        deadline_ = now + 3000;
                        return tap(kPickerClosePt, 150, L"原料不足跳过当前配方");
                    }
                    auto cmp = [](const Point& a, const Point& b) {
                        return a.x != b.x ? a.x < b.x : a.y < b.y;
                    };
                    chosenSlot_ = options.preferHighQuality
                                      ? *std::max_element(available.begin(), available.end(), cmp)
                                      : *std::min_element(available.begin(), available.end(), cmp);
                    phase_ = Phase::waitSlotSelected;
                    deadline_ = now + 2000;
                    const Point iconPt{chosenSlot_.x, chosenSlot_.y - static_cast<int>(std::lround(0.05 * kH))};
                    return tap(iconPt, 150, L"选中磨坊原料");
                }
                enlarge_ = !enlarge_;
            }
            if (now >= deadline_)
                return recipeErr(activeProduct_);
            return wait(150, {}, L"读取可选原料库存");
        }

        case Phase::waitSlotSelected:
            if (inPicker(frame) && slotSelected(frame, chosenSlot_)) {
                phase_ = Phase::confirmPicker;
                deadline_ = now + 3000;
                return tap(kPickerConfirmPt, 150, L"确认磨坊原料");
            }
            if (now >= deadline_)
                return recipeErr(activeProduct_);
            return wait(150, {}, L"确认原料选中状态");

        case Phase::confirmPicker:
            if (inMill(frame) && !inPicker(frame)) {
                enlarge_ = false;
                phase_ = Phase::verifyUnit;
                deadline_ = now + 3000;
                break;
            }
            if (now >= deadline_)
                return recipeErr(activeProduct_);
            return wait(150, {}, L"等待原料弹窗关闭");

        case Phase::closePickerSkip:
            if (!inPicker(frame)) {
                ++produceStep_;
                beginNextProduct();
                break;
            }
            if (now >= deadline_)
                return {Status::failed, {}, 0, L"磨坊操作未确认，请检查游戏画面和生产队列。"};
            return wait(150, {}, L"关闭原料选择弹窗");

        case Phase::verifyUnit:
            if (inMill(frame) && detailMatches(frame, activeProduct_)) {
                if (readQuantity(frame, enlarge_) == 1) {
                    if (const auto amt = readIngredientAmounts(frame, enlarge_)) {
                        if (amt->required != currentUnitCost_)
                            return recipeErr(activeProduct_);
                        if (amt->owned < amt->required) {
                            ++produceStep_;
                            beginNextProduct();
                            break;
                        }
                        if (options.useMax) {
                            phase_ = Phase::tapMax;
                            break;
                        }
                        enlarge_ = false;
                        phase_ = Phase::verifyBatch;
                        deadline_ = now + 3000;
                        break;
                    }
                }
                enlarge_ = !enlarge_;
            }
            if (now >= deadline_)
                return recipeErr(activeProduct_);
            return wait(150, {}, L"核对原料库存");

        case Phase::tapMax:
            enlarge_ = false;
            phase_ = Phase::verifyBatch;
            deadline_ = now + 3000;
            return tap(kQuantityMaxPt, 300, L"设置最大生产数量");

        case Phase::verifyBatch:
            if (inMill(frame) && detailMatches(frame, activeProduct_)) {
                if (batchMatches(frame, currentUnitCost_, options.useMax, enlarge_)) {
                    const auto q = readQueue(frame, enlarge_);
                    if (q && countIdle(*q) == freeSlots_) {
                        expectedIdleExact_ = freeSlots_ - 1;
                        enlarge_ = false;
                        phase_ = Phase::waitStart;
                        deadline_ = now + 5000;
                        return tap(kStartButtonPt, 150, L"开始磨坊生产");
                    }
                }
                enlarge_ = !enlarge_;
            }
            if (now >= deadline_)
                return recipeErr(activeProduct_);
            return wait(150, {}, L"核对磨坊生产批次");

        case Phase::waitStart:
            if (inMill(frame)) {
                const auto q = readQueue(frame, enlarge_);
                if (q && countIdle(*q) == expectedIdleExact_) {
                    const int startedIdx = (productOffset_ + produceStep_) % static_cast<int>(keys.size());
                    productOffset_ = (startedIdx + 1) % static_cast<int>(keys.size());
                    --freeSlots_;
                    ++roundStarted_;
                    ++totalStarted_;
                    produceStep_ = 0;
                    beginNextProduct();
                    break;
                }
                enlarge_ = !q && !enlarge_;
            }
            if (now >= deadline_)
                return {Status::failed, {}, 0, L"磨坊操作未确认，请检查游戏画面和生产队列。"};
            return wait(150, {}, L"确认磨坊排产");

        case Phase::postCollectWait:
            if (inMill(frame)) {
                const auto q = readQueue(frame, enlarge_);
                if (q && (expectedIdleMin_ < 0 || countIdle(*q) > expectedIdleMin_)) {
                    const int rIdx = firstReady(*q);
                    if (rIdx >= 0) {
                        expectedIdleMin_ = countIdle(*q);
                        enlarge_ = false;
                        deadline_ = now + 5000;
                        const Point slotPt{static_cast<int>(std::lround(0.132 * kW)),
                                           static_cast<int>(std::lround(kQueueCenters[rIdx] * kH))};
                        return tap(slotPt, 150, L"领取磨坊成品");
                    }
                    afterQueue_ = *q;
                    const bool allIdle = countIdle(afterQueue_) == 4;
                    const bool sameQueue = initialQueueValid_ && (initialQueue_ == afterQueue_);
                    if (!options.loop || keys.empty() || (!roundStarted_ && sameQueue && allIdle)) {
                        phase_ = Phase::exitMill;
                        break;
                    }
                    const bool madeProgress = roundStarted_ > 0 || !sameQueue;
                    if (options.loopIntervalSec > 0) {
                        roundWaitUntil_ = now + static_cast<std::uint64_t>(options.loopIntervalSec) * 1000ull;
                        phase_ = Phase::waitNextRound;
                        return wait(250, {}, L"等待下一轮磨坊生产");
                    }
                    if (madeProgress && countIdle(afterQueue_) > 0) {
                        beginRound();
                        break;
                    }
                    roundWaitUntil_ = 0;
                    deadline_ = now + 6ull * 3600ull * 1000ull;
                    phase_ = Phase::waitNextRound;
                    return wait(3000, {}, L"等待磨坊队列空位");
                }
                enlarge_ = !q && !enlarge_;
            }
            if (now >= deadline_)
                return {Status::failed, {}, 0, L"磨坊操作未确认，请检查游戏画面和生产队列。"};
            return wait(150, {}, L"确认磨坊队列");

        case Phase::waitNextRound:
            if (roundWaitUntil_ > 0) {
                if (now >= roundWaitUntil_) {
                    beginRound();
                    break;
                }
                return wait(static_cast<unsigned>(std::min<std::uint64_t>(1000, roundWaitUntil_ - now)), {},
                            L"等待下一轮磨坊生产");
            }
            if (!inMill(frame) || now >= deadline_) {
                beginRound();
                break;
            }
            if (const auto q = readQueue(frame, false)) {
                if (firstReady(*q) >= 0 || *q != afterQueue_) {
                    beginRound();
                    break;
                }
            } else {
                beginRound();
                break;
            }
            return wait(3000, {}, L"等待磨坊队列空位");

        case Phase::exitMill:
            phase_ = Phase::exitEnsureBuildings;
            nav.reset();
            return wait(1000, Action::key(0x1b), L"离开磨坊");

        case Phase::exitEnsureBuildings: {
            auto t = nav.go(frame, Page::buildings, now);
            if (t.status != Status::done)
                return t;
            nav.reset();
            phase_ = Phase::leaveMain;
            break;
        }

        case Phase::leaveMain: {
            auto t = nav.go(frame, Page::main, now);
            if (t.status != Status::done)
                return t;
            phase_ = Phase::done;
            statusBuf_ = L"磨坊生产完成（已排产 " + std::to_wstring(totalStarted_) + L" 批）";
            return {Status::done, {}, 0, statusBuf_.c_str()};
        }

        case Phase::done:
            return {Status::done, {}, 0, statusBuf_.c_str()};

        default:
            return {Status::done, {}, 0, L"磨坊生产完成"};
        }
    next_iter:;
    }
}

} // namespace lite::daily
