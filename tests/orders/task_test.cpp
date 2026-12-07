#include "orders/task.h"
#include "orders/screen.h"
#include "daily/frame.h"
#include "native_png.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
using namespace lite;
using namespace lite::orders;
using namespace lite::daily;
namespace fs = std::filesystem;
using Kind = Action::Kind;
void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
bool withinPixels(int a, int b, int delta = 8) {
    return std::abs(a - b) <= delta;
}
struct Patch {
    int x, y, w, h;
    std::vector<std::uint32_t> data;
    Patch(const fs::path& file, int x, int y, int w, int h)
        : x(x), y(y), w(w), h(h), data(static_cast<std::size_t>(w) * h) {
        NativePng image;
        check(image.read(file, data.data(), w, h), "cannot decode upstream order fixture");
    }
    void paint(std::vector<std::uint32_t>& screen) const {
        for (int row = 0; row < h; ++row)
            std::copy_n(data.data() + row * w, w, screen.data() + (row + y) * 1920 + x);
    }
};
struct Art {
    Patch ready, workshop, choice, material;
    explicit Art(const fs::path& dir)
        : ready(dir / "ready_cards.jpg", 625, 430, 625, 485),
          workshop(dir / "ja_furnace.jpg", 60, 149, 1665, 804),
          choice(dir / "ja_material_choice.jpg", 300, 246, 1310, 564),
          material(dir / "ja_wood_detail.jpg", 365, 321, 1150, 423) {}
};
class Board : public Frame, public Reader {
  public:
    const Art& art;
    std::vector<std::uint32_t> pixels_ = std::vector<std::uint32_t>(1920 * 1080);
    bool card = true, pending{}, onBoard = true;
    int pendingHits{};
    explicit Board(const Art& art) : art(art) { redrawBoard(); }
    void redrawBoard() {
        std::fill(pixels_.begin(), pixels_.end(), 0);
        if (card)
            art.ready.paint(pixels_);
        pixels_[100 * 1920 + 1200] = card;
    }
    Reader& pixels() override { return *this; }
    Image read(Rect r) override {
        if (r.x < 0 || r.y < 0 || r.w <= 0 || r.h <= 0 || r.x + r.w > 1920 || r.y + r.h > 1080)
            return {};
        return {pixels_.data() + r.y * 1920 + r.x, 1920, r};
    }
    bool loading() override { return false; }
    std::optional<Rect> geometry(const char*) override { return {}; }
    std::optional<Rect> find(const char* feature, Rect, Filter, double) override {
        if (onBoard && std::string_view(feature) == "home_order_sell")
            return Rect{1560, 120, 80, 30};
        return {};
    }
    static TextHit word(std::wstring s, int x, int y) { return {std::move(s), .99, {x - 8, y - 5, 16, 10}}; }
    std::vector<TextHit> ocr(Rect area) override {
        if (pending) {
            ++pendingHits;
            throw OcrPending{};
        }
        if (withinPixels(area.x, 1060))
            return {word(card ? L"1/15" : L"0/15", 1200, 100)};
        if (withinPixels(area.x, 620) && card)
            return {word(L"普通", 787, 592), word(L"订单", 781, 628), word(L"40/40", 795, 771)};
        return {};
    }
};
enum class Case { normalsOff, confirmed, paused, changed, unchanged, rejected, lostReceipt, cancelOcr };
void driveBoard(const Art& art, Case scenario) {
    Board frame(art);
    Navigation nav;
    Task task;
    int clicks = 0, scrolls = 0, afterClick = 0;
    bool pendingOnce = true;
    std::uint64_t now = 200;
    for (unsigned tick = 0; tick < 4500; ++tick) {
        if (clicks && afterClick++ == 6 && (scenario == Case::confirmed || scenario == Case::paused)) {
            frame.card = false;
            frame.redrawBoard();
        }
        frame.pending = pendingOnce;
        Tick t;
        try {
            t = task.step(frame, nav, scenario != Case::normalsOff, now);
        } catch (const OcrPending&) {
            pendingOnce = false;
            if (scenario == Case::cancelOcr) {
                task.cancel();
                check(!clicks && frame.pendingHits == 1, "cancellation let pending OCR issue an action");
                return;
            }
            continue;
        }
        if (t.status != Status::running) {
            const bool expectFail =
                scenario == Case::unchanged || scenario == Case::rejected || scenario == Case::lostReceipt;
            check((t.status == Status::failed) == expectFail, "wrong board terminal status");
            const int expected = scenario == Case::normalsOff || scenario == Case::changed ? 0 : 1;
            check(clicks == expected && scrolls && frame.pendingHits == 1,
                  "wrong number of irreversible clicks, scrolls or pending reads");
            if (!expectFail && expected == 1)
                check(std::wstring(t.detail).find(L"已提交 1 单") != std::wstring::npos,
                      "confirmation not reflected in task summary");
            return;
        }
        if (t.action.kind == Kind::scroll) {
            ++scrolls;
            task.acknowledge(true);
            if (scenario == Case::changed && scrolls == 1) {
                task.suspend();
                frame.card = false;
                frame.redrawBoard();
            }
        } else if (t.action.kind == Kind::click) {
            check(withinPixels(t.action.position.x, 795) && withinPixels(t.action.position.y, 858),
                  "wrong order button");
            ++clicks;
            check(clicks == 1, "duplicate submission while waiting for the game");
            if (scenario == Case::lostReceipt)
                task.suspend();
            task.acknowledge(scenario != Case::rejected);
            if (scenario == Case::paused)
                task.suspend();
        } else
            check(t.action.kind == Kind::none, "unexpected board action");
        now += std::clamp(t.nextMs, 1u, 250u);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    throw std::runtime_error("board task failed to make progress");
}

class Bench : public Board {
  public:
    enum class Page { recipe, selector, detail };
    Page page = Page::recipe;
    int quantity = 1, stock = 300, confirmClicks{}, selectorConfirms{}, magnifiers{}, closeSelectors{},
        collectClicks{};
    int queueDone{}, queueTotal{}, queueLeft = 38, pendingQuantity{}, staleFrames{};
    int maxQuantity = 2, detailReads{};
    bool editing{}, invalidQueue{}, differentMaterial{}, needSelector{}, returnSelector{};
    bool swapWhenClosing{}, differentRecipe{}, mergedDigits{};
    std::wstring unitCostText, previewCostText, finalCostText;
    std::wstring item = L"wood";
    explicit Bench(const Art& art) : Board(art) {
        onBoard = false;
        draw();
    }
    void draw() {
        std::fill(pixels_.begin(), pixels_.end(), 0);
        if (page == Page::recipe) {
            art.workshop.paint(pixels_);
            // Use one synthetic recipe socket with recorded layout and complete OCR.
            // Keep all four empty-socket probes neutral except for the actual socket.
            for (int y = 345; y < 550; ++y)
                for (int x = 1230; x < 1684; ++x)
                    pixels_[y * 1920 + x] = 0xffdddddd;
            if (mergedDigits)
                for (int y = 392; y < 412; ++y)
                    for (int x = 1270; x < 1325; ++x)
                        pixels_[y * 1920 + x] = 0xff444444;
            pixels_[400 * 1920 + 1300] = quantity * 32 + staleFrames + detailReads * 7;
            pixels_[835 * 1920 + 1450] = quantity;
            pixels_[215 * 1920 + 1320] = differentRecipe;
            pixels_[595 * 1920 + 330] = queueTotal * 100 + queueDone + invalidQueue;
        } else if (page == Page::selector)
            art.choice.paint(pixels_);
        else
            art.material.paint(pixels_);
    }
    std::vector<TextHit> ocr(Rect r) override {
        if (page == Page::recipe) {
            if (withinPixels(r.x, 84))
                return {word(L"furnace", 160, 175)};
            if (withinPixels(r.x, 1261) && withinPixels(r.y, 200))
                return {word(differentRecipe ? L"other" : L"ingot", 1320, 215)};
            if (withinPixels(r.x, 1402))
                return {word(std::to_wstring(quantity), 1460, 825)};
            if (withinPixels(r.x, 1235)) {
                if (mergedDigits) {
                    const std::wstring& s = quantity == 1 ? unitCostText
                                            : (detailReads ? finalCostText : previewCostText);
                    return {word(s, 1298, 403)};
                }
                return {word(L"3.7K/" + std::to_wstring(staleFrames ? 1 : quantity), 1298, 403)};
            }
            if (withinPixels(r.x, 286)) {
                if (invalidQueue)
                    return {word(L"空闲中", 330, 670)};
                if (queueTotal)
                    return {word(std::to_wstring(queueDone) + L"/" + std::to_wstring(queueTotal), 330, 583)};
                return {word(L"空闲中", 330, 583)};
            }
        } else if (page == Page::detail) {
            if (withinPixels(r.x, 814)) {
                ++detailReads;
                return {word(differentMaterial ? L"other" : item, 900, 380)};
            }
            if (withinPixels(r.x, 388))
                return {word(std::to_wstring(stock), 450, 367)};
        }
        return {};
    }
    void act(const Action& a) {
        if (a.kind == Kind::none)
            return;
        if (a.kind == Kind::key) {
            check(page == Page::recipe && editing, "key outside quantity editor");
            if (a.value == 13) {
                quantity = std::min(maxQuantity, pendingQuantity);
                staleFrames = 5;
                editing = false;
                draw();
            } else {
                check(a.value >= '0' && a.value <= '9', "non-numeric quantity key");
                pendingQuantity = pendingQuantity * 10 + a.value - '0';
            }
            return;
        }
        check(a.kind == Kind::click, "unexpected workshop action");
        const auto p = a.position;
        if (page == Page::detail && withinPixels(p.x, 1580) && withinPixels(p.y, 352)) {
            page = returnSelector ? Page::selector : Page::recipe;
            draw();
            return;
        }
        if (page == Page::selector) {
            if (withinPixels(p.x, 795, 20) && withinPixels(p.y, 534, 15)) {
                ++magnifiers;
                page = Page::detail;
                draw();
                return;
            }
            if (withinPixels(p.x, 1578) && withinPixels(p.y, 285)) {
                ++closeSelectors;
                differentRecipe = swapWhenClosing;
                page = Page::recipe;
                returnSelector = false;
                draw();
                return;
            }
            ++selectorConfirms;
            throw std::runtime_error("selected a substitute instead of inspecting it");
        }
        check(page == Page::recipe, "input outside verified workshop");
        if (withinPixels(p.x, 1469) && withinPixels(p.y, 832)) {
            editing = true;
            pendingQuantity = 0;
            return;
        }
        if (withinPixels(p.x, 1277) && withinPixels(p.y, 832)) {
            quantity = 1;
            draw();
            return;
        }
        if (withinPixels(p.x, 1298) && withinPixels(p.y, 361)) {
            returnSelector = needSelector;
            page = needSelector ? Page::selector : Page::detail;
            draw();
            return;
        }
        if (withinPixels(p.x, 1574) && withinPixels(p.y, 906)) {
            ++confirmClicks;
            queueTotal = quantity;
            queueDone = 0;
            draw();
            return;
        }
        if (withinPixels(p.x, 253) && withinPixels(p.y, 597)) {
            ++collectClicks;
            queueDone = 0;
            queueTotal = queueLeft;
            draw();
            return;
        }
        throw std::runtime_error("unexpected workshop click");
    }
};
enum class Production { cap, substitute, shortage, busy, unreadable, partial, changedWorkshop };
void driveWorkshop(const Art& art, Production scenario) {
    Bench f(art);
    Navigation nav;
    Channel channel(0);
    f.needSelector = true;
    f.swapWhenClosing = scenario == Production::changedWorkshop;
    if (scenario == Production::busy)
        f.queueTotal = 5;
    if (scenario == Production::unreadable)
        f.invalidQueue = true;
    if (scenario == Production::substitute)
        f.differentMaterial = true;
    if (scenario == Production::shortage)
        f.stock = 2;
    if (scenario == Production::partial) {
        f.queueDone = 11;
        f.queueTotal = 50;
    }
    f.draw();
    int actual{}, credited{}, remaining{};
    std::thread worker([&] {
        Screen screen(channel);
        try {
            if (!screen.inWorkshop({L"ingot", L"furnace", -1}))
                throw ReadError{L"fixture workshop"};
            if (scenario == Production::partial) {
                auto values = screen.collect({583, 10, 50});
                credited = values.first;
                remaining = values.second;
            } else
                actual = screen.startBatch(3, {{L"wood", 1}});
            channel.finish(Status::done, L"ok");
        } catch (const ReadError& e) {
            channel.finish(Status::failed, e.message);
        } catch (const Unconfirmed& e) {
            channel.finish(Status::failed, e.message);
        } catch (const Stopped&) {
        }
    });
    struct Cleanup {
        Channel& channel;
        std::thread& worker;
        ~Cleanup() {
            channel.stop();
            worker.join();
        }
    } cleanup{channel, worker};
    std::uint64_t now = 0;
    for (int i = 0; i < 2500; ++i) {
        const auto result = channel.advance(f, nav, now);
        if (result.status != Status::running) {
            const bool expected = scenario == Production::cap || scenario == Production::partial;
            check((result.status == Status::done) == expected, "wrong workshop result");
            if (scenario == Production::cap)
                check(actual == 2 && f.confirmClicks == 1 && f.magnifiers == 1 && f.closeSelectors == 1 &&
                          !f.selectorConfirms,
                      "capped/distinct recipe was not correctly confirmed");
            else if (scenario == Production::partial)
                check(credited == 12 && remaining == 38 && f.collectClicks == 1,
                      "partial credit did not follow the denominator");
            else
                check(!f.confirmClicks,
                      "started production without exact stock, correct names and an empty queue");
            return;
        }
        f.act(result.action);
        if (result.action.kind != Kind::none)
            channel.acknowledge(true);
        if (f.staleFrames && --f.staleFrames == 0)
            f.draw();
        now += std::clamp(result.nextMs, 1u, 250u);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    throw std::runtime_error("workshop driver failed to make progress");
}
void driveMergedWorkshop(const Art& art, int stock, int maxQuantity, Quantity requested, int unitCost,
                         std::wstring unitWord, std::wstring previewWord, std::wstring finalWord,
                         std::optional<int> expectedActual) {
    Bench f(art);
    Navigation nav;
    Channel channel(0);
    f.stock = stock;
    f.maxQuantity = maxQuantity;
    f.mergedDigits = true;
    f.unitCostText = std::move(unitWord);
    f.previewCostText = std::move(previewWord);
    f.finalCostText = std::move(finalWord);
    f.draw();
    int actual{};
    std::thread worker([&] {
        Screen screen(channel);
        try {
            if (!screen.inWorkshop({L"ingot", L"furnace", -1}))
                throw ReadError{L"fixture workshop"};
            actual = screen.startBatch(requested, {{L"wood", unitCost}});
            channel.finish(Status::done, L"ok");
        } catch (const ReadError& e) {
            channel.finish(Status::failed, e.message);
        } catch (const Unconfirmed& e) {
            channel.finish(Status::failed, e.message);
        } catch (const Stopped&) {
        }
    });
    struct Cleanup {
        Channel& channel;
        std::thread& worker;
        ~Cleanup() {
            channel.stop();
            worker.join();
        }
    } cleanup{channel, worker};
    std::uint64_t now = 0;
    for (int i = 0; i < 2500; ++i) {
        const auto result = channel.advance(f, nav, now);
        if (result.status != Status::running) {
            check((result.status == Status::done) == expectedActual.has_value(), "wrong merged workshop result");
            if (expectedActual)
                check(actual == *expectedActual && f.confirmClicks == 1,
                      "capped merged-digit batch did not confirm expected quantity");
            else
                check(!f.confirmClicks, "matching suffix alone authorized production");
            return;
        }
        f.act(result.action);
        if (result.action.kind != Kind::none)
            channel.acknowledge(true);
        if (f.staleFrames && --f.staleFrames == 0)
            f.draw();
        now += std::clamp(result.nextMs, 1u, 250u);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    throw std::runtime_error("merged workshop driver failed to make progress");
}
} // namespace
int main(int argc, char** argv) {
    try {
        Art art(argc > 1 ? fs::path(argv[1]) : fs::path("tests/orders/fixtures"));
        for (auto c : {Case::normalsOff, Case::confirmed, Case::paused, Case::changed, Case::unchanged,
                       Case::rejected, Case::lostReceipt, Case::cancelOcr})
            driveBoard(art, c);
        {
            Board frame(art);
            Navigation nav;
            Task expired;
            expired.step(frame, nav, true, 500);
            const auto limit = expired.step(frame, nav, true, 86400500);
            check(limit.status == Status::failed && limit.action.kind == Kind::none,
                  "24-hour active-time limit did not stop before the next action");
        }
        for (auto p : {Production::cap, Production::substitute, Production::shortage, Production::busy,
                       Production::unreadable, Production::partial, Production::changedWorkshop})
            driveWorkshop(art, p);
        driveMergedWorkshop(art, 2000, 6, 7, 213, L"2000213", L"20001278", L"20001278", 6);
        driveMergedWorkshop(art, 678, 2, 2, 3, L"67813", L"6786", L"6786", std::nullopt);
        driveMergedWorkshop(art, 678, 2, 2, 3, L"6783", L"67816", L"6786", std::nullopt);
        driveMergedWorkshop(art, 678, 2, 2, 3, L"6783", L"6786", L"6796", std::nullopt);
        std::puts("Real order UI driver verified delivery, paused acknowledgements, exact recipe/stock, "
                  "selector cancellation, capped previews and partial collection.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Orders: %s\n", e.what());
        return 1;
    }
    return 0;
}
