#pragma once

namespace lite::jobs {
// Public numeric task arguments follow the upstream onetime_tasks list.
enum Number : int {
    daily = 1, home, commission, claim, homeOrders,
    screenshot, interaction, bands, navigation, teleport
};
// Protocol 2 peers used 5..8 for the four original diagnostics.
constexpr int fromLegacy(int n) { return n<=claim ? n : (n<=8 ? n+1 : 0); }
constexpr int toLegacy(int n) { return n<=claim ? n : (n>=screenshot && n<=navigation ? n-1 : 0); }
constexpr bool valid(int n) { return n >= daily && n <= teleport; }
constexpr bool debug(int n) { return n >= screenshot && n <= teleport; }
}
