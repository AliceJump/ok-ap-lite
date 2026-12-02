#pragma once
#include "../vision.h"
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace lite::orders {
enum class Tier { normal, intermediate, advanced };
struct Card {
    std::wstring title;
    Tier tier{};
    int column{}, total{};
    bool ready{};
    Point material{}, submit{};
    int step{};
    bool sameOrder(const Card& other) const {
        return title == other.title && tier == other.tier && column == other.column && total == other.total;
    }
};
struct Detail {
    std::wstring name;
    int owned{};
    std::vector<std::wstring> buildings;
};
struct Ingredient {
    Point point{};
    int cost{};
    std::wstring displayedStock;
};
struct QueueSlot {
    int y{}, done{}, total{};
};
struct SourceRow {
    std::wstring building;
    int y{};
    bool enabled{}, external{};
};

using Quantity = std::int64_t;
using Stock = std::map<std::wstring, Quantity>;
using Inputs = std::vector<std::pair<std::wstring, int>>;
struct Recipe {
    Inputs inputs;
    std::vector<std::wstring> buildings;
};
using Recipes = std::map<std::wstring, Recipe>;
struct Order {
    std::size_t card{};
    std::wstring item;
    int total{};
};
struct Batch {
    std::wstring building, item;
    Quantity quantity{};
};
struct Plan {
    std::vector<std::size_t> cards;
    Stock jobs;
};
struct Hop {
    std::wstring item, building;
    int slot = -1;
}; // -1 opens the card's material
struct Route {
    Card card;
    std::vector<Hop> hops;
};
struct ReadError {
    std::wstring message;
};
} // namespace lite::orders
