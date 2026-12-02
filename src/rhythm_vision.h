#pragma once

#include "vision.h"
#include "rhythm_player.h"
#include <array>
#include <memory>
#include <vector>

namespace lite::rhythm {

struct Layout {
    int width{}, height{};
    double scale{1}, offsetX{}, offsetY{}, legendX{};
};

class Detector {
public:
    Detector();
    ~Detector();
    Detector(const Detector&) = delete;
    Detector& operator=(const Detector&) = delete;
    // Normal game captures use Reader's 1920x1080 coordinate system. A
    // physical-pixel reader may also supply raw window dimensions.
    bool active(Reader& reader, int width = 1920, int height = 1080);
    std::vector<Note> detect(Reader& reader, std::vector<std::uint32_t>& band,
                             int width = 1920, int height = 1080);
    const std::optional<Layout>& layout() const { return layout_; }
private:
    struct Glyphs;
    std::unique_ptr<Glyphs> glyphs_;
    std::optional<Layout> layout_;
};

} // namespace lite::rhythm
