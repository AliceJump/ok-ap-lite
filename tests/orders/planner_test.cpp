#include "orders/planner.h"
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite::orders;
void check(bool pass, const char* reason) {
    if (!pass)
        throw std::runtime_error(reason);
}
void equals(const Plan& plan, std::vector<std::size_t> cards, Stock jobs) {
    check(plan.cards == cards && plan.jobs == jobs, "wrong complete-order reservations or production jobs");
}
std::map<std::wstring, std::pair<std::wstring, Quantity>> byBuilding(const std::vector<Batch>& batches) {
    std::map<std::wstring, std::pair<std::wstring, Quantity>> result;
    for (const auto& b : batches)
        check(result.emplace(b.building, std::make_pair(b.item, b.quantity)).second,
              "double-booked producer");
    return result;
}
void run() {
    const Recipes recipes{{L"drum", {{{L"board", 5}, {L"leather", 5}}, {L"bench", L"studio"}}},
                          {L"leather", {{{L"hide", 3}}, {L"tannery"}}}};
    const std::vector<Order> orders{{0, L"drum", 29}, {1, L"leather", 160}};
    const Stock stock{{L"board", 145}, {L"hide", 855}, {L"leather", 20}};
    equals(planOrders(orders, stock, recipes), {0, 1}, {{L"drum", 29}, {L"leather", 285}});
    equals(planOrders(orders, {{L"board", 145}, {L"hide", 479}, {L"leather", 1}}, recipes), {0},
           {{L"drum", 29}, {L"leather", 144}});
    equals(planOrders({{0, L"drum", 30}, {1, L"leather", 160}},
                      {{L"board", 150}, {L"hide", 449}, {L"leather", 11}}, recipes),
           {0}, {{L"drum", 30}, {L"leather", 139}});
    equals(planOrders({{0, L"drum", 30}, {1, L"leather", 140}}, {{L"board", 150}, {L"hide", 422}}, recipes),
           {1}, {{L"leather", 140}});

    const Recipes diamond{{L"top", {{{L"left", 1}, {L"right", 1}}, {L"workshop"}}},
                          {L"left", {{{L"alloy", 2}}, {L"press"}}},
                          {L"right", {{{L"alloy", 3}}, {L"lathe"}}},
                          {L"alloy", {{{L"ore", 3}}, {L"furnace"}}}};
    equals(planOrders({{1, L"top", 2}}, {{L"left", 1}, {L"alloy", 2}, {L"ore", 17}}, diamond), {}, {});
    equals(planOrders({{1, L"top", 2}}, {{L"left", 1}, {L"alloy", 2}, {L"ore", 18}}, diamond), {1},
           {{L"top", 2}, {L"left", 1}, {L"right", 2}, {L"alloy", 6}});
    const Recipes competing{{L"large", {{{L"ore", 5}}, {L"mill"}}},
                            {L"small", {{{L"ore", 2}}, {L"mill"}}},
                            {L"bolt", {{{L"ore", 3}}, {L"press"}}}};
    equals(planOrders({{0, L"large", 1}, {1, L"small", 1}, {2, L"bolt", 1}}, {{L"ore", 5}}, competing),
           {1, 2}, {{L"small", 1}, {L"bolt", 1}});
    std::set<std::wstring> missing;
    equals(planOrders({{0, L"ore", 10}, {1, L"ore", 1}}, {{L"ore", 10}}, {}, &missing), {0}, {});
    check(missing == std::set<std::wstring>{L"ore"}, "unnecessarily requested recipes for available stock");
    equals(
        planOrders({{0, L"a", 1}}, {}, {{L"a", {{{L"b", 1}}, {L"press"}}}, {L"b", {{{L"a", 1}}, {L"mill"}}}}),
        {}, {});
    auto parallel = byBuilding(allocateBuildings({{L"drum", 29}, {L"leather", 285}}, stock, recipes,
                                                 {L"bench", L"studio", L"tannery"}));
    check(parallel ==
              byBuilding({{L"bench", L"drum", 2}, {L"studio", L"drum", 2}, {L"tannery", L"leather", 20}}),
          "intermediate tranche or shared production changed");
    check(byBuilding(allocateBuildings({{L"leather", 160}}, {{L"hide", 480}}, recipes, {L"tannery"})) ==
              byBuilding({{L"tannery", L"leather", 160}}),
          "direct delivery unnecessarily capped");
    const Recipes interchangeable{{L"a", {{{L"ore", 2}}, {L"A", L"B"}}}, {L"b", {{{L"ore", 3}}, {L"B"}}}};
    check(byBuilding(allocateBuildings({{L"a", 3}, {L"b", 3}}, {{L"ore", 5}}, interchangeable,
                                       {L"A", L"B"})) == byBuilding({{L"A", L"a", 1}, {L"B", L"b", 1}}),
          "two buildings or recipes double-spent inventory");
    check(byBuilding(allocateBuildings({{L"a", 2}}, {{L"ore", 3}}, interchangeable, {L"A"})) ==
              byBuilding({{L"A", L"a", 1}}),
          "insufficient raw materials");
    check(allocateBuildings({{L"a", 2}}, {{L"ore", 10}}, interchangeable, {L"other"}).empty(),
          "unrelated workshop assigned");
    check(
        allocateBuildings({{L"a", 1}}, {{L"ore", 4}}, {{L"a", {{{L"ore", 2}, {L"ore", 3}}, {L"A"}}}}, {L"A"})
            .empty(),
        "two slots consumed the same inventory twice");
    std::vector<Order> contested;
    for (std::size_t i = 0; i < 15; ++i)
        contested.push_back({i, L"ore", 1});
    unsigned checked = 0;
    struct Cancelled {};
    try {
        planOrders(contested, {{L"ore", 7}}, {}, nullptr, [&] {
            if (++checked == 2)
                throw Cancelled{};
        });
        throw std::runtime_error("branch search did not check for cancellation");
    } catch (const Cancelled&) {
    }
}
} // namespace
int main() {
    try {
        run();
        std::puts("Whole-order reservations, recursive recipes, rollback, parallel allocation and queue "
                  "tranches passed.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
