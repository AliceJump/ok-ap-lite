#pragma once

namespace lite::jobs {
// Public numeric task arguments (1-8).
enum Number : int {
    daily = 1, home, commission, claim, homeOrders, runRoute, homeMill, runPatrol
};
constexpr bool valid(int n) { return n >= daily && n <= runPatrol; }
}
