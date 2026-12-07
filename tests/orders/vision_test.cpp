#include "orders/observation.h"
#include "orders/names.h"
#include "orders/image.h"
#include "collection/ocr_freshness.h"
#include "daily/frame.h"
#include "native_png.h"
#include "local_files.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <thread>

namespace {
using namespace lite;
using namespace lite::orders;
namespace fs = std::filesystem;

void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}
struct Shot {
    fs::path folder;
    NativePng decoder;
    std::vector<std::uint32_t> rgb = std::vector<std::uint32_t>(1920 * 1080);
    explicit Shot(fs::path path) : folder(std::move(path)) {}
    void clear() { std::fill(rgb.begin(), rgb.end(), 0); }
    void paste(const wchar_t* name, Rect area) {
        std::vector<std::uint32_t> patch(std::size_t(area.w) * area.h);
        check(decoder.read(folder / name, patch.data(), area.w, area.h), "recorded fixture could not be decoded");
        for (int y = 0; y < area.h; ++y)
            std::copy_n(patch.data() + y * area.w, area.w, rgb.data() + (area.y + y) * 1920 + area.x);
    }
    Image full() const { return {rgb.data(), 1920, {0, 0, 1920, 1080}}; }
};
struct LabelFrame final : daily::Frame, Reader {
    Shot& shot;
    std::vector<daily::TextHit> labels;
    unsigned reads{};
    explicit LabelFrame(Shot& img) : shot(img) {}
    Reader& pixels() override { return *this; }
    Image read(Rect r) override {
        if (r.x < 0 || r.y < 0 || r.x + r.w > 1920 || r.y + r.h > 1080 || !r.w || !r.h)
            return {};
        return {shot.rgb.data() + r.y * 1920 + r.x, 1920, r};
    }
    std::optional<Rect> find(const char*, Rect, daily::Filter, double) override { return {}; }
    bool loading() override { return false; }
    std::vector<daily::TextHit> ocr(Rect box) override {
        ++reads;
        std::vector<daily::TextHit> hits;
        for (const auto& l : labels) {
            const auto p = daily::center(l.box);
            if (p.x >= box.x && p.x < box.x + box.w && p.y >= box.y && p.y < box.y + box.h)
                hits.push_back(l);
        }
        return hits;
    }
    void label(const wchar_t* s, double x, double y, double confidence = .96) {
        labels.push_back({s,
                          confidence,
                          {static_cast<int>(std::nearbyint(x * 1920)) - 1,
                           static_cast<int>(std::nearbyint(y * 1080)) - 1, 2, 2}});
    }
};
void textRules() {
    check(names::clean(L"　５／３０ \t") == L"5/30", "full-width order count");
    check(names::item(L"風銅インゴット") == L"风铜インゴット" && names::item(L"溶鉱炉") == L"溶鉱炉" &&
              names::item(L"軟らかい木") == L"软らかい木" && names::item(L"乾坤乾燥") == L"乾坤干燥" &&
              names::item(L"𠗣") == L"㓆",
          "OpenCC character and longest-phrase behavior");
    check(names::tier(L"初級") == Tier::normal && names::tier(L"interMEDIATE") == Tier::intermediate &&
              names::tier(L"상급") == Tier::advanced && names::tier(L"Avanzada") == Tier::advanced &&
              !names::tier(L"advancedbonus"),
          "six-locale literal badge guards");
    check(names::idle(L"대기 중") && names::idle(L"비어있음") && names::idle(L"Inactiva") && names::idle(L"空閒") &&
              !names::idle(L"Idle12") && !names::idle(L"I d l e") && !names::idle(L"空 闲"),
          "idle slot label set");
    check(names::building(L"♧家園—熔爐") == L"熔炉" && names::building(L"ホーム・溶鉱炉") == L"溶鉱炉" &&
              names::building(L"HOMESTEAD:Mill") == L"Mill" && names::building(L"Granja-Taller") == L"Taller" &&
              names::building(L"Homeward Mill").empty(),
          "source route capture");
    check(names::external(L"캐릭터드롭") && names::external(L"キャベッコのドロップ") &&
              names::external(L"野外採集") && names::external(L"WILDdrop") && names::external(L"Botín"),
          "external source in any locale");
    const auto ratio = names::ratio(L"１０．１Ｋ／３");
    check(ratio && ratio->stock == L"10.1K" && ratio->total == 3 && !names::ratio(L"1/0") &&
              !names::ratio(L"2/3other") && !names::integer(L"9999999999999") &&
              names::orderedCount(L"注文4/6") == 4 && !names::orderedCount(L"7/4") &&
              names::trailingStock(L"所持数25,449") == 25449 && !names::trailingStock(L"所持数2.8"),
          "verified counters and exact stock");
}
void cardGates(Shot& shot) {
    shot.clear();
    shot.paste(L"ready_cards.jpg", {625, 430, 625, 485});
    LabelFrame f(shot);
    Observation obs(f);
    f.label(L"普通", .410, .548);
    f.label(L"本质之砂大批收购", .407, .581);
    f.label(L"MOYT", .409, .598);
    f.label(L"40/40", .414, .714);
    f.label(L"普通", .566, .548);
    f.label(L"遗落旧蜕大批收购", .565, .581);
    f.label(L"1/40", .570, .714);
    f.label(L"99/2", .727, .714, .5);
    auto cards = obs.cards(3);
    check(cards.size() == 2 && cards[0].title == L"本质之砂大批收购" && cards[0].ready &&
              cards[1].title == L"遗落旧蜕大批收购" && !cards[1].ready && cards[0].step == 3,
          "card amount, own yellow button or .55 confidence");
    shot.clear();
    shot.paste(L"tier_badges.png", {747, 307, 993, 35});
    f.labels.clear();
    for (double x : {.414, .570, .727, .885}) {
        f.label(L"５／３０", x, .463);
        f.label(L"納品", x + .022, .333);
        f.label(L"素材の", x - .017, .331);
    }
    cards = obs.cards(0);
    constexpr Tier expected[]{Tier::intermediate, Tier::normal, Tier::advanced, Tier::intermediate};
    check(cards.size() == 4, "four recorded tier badges");
    for (std::size_t i = 0; i < cards.size(); ++i)
        check(cards[i].tier == expected[i] && cards[i].title == L"素材の纳品" && !cards[i].ready,
              "tier hue or spatial order");
    f.label(L"上級", .565, .299);
    cards = obs.cards(0);
    check(cards.size() == 3 && cards[1].column == 2, "conflicting text and hue accepted");
    shot.clear();
    f.labels.clear();
    f.label(L"空闲中", .17, .65);
    check(!obs.queue(), "unverified first queue slot treated as empty");
    WordCache cache;
    Observation cached(f, &cache);
    f.labels.clear();
    f.label(L"０４／５", .64, .10);
    const auto before = f.reads;
    check(cached.boardCount() == 4 && cached.boardCount() == 4 && f.reads == before + 1,
          "word cache did not reuse stable pixels");
    shot.rgb[108 * 1920 + 1200] ^= 0x000001;
    f.labels.clear();
    f.label(L"3/5", .64, .10);
    check(cached.boardCount() == 3 && f.reads == before + 2, "changed pixels reused a prior count");
}
void scrollSignatures(Shot& img) {
    for (int y = 0; y < 1080; ++y)
        for (int x = 0; x < 1920; ++x)
            img.rgb[y * 1920 + x] =
                ((x * 137 + y * 19) & 255u) << 16 | ((x * 11 + y * 151) & 255u) << 8 | ((x * 37 + y * 67) & 255u);
    LabelFrame frame(img);
    Observation view(frame);
    auto hash = [](const Signature& v) {
        std::uint64_t result = 0xcbf29ce484222325ull;
        for (auto c : v) {
            result ^= c;
            result *= 0x100000001b3ull;
        }
        return result;
    };
    // cv2.resize(..., (180,80), INTER_AREA) and ((145,72), INTER_LINEAR)
    // on the same board/scroll rectangles in the reference 1920x1080 image.
    check(hash(view.signature(ScanArea::board)) == 0x035640ae6d3e5832ull &&
              hash(view.signature(ScanArea::sources)) == 0xa746142f078c8604ull,
          "scroll signature drift");
}
void sources(Shot& img) {
    img.clear();
    img.paste(L"furnace_sources.png", {790, 550, 690, 130});
    LabelFrame f(img);
    Observation obs(f);
    auto rows = obs.sources();
    check(rows.size() == 2 && rows.front().y == 591 && rows.back().y == 642 && rows.front().enabled &&
              !rows.back().enabled,
          "recorded source arrow versus padlock");
    f.label(L"家园-熔炉", .55, rows.front().y / 1080.);
    f.label(L"家園—熔炼鋪", .55, rows.back().y / 1080.);
    rows = obs.sources();
    check(rows[0].building == L"熔炉" && rows[1].building == L"熔炼铺", "unlocked/locked building names");
    img.clear();
    img.paste(L"hide_sources.png", {790, 520, 690, 135});
    f.labels.clear();
    rows = obs.sources();
    check(rows.size() == 2, "recorded hide acquisition pills");
    f.label(L"家园-投食点", .55, rows.front().y / 1080.);
    f.label(L"铁羽鹰掉落", .55, rows.back().y / 1080.);
    rows = obs.sources();
    check(rows[1].external && !rows[0].external, "external acquisition below home building");
}
void missingSlashIngredients(Shot& img) {
    struct Case {
        struct Hit {
            const wchar_t* text;
            double x, y;
        };
        std::vector<Hit> words;
        int owned, cost;
    };
    const Case cases[]{
        {{{L"678213", 1297.5 / 1920., 401.5 / 1080.}}, 678, 213},
        {{{L"１３", .688, .372}, {L"6,782", .665, .372}}, 6782, 13},
        {{{L"03", .676, .372}}, 0, 3},
        {{{L"1.2K", .665, .372}, {L"／", .676, .372}, {L"3", .688, .372}}, 1234, 3},
    };
    img.clear();
    img.paste(L"ja_furnace.jpg", {60, 149, 1665, 804});
    for (const auto& c : cases) {
        LabelFrame f(img);
        f.label(L"3.4K/1", .703, .469);
        for (const auto& w : c.words)
            f.label(w.text, w.x, w.y);
        f.label(L"99", .84, .49); // empty fourth socket ignored
        Observation obs(f);
        const auto parts = obs.ingredients();
        check(parts && parts->size() == 2 && (*parts)[0].unitCost(c.owned) == c.cost &&
                  (*parts)[1].unitCost(3400) == 1,
              "recovered missing slash or split ingredient boxes");
    }
    for (const wchar_t* bad : {L"679213", L"678", L"6780", L"67803", L"6781000"}) {
        Ingredient part{{0, 0}, std::nullopt, {}, bad};
        bool threw = false;
        try {
            part.unitCost(678);
        } catch (const ReadError&) {
            threw = true;
        }
        check(threw, "rejected ambiguous or zero merged ingredient cost");
    }
    check(Ingredient{{0, 0}, std::nullopt, {}, L"678999"}.unitCost(678) == 999,
          "accepted maximum 3-digit merged ingredient cost");
    {
        LabelFrame f(img);
        f.label(L"3.4K/1", .703, .469);
        f.label(L"678213", .676, .480); // far from occupied first socket
        Observation obs(f);
        check(!obs.ingredients(), "occupied socket cannot borrow distant digits");
    }
}
template <class F> auto ready(F&& reading) -> decltype(reading()) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(65);
    for (;;) {
        try {
            return reading();
        } catch (const daily::OcrPending&) {
            if (std::chrono::steady_clock::now() >= until)
                throw std::runtime_error("fresh OCR did not settle");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } catch (const daily::OcrUnavailable&) {
            throw std::runtime_error("verified OCR packages unavailable");
        }
    }
}
void freshness(Shot& shot, daily::NativeFrame& frame) {
    shot.clear();
    shot.paste(L"ja_board.jpg", {615, 77, 1245, 536});
    const Rect r{626, 158, 1120, 380};
    // A tiny change in the background intentionally leaves the bright pickup
    // glyphs untouched. Order quantities use the stricter request policy.
    bool reused = false;
    for (int attempt = 0; attempt < 3 && !reused; ++attempt) {
        check(!ready([&] { return frame.ocrExact(r); }).empty(),
              "expected Japanese text for cache validation");
        shot.rgb[(r.y + 2) * 1920 + r.x + 2] ^= 1;
        try {
            reused = !frame.ocr(r).empty();
        } catch (const daily::OcrPending
                     &) { /* If the process was preempted past the reuse window, take a new sample. */
        }
    }
    check(reused, "ordinary OCR should tolerate the unchanged text");
    bool requested = false;
    try {
        frame.ocrExact(r);
    } catch (const daily::OcrPending &) {
        requested = true;
    }
    check(requested, "an order quantity reused a different image");
    check(!ready([&] { return frame.ocrExact(r); }).empty(), "new exact request never completed");
}
template <class F> auto moving(Shot& img, Rect background, F&& reading) -> decltype(reading()) {
    unsigned tick = 0;
    return ready([&] {
        // Every poll is a different displayed frame. Pan bright and dark textured
        // bands, animate their shading and vary an isolated background pixel.
        ++tick;
        for (int y = 0; y < background.h; ++y)
            for (int x = 0; x < background.w; ++x) {
                const auto offset = (x + tick + y) % 30;
                const bool scenery = background.w > 100 && y > 5 && y + 5 < background.h;
                const auto l = scenery ? ((offset < 3 || offset == 13) ? 174u : 34u)
                                       : 12u + (std::abs(int((x + tick + y) % 94) - 47) / 2);
                img.rgb[(background.y + y) * 1920 + background.x + x] = l * 0x010101;
            }
        img.rgb[background.y * 1920 + background.x] = tick * 0x101u;
        return reading();
    });
}
template <class F> void requestInFlight(F&& reading) {
    try {
        reading();
        throw std::runtime_error("expected a newly queued recognition");
    } catch (const daily::OcrPending&) {
    }
}
void liveBoard(Shot& img, daily::NativeFrame& frame, GameOcr& ocr) {
    img.clear();
    img.paste(L"ja_board.jpg", {615, 77, 1245, 536});
    const Rect area = image::ocrRegion(.323, .145, .967, .856);
    const Rect background{650, 800, 1160, 35};
    const auto words = ready([&] { return frame.ocrExact(area); });
    std::vector<daily::TextHit> amounts;
    std::copy_if(words.begin(), words.end(), std::back_inserter(amounts),
                 [](const auto& line) { return names::ratio(line.text).has_value(); });
    std::sort(amounts.begin(), amounts.end(), [](const auto& a, const auto& b) { return a.box.x < b.box.x; });
    check(amounts.size() == 4, "recorded amounts for live board");
    const auto& from = amounts[2].box;
    const auto& to = amounts[0].box;
    const int w = std::max(from.w, to.w) + 10, h = std::max(from.h, to.h) + 8;
    const Point src{from.x + (from.w - w) / 2, from.y + (from.h - h) / 2};
    const Point dst{to.x + (to.w - w) / 2, to.y + (to.h - h) / 2};
    std::vector<std::uint32_t> firstRatio(std::size_t(w) * h);
    for (int y = 0; y < h; ++y)
        std::copy_n(img.rgb.data() + (dst.y + y) * 1920 + dst.x, w, firstRatio.data() + y * w);
    Observation obs(frame);
    auto verify = [&](int expected) {
        const auto cards = moving(img, background, [&] { return obs.cards(0); });
        const auto first =
            std::find_if(cards.begin(), cards.end(), [](const auto& card) { return card.column == 0; });
        check(cards.size() == (expected ? 4 : 3), "old card count was delivered on a changing image");
        check(expected ? first != cards.end() && first->total == expected : first == cards.end(),
              "old card amount was delivered on a changing image");
    };
    ocr.cancel();
    verify(200);
    ocr.cancel();
    requestInFlight([&] { return obs.cards(0); });
    // Change the first transaction amount while its old inference is running.
    // Copy the complete printed ratio from the third card of the same recording.
    auto change = [&](bool third) {
        for (int y = 0; y < h; ++y)
            std::copy_n(third ? img.rgb.data() + (src.y + y) * 1920 + src.x : firstRatio.data() + y * w, w,
                        img.rgb.data() + (dst.y + y) * 1920 + dst.x);
    };
    for (int i = 0; i < 20; ++i) {
        change(i % 2 == 0);
        requestInFlight([&] { return obs.cards(0); });
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }
    change(true);
    verify(300);
    for (int y = 0; y < h; ++y) {
        auto* row = img.rgb.data() + (dst.y + y) * 1920 + dst.x;
        std::fill_n(row, w, row[-1]);
    }
    verify(0);
    img.paste(L"ja_board.jpg", {615, 77, 1245, 536});
    verify(200);
}
void faintGlyphs() {
    using namespace collection::freshness;
    constexpr int w = 84, h = 32;
    std::vector<std::uint32_t> blank(w * h, 0x555555), glyph = blank, letter;
    for (int y = 6; y < 24; ++y)
        for (int x = 18; x < 30; ++x)
            if (x < 20 || x >= 28 || y < 8 || y >= 22 || y == 14 || y == 15)
                glyph[y * w + x] = 0x555455;
    letter = glyph;
    for (int y = 14; y < 16; ++y)
        for (int x = 20; x < 28; ++x)
            letter[y * w + x] = 0x555555;
    const Rect crop{100, 200, w, h};
    const auto view = [&](const auto& pixels) { return Image{pixels.data(), w, crop}; };
    const std::vector<OcrLine> known{{L"8", .96, {116, 204, 17, 23}}};
    check(compare(view(glyph), view(letter), known) == Match::changedInk,
          "a one-channel one-level change in a known digit escaped revalidation");
    auto strong = glyph;
    for (auto& pixel : strong)
        if (pixel == 0x555455)
            pixel = 0x551055;
    check(printedChanged(view(strong), view(glyph), known),
          "a recognized number that faded into its background kept its old confidence");
    check(compare(view(blank), view(glyph), {}) == Match::changedInk &&
              compare(view(glyph), view(blank), {}) == Match::changedInk,
          "a low-contrast notice appearing/disappearing in empty map space escaped revalidation");
}
void liveWorkshop(Shot& img, daily::NativeFrame& frame, GameOcr& ocr) {
    img.clear();
    img.paste(L"ja_furnace.jpg", {60, 149, 1665, 804});
    Observation obs(frame);
    ocr.cancel();
    requestInFlight([&] { return obs.ingredients(); });
    img.paste(L"ja_double_preview.jpg", {1225, 352, 490, 508});
    const auto parts = moving(img, {1650, 558, 18, 8}, [&] { return obs.ingredients(); });
    check(parts && parts->size() == 2 && (*parts)[0].cost == 6 && (*parts)[1].cost == 2,
          "an in-flight recipe supplied its previous input costs");
    check(moving(img, {1514, 810, 10, 5}, [&] { return obs.quantity(); }) == 2,
          "latest batch quantity on a changing preview");
    img.clear();
    img.paste(L"ja_ingot_detail.jpg", {365, 321, 1150, 423});
    const Rect stock = image::ocrRegion(.202, .329, .337, .359);
    ocr.cancel();
    requestInFlight([&] { return frame.ocrExact(stock); });
    img.paste(L"ja_wood_detail.jpg", {365, 321, 1150, 423});
    const auto updated =
        moving(img, {stock.x + stock.w - 7, stock.y + 1, 5, 3}, [&] { return obs.detailIdentity(); });
    check(updated && updated->second == 25449 && updated->first == L"软らかい木",
          "an in-flight inventory supplied an old item or exact stock");
}
void liveMapControls(Shot& img, daily::NativeFrame& frame, GameOcr& ocr) {
    constexpr int width = 456, height = 382;
    std::vector<std::uint32_t> panels(width * height);
    const auto fixture = img.folder.parent_path().parent_path() / L"map" / L"fixtures" / L"ocr-panels.png";
    check(img.decoder.read(fixture, panels.data(), width, height), "map caption fixture");
    unsigned tick = 0;
    auto paint = [&](Rect r, int first) {
        ++tick;
        for (int y = 0; y < r.h; ++y)
            for (int x = 0; x < r.w; ++x) {
                const auto base = panels[(first + y) * width + x];
                const bool stripe = (r.x + x + 2 * tick + (r.y + y) / 32) % 17 < 5;
                std::uint32_t out = 0;
                for (unsigned channel : {0u, 8u, 16u}) {
                    const unsigned value = (base >> channel) & 255;
                    const auto lit = value + 1 + tick % 7 + (value < 130 && stripe ? 3 : 0);
                    out |= std::min(255u, lit) << channel;
                }
                img.rgb[(r.y + y) * 1920 + r.x + x] = out;
            }
    };
    const Rect title{28, 9, 433, 76}, buttons{1447, 901, 456, 153};
    auto read = [&](Rect area, int source) {
        return ready([&] {
            paint(area, source);
            return frame.ocrExact(area);
        });
    };
    auto has = [](const auto& lines, const wchar_t* wanted) {
        return std::any_of(lines.begin(), lines.end(), [&](const auto& l) { return l.text == wanted; });
    };
    ocr.cancel();
    check(has(read(title, 0), L"冒险地图"), "moving light prevented the actual map title from being read");
    for (bool lock : {true, false}) {
        ocr.cancel();
        paint(buttons, lock ? 76 : 229);
        requestInFlight([&] { return frame.ocrExact(buttons); });
        auto result = read(buttons, lock ? 229 : 76);
        check(has(result, L"世界地图") && has(result, lock ? L"未解锁" : L"传送") &&
                  !has(result, lock ? L"传送" : L"未解锁"),
              "a map button offered its old lock or travel label");
    }
}
void japaneseBoard(Shot& img, Observation& obs) {
    img.clear();
    img.paste(L"ja_board.jpg", {615, 77, 1245, 536});
    check(ready([&] { return obs.boardCount(); }) == 4, "Japanese board count");
    const auto cards = ready([&] { return obs.cards(0); });
    check(cards.size() == 4, "real OCR missed one of four Japanese cards");
    for (std::size_t i = 0; i < cards.size(); ++i) {
        const auto &c = cards[i];
        const auto title = i < 2 ? L"ユースベリーの调达" : L"ムーンベリーの买取";
        if (c.title != title)
            throw std::runtime_error("Japanese card title: " + files::utf8(c.title));
        check(c.total == (i < 2 ? 200 : 300) && c.tier == Tier::normal && !c.ready,
              "Japanese board tiers or total");
    }
    auto sig = obs.signature(ScanArea::board);
    check(sig.size() == 180 * 80 * 3 && difference(sig, obs.signature(ScanArea::board)) == 0,
          "order board stillness");
    img.clear();
    check(difference(sig, obs.signature(ScanArea::board)) > 1.6, "order board movement ignored");
}
void japaneseDetails(Shot &img, Observation &obs) {
    struct Example {
        const wchar_t *file;
        const wchar_t *item;
        int count;
        bool external;
        bool scroll;
    };
    const Example samples[]{{L"ja_ingot_detail.jpg", L"风铜インゴット", 455, false, false},
                            {L"ja_hide_detail.jpg", L"ぼろぼろの獣の皮", 2829, true, false},
                            {L"ja_berry_detail.jpg", L"ユースベリー", 176, true, true},
                            {L"ja_wood_detail.jpg", L"软らかい木", 25449, true, false}};
    Signature priorSources, priorHeader;
    for (const auto& sample : samples) {
        img.clear();
        img.paste(sample.file, {365, 321, 1150, 423});
        check(obs.detail() && !obs.workshop() && !obs.choiceInfo(), "material panel appearance");
        check(obs.sourceScroll() == sample.scroll, "material source scroll track");
        auto source = obs.signature(ScanArea::sources), header = obs.signature(ScanArea::detailHeader);
        check(source.size() == 145 * 72 * 3 && difference(source, obs.signature(ScanArea::sources)) == 0 &&
                  !header.empty() && difference(header, obs.signature(ScanArea::detailHeader)) == 0,
              "unchanged source panel");
        if (!priorSources.empty())
            check(difference(source, priorSources) > .8, "different source panels considered identical");
        if (!priorHeader.empty())
            check(difference(header, priorHeader) > 1., "different inventories considered stable");
        priorSources = std::move(source);
        priorHeader = std::move(header);
        const auto value = ready([&] { return obs.detailIdentity(); });
        if (!value || value->first != sample.item || value->second != sample.count)
            throw std::runtime_error(
                "material identity: " +
                (value ? files::utf8(value->first) + "/" + std::to_string(value->second) : "unreadable"));
        const auto rows = ready([&] { return obs.sources(); });
        if (sample.external)
            check(std::any_of(rows.begin(), rows.end(), [](const auto& row) { return row.external; }),
                  "Japanese final material source not recognized");
        else
            check(std::count_if(rows.begin(), rows.end(),
                                [](const auto& row) { return row.enabled && row.building == L"溶鉱炉"; }) == 1,
                  "unlocked Japanese furnace source");
    }
}
void japaneseWorkshop(Shot& img, Observation& obs) {
    img.clear();
    img.paste(L"ja_material_choice.jpg", {300, 246, 1310, 564});
    const auto info = obs.choiceInfo();
    check(info && std::abs(info->x / 1920. - .414) < .003 && std::abs(info->y / 1080. - .494) < .003 &&
              !obs.workshop() && !obs.detail(),
          "selected material's unique magnifier");
    img.clear();
    img.paste(L"ja_furnace.jpg", {60, 149, 1665, 804});
    check(obs.workshop() && !obs.detail() && !obs.choiceInfo(), "furnace scene");
    const auto names = ready([&] { return obs.workshopNames(); });
    if (names.first != L"溶鉱炉" || names.second != L"风铜インゴット")
        throw std::runtime_error("workshop identity: " + files::utf8(names.first) + " / " +
                                 files::utf8(names.second));
    check(ready([&] { return obs.workshopStock(); }) == 455 && ready([&] { return obs.quantity(); }) == 1,
          "Japanese stock or workshop quantity");
    const auto parts = ready([&] { return obs.ingredients(); });
    check(parts && parts->size() == 2 && (*parts)[0].cost == 3 && (*parts)[1].cost == 1 &&
              (*parts)[0].displayedStock == L"10.1K" && (*parts)[1].displayedStock == L"3.4K",
          "real OCR furnace input costs and compact stock");
    const auto queue = ready([&] { return obs.queue(); });
    check(queue && queue->empty(), "confirmed empty Japanese queue");
    img.paste(L"ja_double_preview.jpg", {1225, 352, 490, 508});
    const auto twice = ready([&] { return obs.ingredients(); });
    check(ready([&] { return obs.quantity(); }) == 2 && twice && twice->size() == 2 && (*twice)[0].cost == 6 &&
              (*twice)[1].cost == 2,
          "Japanese third-frame updated batch preview");
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    try {
        Shot img(argv[1]);
        textRules();
        faintGlyphs();
        cardGates(img);
        scrollSignatures(img);
        sources(img);
        missingSlashIngredients(img);
        VisionModule vision;
        check(vision.load(), "verified daily visual component unavailable");
        GameOcr ocr;
        daily::NativeFrame frame(vision, ocr, CollectionLanguage::jaJP, img.full());
        WordCache cache;
        Observation obs(frame, &cache);
        int errors = 0;
        auto test = [&](const char* name, auto run) {
            try {
                run();
            } catch (const std::exception& e) {
                ++errors;
                std::fprintf(stderr, "%s: %s\n", name, e.what());
            }
        };
        test("board", [&] { japaneseBoard(img, obs); });
        test("details", [&] { japaneseDetails(img, obs); });
        test("workshop", [&] { japaneseWorkshop(img, obs); });
        test("freshness", [&] { freshness(img, frame); });
        test("live Japanese board", [&] { liveBoard(img, frame, ocr); });
        test("live Japanese transactions", [&] { liveWorkshop(img, frame, ocr); });
        test("live map controls", [&] {
            daily::NativeFrame map(vision, ocr, CollectionLanguage::zhCN, img.full());
            liveMapControls(img, map, ocr);
        });
        test("page marker", [&] {
            img.clear();
            check(!obs.board(), "empty frame matched home orders");
            img.paste(L"board-marker.png", {35, 897, 110, 109});
            check(obs.board(), "actual annotated home-order page not detected");
        });
        if (errors)
            return 1;
        std::puts("Recorded CN/JP order screens, material sources, actual OCR, queue guards and preview quantities "
                  "passed.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Order vision: %s\n", e.what());
        return 1;
    }
    return 0;
}
