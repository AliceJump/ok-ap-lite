#pragma once
#include "../vision.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace lite::route {

struct HuntView {
    static constexpr int kWidth = 960;
    static constexpr int kHeight = 540;
    int width = kWidth;
    int height = kHeight;
    std::vector<std::uint32_t> bgra;

    explicit operator bool() const { return width == kWidth && height == kHeight && bgra.size() == kWidth * kHeight; }
    std::uint32_t at(int x, int y) const { return bgra[static_cast<std::size_t>(y) * width + x]; }
};

struct MarkerPoint {
    int x{};
    int y{};
    bool operator==(const MarkerPoint& o) const { return x == o.x && y == o.y; }
};

class ShinyCnn {
  public:
    bool load(const std::filesystem::path& path);
    void reset();
    explicit operator bool() const { return !layers_.empty(); }
    // Detects verified shiny Kibo markers (minimap first, then field) in 960x540 coordinates.
    std::vector<MarkerPoint> detect(const Image& frame) const;

  private:
    struct Layer {
        int inC{}, outC{}, k{}, stride{}, pad{}, dilation{};
        bool relu{};
        std::vector<float> bias;
        std::vector<float> weight; // [k*k*inC][outC] for contiguous SSE2 inner loops
    };
    void inferHeatmap(const float* inNHWC, int inW, int inH, std::vector<float>& out, int& outW, int& outH) const;
    float verificationScore(const std::uint32_t* bgra, int imgW, int imgH, int cx, int cy) const;
    void badgePeaks(const std::uint32_t* bgra, int imgW, int imgH, bool minimap,
                    std::vector<std::pair<double, double>>& accepted) const;
    std::vector<Layer> layers_;
};

HuntView makeHuntView(const Image& frame);
HuntView makeHuntView(Reader& reader);

bool hasKiboTargetLock(const HuntView& view);
bool hasKiboTargetLock(const Image& frame);
bool hasKiboTargetLock(Reader& reader);

std::vector<MarkerPoint> specialKiboMarkers(const HuntView& view);
bool shinyBadgeRim(const HuntView& view, int x, int y);
bool isPartySlotFalsePositive(int x, int y, const std::array<double, 3>& contrasts);
Rect markerDistanceBox(int x, int y);

} // namespace lite::route
