#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace lite::theme {

enum class ModeOverride { autoMode, dark, light };
enum class HeaderMode { ring, step };
enum class BorderStyle { marquee, dualMarquee, pulse, solid };
enum class SceneKind { clouds, fireflies, silk, custom, none };

struct PaletteOverrides {
    COLORREF surface{CLR_INVALID}, ink{CLR_INVALID}, hover{CLR_INVALID}, edge{CLR_INVALID}, muted{CLR_INVALID};
    COLORREF accent{CLR_INVALID}, ok{CLR_INVALID}, warn{CLR_INVALID}, error{CLR_INVALID}, idle{CLR_INVALID};
};

struct Config {
    std::wstring themePack;
    ModeOverride hudTheme{ModeOverride::autoMode};
    ModeOverride capsuleTheme{ModeOverride::autoMode};

    int maxMenuWidth{220};
    int minMenuWidth{114};
    bool showSqueezedBadge{false};

    HeaderMode headerMode{HeaderMode::ring};
    int ringHoverDelayMs{80};
    int ringAutoCenterMs{0};
    int headerTransitionMs{400};

    int idleFadeMs{4000};
    int idleAlpha{140};
    bool capsuleBlur{true};
    bool adaptiveTint{true};
    int capsuleTintAlpha{-1};
    BorderStyle borderRun{BorderStyle::marquee};
    BorderStyle borderJob{BorderStyle::dualMarquee};
    BorderStyle borderError{BorderStyle::pulse};
    float marqueeSpeed{0.34f};
    COLORREF marqueeHead{CLR_INVALID};
    COLORREF marqueeTail{CLR_INVALID};
    COLORREF jobHead{CLR_INVALID};
    COLORREF jobTail{CLR_INVALID};

    SceneKind runScene{SceneKind::clouds};
    SceneKind jobScene{SceneKind::fireflies};
    SceneKind idleScene{SceneKind::silk};
    std::wstring backdropImage;
    std::vector<std::uint32_t> backdropPixels;
    int backdropW{};
    int backdropH{};
    int particleCount{4};
    COLORREF particleColor{CLR_INVALID};
    float particleSpeed{1.0f};

    PaletteOverrides dark;
    PaletteOverrides light;
};

// Returns cached configuration from %LOCALAPPDATA%\ok-ap-lite\theme.ini
// (and optional themes/<pack>/theme.ini), reloading only on file change.
const Config& current();

// Non-destructively writes default theme.ini and built-in theme packs
// (sakura, neon, pearl) if missing under %LOCALAPPDATA%\ok-ap-lite.
void ensureDefaults();

// Returns 0=default, 1=sakura, 2=neon, 3=pearl for the active ThemePack.
int activePackIndex();

// Persists ThemePack in theme.ini (0..3) and reloads cached config.
bool selectThemePack(int index);

} // namespace lite::theme
