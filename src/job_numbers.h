#pragma once

namespace lite::jobs {
// Public numeric task arguments follow the upstream onetime_tasks list.
enum Number : int {
    daily = 1, home, commission, claim, homeOrders, runRoute,
    screenshot, interaction, bands, navigation, teleport
};
// Protocol 2 peers used 5..8 for the four original diagnostics; Protocol 3 used 6..10.
constexpr int fromLegacy(int n) { return n <= claim ? n : (n <= 8 ? n + 2 : 0); }
constexpr int toLegacy(int n) { return n <= claim ? n : (n >= screenshot && n <= navigation ? n - 2 : 0); }
constexpr int fromProtocol3(int n) { return n <= homeOrders ? n : (n <= 10 ? n + 1 : 0); }
constexpr int toProtocol3(int n) { return n <= homeOrders ? n : (n >= screenshot && n <= teleport ? n - 1 : 0); }
constexpr bool valid(int n) { return n >= daily && n <= teleport; }
constexpr bool debug(int n) { return n >= screenshot && n <= teleport; }
}
