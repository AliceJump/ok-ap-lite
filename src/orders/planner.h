#pragma once
#include "model.h"
#include <functional>

namespace lite::orders {
Quantity count(const Stock& values, const std::wstring& name);
Plan planOrders(const std::vector<Order>& orders, const Stock& stock, const Recipes& recipes,
                std::set<std::wstring>* missingRecipes = nullptr,
                const std::function<void()>& checkpoint = {});
std::vector<Batch> allocateBuildings(const Stock& jobs, const Stock& stock, const Recipes& recipes,
                                     std::set<std::wstring> idle);
} // namespace lite::orders
