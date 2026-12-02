#include "orders/workflow.h"
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite::orders;
void check(bool pass, const char* reason) {
    if (!pass)
        throw std::runtime_error(reason);
}
struct Listing {
    Card card;
    std::wstring item;
};
struct Making {
    std::wstring item;
    int done{}, total{};
};
class Town final : public Workshop {
  public:
    Stock stock;
    Recipes recipes;
    std::vector<Listing> listings;
    std::map<std::wstring, Making> queues;
    std::set<std::wstring> inaccessible, unreadable;
    std::map<std::wstring, Quantity> created;
    std::vector<std::wstring> submissions;
    std::size_t maxParallel{};
    int claims{}, partials{}, normalInspections{}, polls{}, cap = 1000;
    bool driftOnFirstClaim{}, failPost{};
    std::wstring currentBuilding, currentProduct, detailItem;
    void add(std::wstring item, int quantity, Tier tier, std::wstring title) {
        const int col = static_cast<int>(listings.size()) % 4;
        listings.push_back({{std::move(title), tier, col, quantity, false, {10 + col, 30}, {10 + col, 60}, 0},
                            std::move(item)});
    }
    const Listing& locate(const Card& c) const {
        auto it = std::find_if(listings.begin(), listings.end(),
                               [&](const auto& l) { return l.card.sameOrder(c); });
        check(it != listings.end(), "order missing");
        return *it;
    }
    Detail info(const std::wstring& item) {
        if (unreadable.count(item))
            throw ReadError{L"无法识别的材料"};
        const auto r = recipes.find(item);
        return {item, static_cast<int>(count(stock, item)),
                r == recipes.end() ? std::vector<std::wstring>{} : r->second.buildings};
    }
    void board() override {
        currentBuilding.clear();
        currentProduct.clear();
        detailItem.clear();
    }
    std::vector<Card> scan() override {
        board();
        std::vector<Card> result;
        for (const auto& l : listings) {
            auto c = l.card;
            c.ready = count(stock, l.item) >= c.total;
            result.push_back(c);
        }
        return result;
    }
    bool submit(const Card& card) override {
        auto it = std::find_if(listings.begin(), listings.end(),
                               [&](const auto& l) { return l.card.sameOrder(card); });
        if (it == listings.end() || count(stock, it->item) < card.total)
            return false;
        if (failPost)
            throw ReadError{L"无法确认订单交付"};
        stock[it->item] -= card.total;
        submissions.push_back(card.title);
        listings.erase(it);
        return true;
    }
    Detail openItem(const Card& card, int slot) override {
        if (slot < 0) {
            board();
            if (card.tier == Tier::normal)
                ++normalInspections;
            detailItem = locate(card).item;
        } else {
            check(!currentProduct.empty() && detailItem.empty(), "nested material opened outside workshop");
            detailItem = recipes.at(currentProduct).inputs.at(static_cast<std::size_t>(slot)).first;
        }
        return info(detailItem);
    }
    Detail inspectIngredient(const Ingredient& p) override {
        check(!currentProduct.empty() && detailItem.empty(), "inspected ingredient outside recipe");
        const auto& input = recipes.at(currentProduct).inputs.at(static_cast<std::size_t>(p.point.x));
        return info(input.first);
    }
    void closeDetail() override {
        check(!detailItem.empty(), "closed absent detail");
        detailItem.clear();
    }
    void enterBuilding(const std::wstring& item, const std::wstring& building) override {
        check(detailItem == item, "source from different item");
        if (inaccessible.count(building))
            throw ReadError{L"无法打开建筑"};
        currentProduct = item;
        currentBuilding = building;
        detailItem.clear();
    }
    void openRoute(const Route& route) override {
        board();
        for (const auto& hop : route.hops) {
            auto d = openItem(route.card, hop.slot);
            check(d.name == hop.item, "route selected wrong material");
            enterBuilding(hop.item, hop.building);
        }
    }
    void backToParent(const std::vector<Hop>& parent) override {
        board();
        if (!parent.empty()) {
            currentProduct = parent.back().item;
            currentBuilding = parent.back().building;
        }
    }
    std::vector<Ingredient> unitIngredients() override {
        check(!currentBuilding.empty() && detailItem.empty(), "read ingredients outside workshop");
        std::vector<Ingredient> out;
        for (const auto& input : recipes.at(currentProduct).inputs)
            out.push_back({{static_cast<int>(out.size()), 1}, input.second, L"2K"});
        return out;
    }
    bool inWorkshop(const Hop& hop) override {
        return currentBuilding == hop.building && currentProduct == hop.item;
    }
    std::optional<int> workshopStock() override { return static_cast<int>(count(stock, currentProduct)); }
    std::vector<QueueSlot> queue() override {
        check(!currentBuilding.empty(), "read queue outside workshop");
        const auto it = queues.find(currentBuilding);
        if (it == queues.end())
            return {};
        return {{584, it->second.done, it->second.total}};
    }
    std::pair<int, int> collect(const QueueSlot& row) override {
        auto& work = queues.at(currentBuilding);
        check(work.total == row.total && work.done && row.done, "collected an unverified slot");
        int credit = work.done;
        if (driftOnFirstClaim) {
            credit = std::min(credit + 1, work.total);
            driftOnFirstClaim = false;
        }
        const int left = work.total - credit;
        stock[work.item] += credit;
        ++claims;
        if (left) {
            ++partials;
            work.done = 0;
            work.total = left;
        } else
            queues.erase(currentBuilding);
        return {credit, left};
    }
    int startBatch(Quantity request, const Inputs& inputs) override {
        check(!queues.count(currentBuilding) && recipes.at(currentProduct).inputs == inputs,
              "start on busy building or wrong inputs");
        const int actual = static_cast<int>(std::min<Quantity>(request, cap));
        for (const auto& [name, cost] : inputs) {
            check(count(stock, name) >= static_cast<Quantity>(cost) * request, "overcommitted raw inventory");
            stock[name] -= static_cast<Quantity>(cost) * actual;
        }
        queues[currentBuilding] = {currentProduct, 0, actual};
        created[currentProduct] += actual;
        maxParallel = std::max(maxParallel, queues.size());
        return actual;
    }
    void sleep(unsigned ms) override {
        if (ms < 8000)
            return;
        check(++polls < 2000, "workflow failed to make progress");
        for (auto& [where, q] : queues)
            q.done = std::min(q.total, q.done + std::max(1, q.total / 3));
    }
    void progress(std::wstring) override {}
};

void levels() {
    for (bool normal : {false, true}) {
        Town t;
        t.stock = {{L"wood", 6}, {L"ore", 4}, {L"stone", 20}};
        t.add(L"wood", 2, Tier::normal, L"normal-ready");
        t.add(L"wood", 20, Tier::normal, L"normal-short");
        t.add(L"ore", 3, Tier::intermediate, L"mid");
        t.add(L"stone", 6, Tier::advanced, L"high");
        Workflow job(t);
        check(job.run(normal) == (normal ? 1u : 2u), "wrong remaining cards by tier");
        check(job.submitted() == (normal ? 3u : 2u) && !t.normalInspections,
              "ordinary shortages entered production");
    }
}
void parallel() {
    Town t;
    t.stock = {{L"board", 145}, {L"hide", 855}, {L"leather", 20}};
    t.recipes = {{L"drum", {{{L"board", 5}, {L"leather", 5}}, {L"bench", L"studio"}}},
                 {L"leather", {{{L"hide", 3}}, {L"tannery"}}}};
    t.add(L"drum", 29, Tier::advanced, L"drum");
    t.add(L"leather", 160, Tier::intermediate, L"leather");
    t.cap = 7;
    Workflow job(t);
    check(job.run(false) == 0 && job.submitted() == 2 && t.maxParallel == 3 && t.partials > 0,
          "parallel buildings, partial collection or capped quantities did not work");
    check(t.created == Stock{{L"drum", 29}, {L"leather", 285}} && t.stock[L"board"] == 0 &&
              t.stock[L"hide"] == 0 && t.stock[L"drum"] == 0 && t.stock[L"leather"] == 0 && t.queues.empty(),
          "shared materials or outstanding quantities counted twice");
}
void existing() {
    Town t;
    t.stock = {{L"leather", 2}};
    t.recipes = {{L"leather", {{{L"hide", 3}}, {L"tannery"}}}};
    t.queues[L"tannery"] = {L"leather", 12, 50};
    t.driftOnFirstClaim = true;
    t.add(L"leather", 20, Tier::advanced, L"leather");
    Workflow job(t);
    check(job.run(false) == 0 && job.submitted() == 1 && t.created.empty() && t.partials == 2 &&
              t.queues.at(L"tannery").total > 0,
          "preexisting queue was duplicated or excess output was needlessly waited for");
    check(t.stock[L"leather"] + t.queues.at(L"tannery").total == 32,
          "queued and claimed amounts double-counted");
}
void alternate() {
    for (bool openFirst : {false, true}) {
        Town t;
        t.stock = {{L"ore", 6}};
        t.recipes = {{L"bell",
                      {{{L"ore", 3}},
                       openFirst ? std::vector<std::wstring>{L"open", L"locked"}
                                 : std::vector<std::wstring>{L"locked", L"open"}}}};
        t.inaccessible.insert(L"locked");
        t.add(L"bell", 2, Tier::intermediate, L"bell");
        Workflow job(t);
        check(job.run(false) == 0 && t.created[L"bell"] == 2 && job.submitted() == 1,
              "failed alternate source discarded viable recipe");
    }
    Town t;
    t.stock = {{L"ore", 12}};
    t.recipes = {{L"bell", {{{L"ore", 3}}, {L"open", L"occupied"}}}};
    t.queues[L"occupied"] = {L"unrelated", 1, 8};
    t.add(L"bell", 4, Tier::advanced, L"bell");
    Workflow job(t);
    check(job.run(false) == 0 && job.submitted() == 1 && t.created[L"bell"] == 4 && t.stock[L"unrelated"] > 0,
          "could not prove alternate producer after partial claim of a different item");
    Town waiting;
    waiting.recipes = {{L"bell", {{{L"ore", 3}}, {L"only"}}}};
    waiting.queues[L"only"] = {L"bell", 0, 8};
    waiting.add(L"bell", 5, Tier::advanced, L"bell");
    Workflow pending(waiting);
    check(pending.run(false) == 0 && pending.submitted() == 1 && waiting.created.empty(),
          "unknown existing work could not be reconciled");
}
void deferred() {
    Town t;
    t.add(L"rare", 10, Tier::advanced, L"defer");
    Workflow job(t);
    check(job.run(false) == 1 && job.submitted() == 0, "unavailable raw item incorrectly completed");
    t.unreadable.insert(L"rare");
    try {
        job.run(false);
        throw std::runtime_error("silently accepted unreadable material detail");
    } catch (const ReadError&) {
    }
    Town fails;
    fails.stock[L"ready"] = 1;
    fails.add(L"ready", 1, Tier::advanced, L"ready");
    fails.failPost = true;
    Workflow failed(fails);
    try {
        failed.run(false);
        throw std::runtime_error("silently accepted rejected confirmation");
    } catch (const ReadError&) {
    }
    check(!failed.submitted(), "unconfirmed order counted");
}
} // namespace
int main() {
    try {
        levels();
        parallel();
        existing();
        alternate();
        deferred();
        std::puts("Order tiers, alternate production routes, shared inventory, capped batches, existing "
                  "queues and failures passed.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    } catch (const ReadError& e) {
        std::fwprintf(stderr, L"%ls\n", e.message.c_str());
        return 1;
    }
    return 0;
}
