#pragma once
#include "../vision.h"
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lite::orders {
enum class Tier { normal, intermediate, advanced };
using Quantity = std::int64_t;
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
struct ReadError {
    std::wstring message;
};
struct Ingredient {
    Point point{};
    std::optional<int> cost;
    std::wstring displayedStock;
    std::wstring merged;
    int unitCost(int owned) const {
        if (cost)
            return *cost;
        // Bound only inferred per-unit costs. A whole batch can need more than 999.
        const std::wstring prefix = std::to_wstring(owned);
        if (merged.size() <= prefix.size() || merged.compare(0, prefix.size(), prefix) != 0)
            throw ReadError{L"无法核对配方材料的单份用量"};
        const std::wstring_view required = std::wstring_view(merged).substr(prefix.size());
        if (required.empty() || required.size() > 3 || required[0] < L'1' || required[0] > L'9')
            throw ReadError{L"无法核对配方材料的单份用量"};
        int value = 0;
        for (wchar_t c : required) {
            if (c < L'0' || c > L'9')
                throw ReadError{L"无法核对配方材料的单份用量"};
            value = value * 10 + (c - L'0');
        }
        return value;
    }
    bool matchesCost(Quantity expected, std::optional<int> owned = {}) const {
        if (expected <= 0)
            return false;
        if (cost)
            return *cost == expected;
        if (owned)
            return merged == std::to_wstring(*owned) + std::to_wstring(expected);
        // A suffix is provisional until the material popup confirms the prefix.
        const std::wstring suffix = std::to_wstring(expected);
        return merged.size() > suffix.size() &&
               merged.compare(merged.size() - suffix.size(), suffix.size(), suffix) == 0;
    }
};
struct QueueSlot {
    int y{}, done{}, total{};
};
struct SourceRow {
    std::wstring building;
    int y{};
    bool enabled{}, external{};
};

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
} // namespace lite::orders
