#include "screen.h"
#include <algorithm>
#include <cmath>

namespace lite::orders {
using daily::Action;
using daily::Status;
using daily::Tick;

Point Screen::point(double x, double y) {
    return {static_cast<int>(std::lround(1920 * x)), static_cast<int>(std::lround(1080 * y))};
}
void Screen::sleep(unsigned ms) {
    const auto until = io_.now() + ms;
    io_.exchange(
        [&](Observation&, daily::Frame&, daily::Navigation&, bool& done) {
            const auto now = io_.now();
            done = now >= until;
            return Tick{Status::running, {}, done ? 1u : static_cast<unsigned>(until - now)};
        },
        epoch_, confirming_);
}
void Screen::board() {
    expectedWorkshop_.reset();
    const auto start = io_.now();
    while (io_.now() - start < 12000) {
        bool arrived = false;
        bool sent = act([&](const Observation& v) -> Action {
            if (v.board()) {
                arrived = true;
                return {};
            }
            if (v.detail())
                return Action::click(point(.823, .326));
            if (v.choiceInfo())
                return Action::click(point(.822, .264));
            if (v.workshop())
                return Action::key(0x1b);
            return {};
        });
        if (arrived)
            return;
        if (!sent)
            break;
        sleep(650);
    }
    io_.exchange(
        [&](Observation&, daily::Frame& frame, daily::Navigation& nav, bool& done) {
            auto tick = nav.go(frame, daily::Page::homeOrder, io_.now());
            if (tick.status == Status::failed)
                throw ReadError{tick.detail};
            done = tick.status == Status::done;
            if (done)
                nav.reset();
            tick.status = Status::running;
            return tick;
        },
        epoch_, false);
    wait(L"家园订单界面", [](const Observation& v) { return v.board(); });
}

void Screen::visitBoard(const BoardVisitor& visit, bool countFirst) {
    board();
    auto scroll = [&](int notches) {
        if (!act([&](const Observation& v) {
                return v.board() ? Action::scroll(point(.665, .50), notches) : Action{};
            }))
            throw ReadError{L"滚动时已离开订单界面"};
        sleep(420);
    };
    scroll(60);
    Signature previous;
    const auto start = io_.now();
    for (int step = 0; io_.now() - start < 55000; ++step) {
        struct Page {
            std::vector<Card> cards;
            std::optional<int> count;
            Signature image;
            bool end{};
        };
        auto page = read([&](const Observation& v) {
            if (!v.board())
                throw ReadError{L"读取订单时已离开订单界面"};
            Page p;
            p.image = v.signature(ScanArea::board);
            if (p.image.empty())
                throw ReadError{L"无法读取订单面板画面"};
            if (!previous.empty() && difference(previous, p.image) < 1.6) {
                p.end = true;
                return p;
            }
            if (countFirst && !step) {
                p.count = v.boardCount();
                if (!p.count)
                    throw ReadError{L"无法读取订单总数"};
            }
            p.cards = v.cards(step);
            return p;
        });
        if (page.end || visit(page.cards, page.count))
            return;
        previous = std::move(page.image);
        scroll(-8);
    }
    throw ReadError{L"订单面板滚动未到达底部"};
}
std::vector<Card> Screen::scan() {
    std::optional<int> total;
    std::vector<Card> cards, previous;
    visitBoard(
        [&](const std::vector<Card>& visible, std::optional<int> count) {
            if (count)
                total = count;
            for (const auto& card : visible) {
                const bool overlap = std::any_of(previous.begin(), previous.end(), [&](const Card& other) {
                    const auto shift = other.material.y - card.material.y;
                    return other.sameOrder(card) && shift >= -.01 * 1080 && shift < .42 * 1080;
                });
                if (!overlap)
                    cards.push_back(card);
            }
            previous = visible;
            return total && cards.size() >= static_cast<std::size_t>(*total);
        },
        true);
    if (!total || cards.size() != static_cast<std::size_t>(*total))
        throw ReadError{L"可见订单数量与界面计数不一致"};
    return cards;
}
Card Screen::locate(const Card& card) {
    board();
    std::optional<Card> found;
    auto choose = [&](const std::vector<Card>& list) {
        auto it = std::find_if(list.begin(), list.end(), [&](const auto& c) { return c.sameOrder(card); });
        if (it != list.end())
            found = *it;
        return found.has_value();
    };
    choose(read([&](const Observation& v) { return v.cards(card.step); }));
    if (!found)
        visitBoard([&](const auto& current, std::optional<int>) { return choose(current); }, false);
    if (!found)
        throw ReadError{L"订单已移动或消失：" + card.title};
    return *found;
}

bool Screen::submit(const Card& card) {
    const auto located = locate(card);
    if (!located.ready)
        return false;
    int count{};
    const bool sent = act([&](const Observation& v) -> Action {
        if (!v.board())
            throw ReadError{L"提交时已离开订单面板"};
        const auto cards = v.cards(located.step);
        const auto it =
            std::find_if(cards.begin(), cards.end(), [&](const auto& c) { return c.sameOrder(located); });
        if (it == cards.end() || !it->ready)
            return {};
        auto total = v.boardCount();
        if (!total || *total < 1)
            throw ReadError{L"提交前无法核对订单计数"};
        count = *total;
        return Action::click(it->submit);
    });
    if (!sent)
        return false;
    confirmation([&] {
        wait(L"订单提交确认", [&](const Observation& v) { return v.board() && v.boardCount() == count - 1; });
    });
    return true;
}

void Screen::readSources(const std::function<bool(const std::vector<SourceRow>&)>& visitor) {
    struct Page {
        std::vector<SourceRow> rows;
        Signature image;
        bool scroll{}, end{};
    };
    Signature previous;
    const auto start = io_.now();
    while (io_.now() - start < 10000) {
        auto page = read([&](const Observation& v) {
            if (!v.detail())
                throw ReadError{L"读取来源时材料详情已关闭"};
            Page p;
            p.image = v.signature(ScanArea::sources);
            if (p.image.empty())
                throw ReadError{L"无法读取材料来源面板"};
            if (!previous.empty() && difference(previous, p.image) < .8) {
                p.end = true;
                return p;
            }
            p.rows = v.sources();
            p.scroll = v.sourceScroll();
            return p;
        });
        if (page.end || visitor(page.rows) || !page.scroll)
            return;
        previous = std::move(page.image);
        if (!act([&](const Observation& v) {
                return v.detail() ? Action::scroll(point(.69, .563), -5) : Action{};
            }))
            throw ReadError{L"材料详情已关闭"};
        sleep(270);
    }
    throw ReadError{L"材料来源列表滚动未到达底部"};
}
Detail Screen::detail() {
    wait(L"材料详情", [](const Observation& v) { return v.detail() || v.choiceInfo().has_value(); });
    if (act([](const Observation& v) {
            if (v.detail())
                return Action{};
            const auto info = v.choiceInfo();
            return info ? Action::click(*info) : Action{};
        }))
        wait(L"已选材料详情", [](const Observation& v) { return v.detail(); });

    const auto start = io_.now();
    auto changed = start;
    Signature previous;
    bool settled = false;
    while (io_.now() - start < 3000) {
        auto image = read([](const Observation& v) {
            return v.detail() ? v.signature(ScanArea::detailHeader) : Signature{};
        });
        if (image.empty() || previous.empty() || difference(previous, image) >= 1.) {
            changed = io_.now();
            previous = std::move(image);
        } else if (io_.now() - changed >= 220) {
            settled = true;
            break;
        }
        sleep(70);
    }
    if (!settled)
        throw ReadError{L"材料名称和库存未稳定"};
    auto id = read([](const Observation& v) { return v.detail() ? v.detailIdentity() : std::nullopt; });
    if (!id || id->first.empty() || id->second < 0)
        throw ReadError{L"无法核对材料名称或精确库存"};
    Detail result{id->first, id->second, {}};
    readSources([&](const auto& rows) {
        for (const auto& row : rows) {
            if (row.external) {
                result.buildings.clear();
                return true;
            }
            if (row.enabled && !row.building.empty() &&
                std::find(result.buildings.begin(), result.buildings.end(), row.building) ==
                    result.buildings.end())
                result.buildings.push_back(row.building);
        }
        return false;
    });
    return result;
}
void Screen::openCard(const Card& card) {
    const auto located = locate(card);
    if (!act([&](const Observation& v) -> Action {
            if (!v.board())
                return {};
            for (const auto& c : v.cards(located.step))
                if (c.sameOrder(located))
                    return Action::click(c.material);
            return {};
        }))
        throw ReadError{L"打开材料时订单已发生变化：" + card.title};
}
void Screen::closeDetail() {
    if (!act([](const Observation& v) { return v.detail() ? Action::click(point(.823, .326)) : Action{}; }))
        throw ReadError{L"关闭材料详情前界面已变化"};
    wait(L"关闭材料详情",
         [](const Observation& v) { return v.board() || v.workshop() || v.choiceInfo().has_value(); });
    if (act([](const Observation& v) {
            return v.choiceInfo() ? Action::click(point(.822, .264)) : Action{};
        }))
        wait(L"返回制作配方", [](const Observation& v) { return v.workshop(); });
}
void Screen::enterBuilding(const std::wstring& item, const std::wstring& building) {
    wait(L"材料来源", [](const Observation& v) { return v.detail(); });
    if (act([](const Observation& v) {
            return v.detail() && v.sourceScroll() ? Action::scroll(point(.69, .563), 16) : Action{};
        }))
        sleep(260);
    bool opened = false;
    readSources([&](const auto& rows) {
        if (std::none_of(rows.begin(), rows.end(),
                         [&](const auto& r) { return r.enabled && r.building == building; }))
            return false;
        opened = act([&](const Observation& v) -> Action {
            const auto id = v.detail() ? v.detailIdentity() : std::nullopt;
            if (!id || id->first != item)
                throw ReadError{L"制作来源对应的材料已变化"};
            for (const auto& row : v.sources())
                if (row.enabled && row.building == building)
                    return Action::click({point(.744, 0).x, row.y});
            return {};
        });
        return opened;
    });
    if (!opened)
        throw ReadError{L"没有找到可用建筑：" + building};
    wait(
        L"打开" + building + L" · " + item,
        [&](const Observation& v) {
            return v.workshop() && v.workshopNames() == std::make_pair(building, item);
        },
        6000);
    expectedWorkshop_ = std::make_pair(building, item);
}
void Screen::openRoute(const Route& route) {
    board();
    for (const auto& hop : route.hops) {
        const auto info = openItem(route.card, hop.slot);
        if (info.name != hop.item ||
            std::find(info.buildings.begin(), info.buildings.end(), hop.building) == info.buildings.end())
            throw ReadError{L"材料来源已变化：" + hop.item};
        enterBuilding(hop.item, hop.building);
    }
}
void Screen::backToParent(const std::vector<Hop>& parent) {
    if (!act([&](const Observation& v) -> Action {
            if (!v.workshop())
                return {};
            return !parent.empty() && parent.size() <= 5
                       ? Action::click(point(.935, .183 + (parent.size() - 1) * .116))
                       : Action::key(0x1b);
        }))
        throw ReadError{L"返回上一级时制作界面已变化"};
    wait(L"返回上一级配方", [&](const Observation& v) {
        return parent.empty() ? v.board()
                              : v.workshop() && v.workshopNames() == std::make_pair(parent.back().building,
                                                                                    parent.back().item);
    });
    if (parent.empty())
        expectedWorkshop_.reset();
    else
        expectedWorkshop_ = std::make_pair(parent.back().building, parent.back().item);
}
} // namespace lite::orders
