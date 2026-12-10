#pragma once

namespace lite::jobs {
// Public numeric task arguments (1-6).
enum Number : int {
    daily = 1, home, commission, claim, homeOrders, runRoute
};
constexpr bool valid(int n) { return n >= daily && n <= runRoute; }
}
