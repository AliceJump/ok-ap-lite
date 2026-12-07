#include "workflow.h"
#include <algorithm>

namespace lite::orders {
namespace {
struct Location {
    Card card;
    std::vector<Hop> parent;
    int slot{};
    Detail detail;
};
struct ExistingQueue {
    Route route;
    std::vector<QueueSlot> slots;
    std::wstring item;
    std::set<std::wstring> otherItems;
};
struct Catalog {
    Stock stock;
    Recipes recipes;
    std::map<std::wstring, Location> locations;
    std::map<std::pair<std::wstring, std::wstring>, Route> routes;
    std::map<std::wstring, ExistingQueue> queues;
    std::vector<Order> orders;
    std::vector<std::wstring> errors;
    bool collected{};

    void remember(const Card& card, const std::vector<Hop>& parent, int slot, const Detail& detail) {
        stock[detail.name] = detail.owned;
        const auto old = locations.find(detail.name);
        if (old == locations.end() || parent.size() < old->second.parent.size())
            locations[detail.name] = {card, parent, slot, detail};
    }
};

void inspectExisting(Workshop& ui, Catalog& catalog, const Route& route, int owned) {
    const auto& hop = route.hops.back();
    auto slots = ui.queue();
    if (slots.empty()) {
        catalog.queues.erase(hop.building);
        return;
    }
    ExistingQueue updated{route, slots, {}, {}};
    const auto previous = catalog.queues.find(hop.building);
    if (previous != catalog.queues.end() && previous->second.slots.size() == 1 && slots.size() == 1 &&
        previous->second.slots[0].total == slots[0].total) {
        if (!previous->second.item.empty())
            return;
        updated.otherItems = previous->second.otherItems;
    }
    auto& queue = catalog.queues[hop.building] = std::move(updated);
    for (const auto& entry : slots) {
        if (entry.done != entry.total && !(slots.size() == 1 && entry.done > 0))
            continue;
        const auto [credited, remaining] = ui.collect(entry);
        if (!remaining) {
            // Other stock may also have changed. Rescan the whole board before making reservations.
            catalog.collected = true;
            return;
        }
        const auto stock = ui.workshopStock();
        queue.slots = {{entry.y, 0, remaining}};
        if (stock && static_cast<Quantity>(*stock) == static_cast<Quantity>(owned) + credited) {
            queue.item = hop.item;
            catalog.stock[hop.item] = *stock;
        } else if (stock && *stock == owned) {
            ui.sleep(300);
            if (ui.workshopStock() == stock)
                queue.otherItems.insert(hop.item);
        }
        return;
    }
}

void readRecipe(Workshop& ui, Catalog& catalog, const Location& location) {
    Recipe recipe;
    bool restoreParent = !location.parent.empty();
    std::vector<std::wstring> errors;
    for (const auto& building : location.detail.buildings) {
        const Hop hop{location.detail.name, building, location.slot};
        Route route{location.card, location.parent};
        route.hops.push_back(hop);
        try {
            if (restoreParent)
                ui.openRoute({location.card, location.parent});
            const auto detail = ui.openItem(location.card, location.slot);
            if (detail.name != hop.item)
                throw ReadError{L"制作材料已变化：" + hop.item};
            ui.enterBuilding(hop.item, building);
            inspectExisting(ui, catalog, route, detail.owned);
            if (catalog.collected)
                return;
            Inputs inputs;
            const auto parts = ui.unitIngredients();
            for (std::size_t index = 0; index < parts.size(); ++index) {
                const auto child = ui.inspectIngredient(parts[index]);
                inputs.emplace_back(child.name, parts[index].unitCost(child.owned));
                catalog.remember(location.card, route.hops, static_cast<int>(index), child);
            }
            if (recipe.buildings.empty() || recipe.inputs == inputs) {
                recipe.inputs = std::move(inputs);
                recipe.buildings.push_back(building);
                catalog.routes[{hop.item, building}] = route;
            }
            ui.backToParent(location.parent);
            restoreParent = false;
        } catch (const ReadError& error) {
            errors.push_back(building + L"：" + error.message);
            ui.board();
            restoreParent = !location.parent.empty();
        }
    }
    if (recipe.buildings.empty()) {
        std::wstring message = location.detail.name + L" 没有可验证的制作配方";
        for (const auto& error : errors)
            message += L" · " + error;
        throw ReadError{std::move(message)};
    }
    catalog.recipes[location.detail.name] = std::move(recipe);
}

Catalog discover(Workshop& ui, const std::vector<Card>& cards) {
    Catalog catalog;
    for (std::size_t i = 0; i < cards.size(); ++i) {
        const auto& card = cards[i];
        if (card.tier == Tier::normal)
            continue;
        try {
            auto detail = ui.openItem(card, -1);
            catalog.remember(card, {}, -1, detail);
            catalog.orders.push_back({i, detail.name, card.total});
            ui.closeDetail();
        } catch (const ReadError& error) {
            catalog.errors.push_back(card.title + L"：" + error.message);
            ui.board();
        }
    }
    // New intermediate ingredients can be discovered from any branch, including
    // a reservation that is rolled back because an unrelated input is unavailable.
    std::set<std::wstring> visited;
    for (;;) {
        std::set<std::wstring> missing;
        planOrders(catalog.orders, catalog.stock, catalog.recipes, &missing, [&] { ui.checkpoint(); });
        bool explored = false;
        for (const auto& item : missing) {
            if (!visited.insert(item).second)
                continue;
            explored = true;
            const auto found = catalog.locations.find(item);
            if (found == catalog.locations.end() || found->second.detail.buildings.empty())
                continue;
            // Remembering child details can replace an existing location.
            const Location location = found->second;
            try {
                readRecipe(ui, catalog, location);
            } catch (const ReadError& error) {
                catalog.errors.push_back(error.message);
                ui.board();
            }
            if (catalog.collected)
                return catalog;
        }
        if (!explored)
            return catalog;
    }
}

bool allAvailable(const Stock& stock, const Stock& demand) {
    return std::all_of(demand.begin(), demand.end(),
                       [&](const auto& need) { return count(stock, need.first) >= need.second; });
}
bool finishedJobs(const Stock& jobs) {
    return std::none_of(jobs.begin(), jobs.end(), [](const auto& job) { return job.second > 0; });
}
void produce(Workshop& ui, const Catalog& catalog, Stock jobs, const Stock& demand) {
    auto stock = catalog.stock;
    std::set<std::wstring> stations;
    std::map<std::wstring, Batch> waiting;
    std::map<std::wstring, Route> routes;
    for (const auto& entry : catalog.routes)
        stations.insert(entry.first.second);
    for (const auto& [building, state] : catalog.queues) {
        if (state.item.empty()) {
            stations.erase(building);
            continue;
        }
        waiting[building] = {building, state.item, state.slots.front().total};
        routes[building] = state.route;
    }
    for (;;) {
        if (finishedJobs(jobs) && allAvailable(stock, demand))
            return;
        auto free = stations;
        for (const auto& entry : waiting)
            free.erase(entry.first);
        for (const auto& batch : allocateBuildings(jobs, stock, catalog.recipes, free)) {
            const auto& route = catalog.routes.at({batch.item, batch.building});
            ui.openRoute(route);
            const auto& inputs = catalog.recipes.at(batch.item).inputs;
            const auto actual = ui.startBatch(batch.quantity, inputs);
            if (actual <= 0 || actual > batch.quantity)
                throw ReadError{L"未确认实际开始的制作数量"};
            ui.progress(batch.building + L" 正在制作 " + batch.item + L" × " + std::to_wstring(actual));
            waiting[batch.building] = {batch.building, batch.item, actual};
            routes[batch.building] = route;
            jobs[batch.item] -= actual;
            for (const auto& [material, cost] : inputs)
                stock[material] -= static_cast<Quantity>(cost) * actual;
        }
        if (waiting.empty())
            throw ReadError{L"剩余制作任务没有可用建筑"};
        bool collected = false;
        for (auto it = waiting.begin(); it != waiting.end();) {
            const auto& building = it->first;
            auto& batch = it->second;
            const auto& route = routes.at(building);
            if (!ui.inWorkshop(route.hops.back()))
                ui.openRoute(route);
            const auto queue = ui.queue();
            if (queue.size() != 1 || queue.front().total != batch.quantity)
                throw ReadError{building + L" 的制作队列发生变化"};
            const auto slot = queue.front();
            if (slot.done == 0) {
                ++it;
                continue;
            }
            if (slot.done < slot.total) {
                auto withOutput = stock;
                withOutput[batch.item] += slot.done;
                const auto needed = count(demand, batch.item);
                const bool deliver = finishedJobs(jobs) && count(stock, batch.item) < needed &&
                                     withOutput[batch.item] >= needed;
                auto idle = stations;
                for (const auto& entry : waiting)
                    idle.erase(entry.first);
                if (!deliver &&
                    allocateBuildings(jobs, withOutput, catalog.recipes, std::move(idle)).empty()) {
                    ++it;
                    continue;
                }
            }
            const auto [credited, remaining] = ui.collect(slot);
            stock[batch.item] += credited;
            ui.progress(building + L" 已领取 " + batch.item + L" × " + std::to_wstring(credited));
            if (remaining) {
                batch.quantity = remaining;
                ++it;
            } else
                it = waiting.erase(it);
            collected = true;
        }
        if (!collected)
            ui.sleep(8000);
    }
}

void waitExisting(Workshop& ui, const std::map<std::wstring, ExistingQueue>& queues,
                  const std::set<std::wstring>& relevant) {
    for (;;) {
        for (const auto& b : relevant) {
            const auto& state = queues.at(b);
            if (!ui.inWorkshop(state.route.hops.back()))
                ui.openRoute(state.route);
            const auto current = ui.queue();
            if (current.empty())
                return;
            for (const auto& entry : current)
                if (entry.done == entry.total) {
                    ui.collect(entry);
                    return;
                }
            if (current.size() == 1 && state.slots.front().done == 0 && current.front().done > 0)
                return;
        }
        ui.sleep(12000);
    }
}
} // namespace

void Workflow::submit(const std::vector<Card>& cards) {
    for (const auto& card : cards) {
        if (!ui_.submit(card))
            continue;
        ++submitted_;
        ui_.progress(L"已提交订单 " + std::to_wstring(submitted_));
    }
}

std::size_t Workflow::run(bool submitNormal) {
    ui_.board();
    for (;;) {
        const auto cards = ui_.scan();
        std::vector<Card> ready;
        for (const auto& card : cards)
            if (card.ready && (card.tier != Tier::normal || submitNormal))
                ready.push_back(card);
        if (!ready.empty()) {
            submit(ready);
            continue;
        }

        ui_.progress(L"正在核对订单库存和配方");
        const auto catalog = discover(ui_, cards);
        if (catalog.collected) {
            ui_.board();
            continue;
        }
        auto available = catalog.stock;
        auto recipes = catalog.recipes;
        for (const auto& [building, state] : catalog.queues) {
            if (!state.item.empty()) {
                available[state.item] += state.slots.front().total;
                continue;
            }
            // An unidentified batch can already be producing this item. Only a
            // partial claim with unchanged stock proves that the station is making something else.
            for (auto i = recipes.begin(); i != recipes.end();) {
                auto& producers = i->second.buildings;
                const auto here = std::find(producers.begin(), producers.end(), building);
                if (here == producers.end()) {
                    ++i;
                    continue;
                }
                const bool hasFreeProducer =
                    std::any_of(producers.begin(), producers.end(), [&](const auto& b) {
                        const auto q = catalog.queues.find(b);
                        return q == catalog.queues.end() || !q->second.item.empty();
                    });
                if (!hasFreeProducer || !state.otherItems.count(i->first))
                    i = recipes.erase(i);
                else
                    ++i;
            }
        }
        std::set<std::wstring> missing;
        auto plan = planOrders(catalog.orders, available, recipes, &missing, [&] { ui_.checkpoint(); });
        if (!plan.cards.empty()) {
            Stock demand;
            std::vector<Card> accepted;
            for (auto index : plan.cards) {
                const auto order = std::find_if(catalog.orders.begin(), catalog.orders.end(),
                                                [&](const auto& o) { return o.card == index; });
                demand[order->item] += order->total;
                accepted.push_back(cards[index]);
            }
            produce(ui_, catalog, std::move(plan.jobs), demand);
            ui_.board();
            const auto before = submitted_;
            submit(accepted);
            if (before == submitted_)
                throw ReadError{L"制作结束后，已预留的订单仍无法提交"};
            continue;
        }
        std::set<std::wstring> blocked;
        for (const auto& item : missing) {
            auto recipe = catalog.recipes.find(item);
            if (recipe == catalog.recipes.end())
                continue;
            for (const auto& b : recipe->second.buildings) {
                auto queue = catalog.queues.find(b);
                if (queue != catalog.queues.end() && queue->second.item.empty())
                    blocked.insert(b);
            }
        }
        if (!blocked.empty()) {
            ui_.progress(L"等待建筑现有生产队列");
            waitExisting(ui_, catalog.queues, blocked);
            ui_.board();
            continue;
        }
        ui_.board();
        if (!catalog.errors.empty()) {
            auto error = catalog.errors.front();
            for (std::size_t i = 1; i < catalog.errors.size(); ++i)
                error += L" · " + catalog.errors[i];
            throw ReadError{std::move(error)};
        }
        return cards.size();
    }
}
} // namespace lite::orders
