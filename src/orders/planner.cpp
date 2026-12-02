#include "planner.h"
#include <algorithm>
#include <limits>
#include <tuple>

namespace lite::orders {
Quantity count(const Stock& values, const std::wstring& name) {
    const auto found = values.find(name);
    return found == values.end() ? 0 : found->second;
}

namespace {
constexpr Quantity limit = std::numeric_limits<Quantity>::max();
Quantity addUpToLimit(Quantity a, Quantity b) {
    return b > limit - a ? limit : a + b;
}
Quantity multiplyUpToLimit(Quantity a, Quantity b) {
    return a && b > limit / a ? limit : a * b;
}

bool reserve(const std::wstring& item, Quantity need, Stock& stock, Stock& jobs, const Recipes& recipes,
             std::set<std::wstring>& ancestors, std::set<std::wstring>* missing) {
    const auto used = std::min(need, count(stock, item));
    if (used)
        stock[item] -= used;
    need -= used;
    if (!need)
        return true;
    const auto found = recipes.find(item);
    if (found == recipes.end()) {
        if (missing)
            missing->insert(item);
        return false;
    }
    const auto& recipe = found->second;
    if (recipe.inputs.empty() || recipe.buildings.empty() || !ancestors.insert(item).second)
        return false;
    bool feasible = true;
    for (const auto& [material, cost] : recipe.inputs) {
        if (cost <= 0 || need > limit / cost ||
            !reserve(material, need * cost, stock, jobs, recipes, ancestors, missing)) {
            feasible = false;
            break;
        }
    }
    ancestors.erase(item);
    if (!feasible || need > limit - count(jobs, item))
        return false;
    jobs[item] += need;
    return true;
}

struct Search {
    const std::vector<Order>& orders;
    const Stock& original;
    const Recipes& recipes;
    std::set<std::wstring>* missing;
    const std::function<void()>& checkpoint;
    Plan best;
    std::size_t bestParallel{};
    unsigned visits{};
    void choose(std::size_t index, const Stock& available, const Stock& jobs,
                std::vector<std::size_t>& cards) {
        if ((visits++ % 64) == 0 && checkpoint)
            checkpoint();
        if (cards.size() + orders.size() - index < best.cards.size())
            return;
        if (index == orders.size()) {
            std::set<std::wstring> buildings;
            for (const auto& job : jobs) {
                const auto& names = recipes.at(job.first).buildings;
                buildings.insert(names.begin(), names.end());
            }
            const auto parallel = allocateBuildings(jobs, original, recipes, std::move(buildings)).size();
            if (cards.size() > best.cards.size() ||
                (cards.size() == best.cards.size() && parallel > bestParallel)) {
                best = {cards, jobs};
                bestParallel = parallel;
            }
            return;
        }
        const auto& order = orders[index];
        Stock remaining = available, production = jobs;
        std::set<std::wstring> ancestors;
        if (order.total > 0 &&
            reserve(order.item, order.total, remaining, production, recipes, ancestors, missing)) {
            cards.push_back(order.card);
            choose(index + 1, remaining, production, cards);
            cards.pop_back();
        }
        choose(index + 1, available, jobs, cards);
    }
};
} // namespace

Plan planOrders(const std::vector<Order>& orders, const Stock& stock, const Recipes& recipes,
                std::set<std::wstring>* missingRecipes, const std::function<void()>& checkpoint) {
    Search search{orders, stock, recipes, missingRecipes, checkpoint, {}, 0, 0};
    std::vector<std::size_t> selected;
    search.choose(0, stock, {}, selected);
    return std::move(search.best);
}

std::vector<Batch> allocateBuildings(const Stock& jobs, const Stock& stock, const Recipes& recipes,
                                     std::set<std::wstring> idle) {
    Stock materials = stock, remaining = jobs;
    std::map<std::wstring, Stock> costs;
    for (const auto& [item, amount] : jobs) {
        if (amount <= 0)
            continue;
        const auto recipe = recipes.find(item);
        if (recipe == recipes.end() || recipe->second.inputs.empty())
            continue;
        Stock unit;
        bool valid = true;
        for (const auto& [input, cost] : recipe->second.inputs) {
            if (cost <= 0 || cost > limit - count(unit, input)) {
                valid = false;
                break;
            }
            unit[input] += cost;
        }
        if (valid)
            costs.emplace(item, std::move(unit));
    }
    auto assign = [&](Batch& batch, Quantity n) {
        batch.quantity += n;
        remaining[batch.item] -= n;
        for (const auto& [name, cost] : costs.at(batch.item))
            materials[name] -= cost * n;
    };
    std::vector<Batch> batches;
    std::set<std::wstring> started;
    while (!idle.empty()) {
        std::map<std::wstring, std::vector<std::wstring>> choices;
        std::map<std::wstring, unsigned> producers;
        for (const auto& [item, unit] : costs) {
            if (count(remaining, item) <= 0 || std::any_of(unit.begin(), unit.end(), [&](const auto& v) {
                    return count(materials, v.first) < v.second;
                }))
                continue;
            for (const auto& building : recipes.at(item).buildings)
                if (idle.count(building)) {
                    choices[building].push_back(item);
                    ++producers[item];
                }
        }
        if (choices.empty())
            break;
        const auto station =
            std::min_element(choices.begin(), choices.end(), [](const auto& a, const auto& b) {
                return a.second.size() < b.second.size(); // ordered map breaks ties by building name
            });
        auto rank = [&](const std::wstring& name) {
            return std::tuple<unsigned, std::size_t, Quantity, const std::wstring&>{
                producers.at(name), started.count(name), -remaining.at(name), name};
        };
        const auto& options = station->second;
        const auto& item = *std::min_element(options.begin(), options.end(),
                                             [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
        idle.erase(station->first);
        started.insert(item);
        batches.push_back({station->first, item, 0});
        assign(batches.back(), 1);
    }
    // Retain the seeding order so any remainder goes to the same producer as upstream.
    std::set<std::wstring> distributed;
    for (const auto& seed : batches) {
        const auto& item = seed.item;
        if (!distributed.insert(item).second)
            continue;
        std::vector<Batch*> same;
        for (auto& batch : batches)
            if (batch.item == item)
                same.push_back(&batch);
        Quantity extra = count(remaining, item);
        for (const auto& [material, cost] : costs.at(item))
            extra = std::min(extra, count(materials, material) / cost);
        Quantity demand = 0, tranche = 0;
        for (const auto& [product, inputs] : costs) {
            const auto perUnit = count(inputs, item);
            if (!perUnit)
                continue;
            const auto units = count(jobs, product);
            demand = addUpToLimit(demand, multiplyUpToLimit(units, perUnit));
            const auto capacity = static_cast<Quantity>(recipes.at(product).buildings.size()) * 2;
            tranche = addUpToLimit(tranche, multiplyUpToLimit(std::min(capacity, units), perUnit));
        }
        const auto shortfall = demand - count(stock, item);
        const auto n = static_cast<Quantity>(same.size());
        if (shortfall > 0)
            extra = std::min(extra, std::max<Quantity>(0, std::min(shortfall, tranche) - n));
        for (Quantity i = 0; i < n; ++i)
            assign(*same[static_cast<std::size_t>(i)], extra / n + (i < extra % n));
    }
    return batches;
}
} // namespace lite::orders
