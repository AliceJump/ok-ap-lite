#include "screen.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace lite::orders {
using daily::Action;
namespace {
bool sameCosts(const std::vector<Ingredient>& parts, const Inputs& recipe, Quantity quantity,
               const std::vector<int>* stocks = nullptr) {
    if (parts.size() != recipe.size() || parts.empty() || quantity <= 0 ||
        (stocks && stocks->size() != parts.size()))
        return false;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto cost = recipe[i].second;
        if (cost <= 0 || quantity > std::numeric_limits<Quantity>::max() / cost ||
            !parts[i].matchesCost(quantity * cost, stocks ? std::optional<int>{(*stocks)[i]} : std::nullopt))
            return false;
    }
    return true;
}
} // namespace

std::vector<Ingredient> Screen::unitIngredients() {
    if (act([](const Observation& v) {
            if (!v.workshop())
                throw ReadError{L"读取配方前未找到制作界面"};
            return v.quantity() == 1 ? Action{} : Action::click(point(.665, .770));
        }))
        wait(L"单份配方", [](const Observation& v) { return v.workshop() && v.quantity() == 1; });
    auto parts = read([](const Observation& v) {
        if (!v.workshop() || v.quantity() != 1)
            throw ReadError{L"单份制作数量已变化"};
        return v.ingredients();
    });
    if (!parts || parts->empty())
        throw ReadError{L"无法核对配方的全部材料和数量"};
    return std::move(*parts);
}
Detail Screen::inspect(const Ingredient& part) {
    bool clicked = act([&](const Observation& v) -> Action {
        if (!v.workshop())
            return {};
        const auto parts = v.ingredients();
        if (!parts)
            return {};
        for (const auto& current : *parts)
            if (current.cost == part.cost && current.merged == part.merged &&
                std::abs(current.point.x - part.point.x) < .03 * 1920 &&
                std::abs(current.point.y - part.point.y) < .025 * 1080)
                return Action::click(current.point);
        return {};
    });
    if (!clicked)
        throw ReadError{L"制作材料槽位或用量已变化"};
    return detail();
}
Detail Screen::inspectIngredient(const Ingredient& part) {
    auto result = inspect(part);
    closeDetail();
    return result;
}
Detail Screen::openItem(const Card& card, int slot) {
    if (slot < 0) {
        openCard(card);
        return detail();
    }
    auto parts = unitIngredients();
    if (static_cast<std::size_t>(slot) >= parts.size())
        throw ReadError{L"制作材料槽位已变化"};
    return inspect(parts[slot]);
}
bool Screen::currentWorkshop(const Observation& view) const {
    return view.workshop() && (!expectedWorkshop_ || view.workshopNames() == *expectedWorkshop_);
}
bool Screen::inWorkshop(const Hop& expected) {
    const auto target = std::make_pair(expected.building, expected.item);
    if (!read([&](const Observation& v) { return v.workshop() && v.workshopNames() == target; }))
        return false;
    expectedWorkshop_ = target;
    return true;
}
std::optional<int> Screen::workshopStock() {
    return read([](const Observation& v) { return v.workshop() ? v.workshopStock() : std::nullopt; });
}
std::vector<QueueSlot> Screen::queue() {
    auto value = read([](const Observation& v) { return v.workshop() ? v.queue() : std::nullopt; });
    if (!value)
        throw ReadError{L"无法确认建筑生产队列"};
    return std::move(*value);
}
int Screen::startBatch(Quantity requested, const Inputs& costs) {
    auto units = unitIngredients();
    if (requested < 1 || !sameCosts(units, costs, 1) || !queue().empty())
        throw ReadError{L"开始制作前配方或队列已变化"};
    int actual = 1;
    auto totals = units;
    if (requested != 1) {
        if (!act([&](const Observation& v) {
                return currentWorkshop(v) ? Action::click(point(.765, .770)) : Action{};
            }))
            throw ReadError{L"制作数量输入框已关闭"};
        auto keys = std::to_string(requested);
        keys.push_back(static_cast<char>(0x0d));
        for (unsigned char key : keys)
            if (!act([&](const Observation& v) { return currentWorkshop(v) ? Action::key(key) : Action{}; }))
                throw ReadError{L"输入制作数量时界面已变化"};
        const auto start = io_.now();
        std::optional<int> previous;
        bool settled = false;
        do {
            struct Preview {
                std::optional<int> number;
                std::optional<std::vector<Ingredient>> parts;
            };
            auto preview = read([&](const Observation& v) {
                if (!currentWorkshop(v))
                    return Preview{};
                return Preview{v.quantity(), v.ingredients()};
            });
            if (preview.number && *preview.number > 0 && *preview.number <= requested &&
                (*preview.number == requested || preview.number == previous) && preview.parts &&
                sameCosts(*preview.parts, costs, *preview.number)) {
                actual = *preview.number;
                totals = std::move(*preview.parts);
                settled = true;
                break;
            }
            previous = preview.number;
            sleep(150);
        } while (io_.now() - start < 5000);
        if (!settled)
            throw ReadError{L"无法核对制作数量和全部材料的小计"};
    }
    std::vector<int> stocks;
    stocks.reserve(costs.size());
    for (std::size_t i = 0; i < costs.size(); ++i) {
        const auto d = inspectIngredient(totals[i]);
        if (d.name != costs[i].first)
            throw ReadError{L"配方材料已被替换：" + costs[i].first};
        if (!units[i].matchesCost(costs[i].second, d.owned) ||
            !totals[i].matchesCost(static_cast<Quantity>(costs[i].second) * actual, d.owned))
            throw ReadError{L"配方材料数量已变化：" + d.name};
        // The written stock in the socket may be abbreviated (e.g. 2K); the
        // detail must cover the full reservation, including a game-capped batch.
        if (requested > d.owned / costs[i].second)
            throw ReadError{L"精确库存低于预留的制作数量：" + d.name};
        stocks.push_back(d.owned);
    }
    wait(L"制作数量回显", [&](const Observation& v) { return currentWorkshop(v) && v.quantity() == actual; });
    const bool posted = act([&](const Observation& v) -> Action {
        if (!currentWorkshop(v) || v.quantity() != actual)
            return {};
        const auto current = v.queue();
        const auto ingredients = v.ingredients();
        if (!current || !current->empty() || !ingredients || !sameCosts(*ingredients, costs, actual, &stocks))
            return {};
        return Action::click(point(.820, .839));
    });
    if (!posted)
        throw ReadError{L"确认制作前，数量、材料或队列已变化"};
    confirmation([&] {
        wait(L"游戏确认已加入生产队列", [&](const Observation& v) {
            const auto current = currentWorkshop(v) ? v.queue() : std::nullopt;
            return current && current->size() == 1 && current->front().total == actual;
        });
    });
    return actual;
}
std::pair<int, int> Screen::collect(const QueueSlot& slot) {
    std::size_t before{};
    if (slot.done <= 0 || !act([&](const Observation& v) -> Action {
            const auto current = currentWorkshop(v) ? v.queue() : std::nullopt;
            if (!current)
                return {};
            before = current->size();
            for (const auto& now : *current)
                if (std::abs(now.y - slot.y) < .024 * 1080 && now.total == slot.total && now.done > 0)
                    return Action::click({point(.132, 0).x, now.y + point(0, .012).y});
            return {};
        }))
        throw ReadError{L"领取前生产队列已变化"};
    return confirmation([&]() -> std::pair<int, int> {
        const auto start = io_.now();
        std::optional<int> previous;
        do {
            auto current =
                read([&](const Observation& v) { return currentWorkshop(v) ? v.queue() : std::nullopt; });
            if (current) {
                std::optional<int> left;
                if (current->size() < before)
                    left = 0;
                else
                    for (const auto& row : *current)
                        if (std::abs(row.y - slot.y) < .024 * 1080) {
                            left = row.total;
                            break;
                        }
                if (left && *left >= 0 && *left < slot.total && left == previous)
                    return {slot.total - *left, *left};
                previous = left;
            }
            sleep(120);
        } while (io_.now() - start < 6000);
        throw ReadError{L"无法确认游戏实际发放的制作数量"};
    });
}
} // namespace lite::orders
