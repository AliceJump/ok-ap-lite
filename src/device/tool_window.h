#pragma once

#include "launcher.h"
#include "../vision.h"

namespace lite::device {
struct InteractionTarget {
    GameWindow game, receiver;
    POINT origin{};
    bool child() const { return game && receiver && game.hwnd != receiver.hwnd; }
    explicit operator bool() const { return game && receiver; }
    bool sameReceiver() const;
    bool current(bool requireForeground = true, bool requireGeometry = true) const;
    // Normalized coordinates refer to the *captured receiver*, never to its parent.
    bool locate(Point normalized, POINT& client, POINT& screen, bool requireForeground) const;
};
InteractionTarget findInteractionTarget(HWND game);
bool hasInteractionChild(HWND game);
} // namespace lite::device
