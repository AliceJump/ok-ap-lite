#include "player.h"

using namespace lite::jenga;
#define OKAP_EXPORT extern "C" __declspec(dllexport)

OKAP_EXPORT void* okap_jenga_player_create() noexcept {
    try {
        return new Player;
    } catch (...) {
        return nullptr;
    }
}

OKAP_EXPORT void okap_jenga_player_destroy(void* p) noexcept { delete static_cast<Player*>(p); }

OKAP_EXPORT int okap_jenga_player_update(void* p, const Observation* observation, double observed, double now,
                                         double inputLead, Prediction* prediction, double* pixelsPerUnit) noexcept {
    if (!p || !prediction || !pixelsPerUnit) return -1;
    try {
        auto& player = *static_cast<Player*>(p);
        const auto ready = player.update(observation, observed, now, inputLead);
        *pixelsPerUnit = player.scale();
        if (!ready) return 0;
        *prediction = *ready;
        return 1;
    } catch (...) {
        return -1;
    }
}

OKAP_EXPORT void okap_jenga_player_release(void* p, double now, const Piece* piece) noexcept {
    if (p && piece) static_cast<Player*>(p)->released(now, *piece);
}

OKAP_EXPORT void okap_jenga_player_confirm(void* p) noexcept {
    if (p) static_cast<Player*>(p)->confirm();
}
