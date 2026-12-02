#pragma once

#include <array>
#include <complex>
#include <vector>

namespace lite::rhythm {

// Normalized correlation of the learnt 49px glyph. OpenCV's CCOEFF_NORMED
// denominator is the standard deviation of the current search window. One
// frequency transform of each image tile is shared by all three colours.
constexpr int glyphSize = 49;
struct Glyph { std::vector<std::complex<float>> spectrum; float norm{}; };
using GlyphSet = std::array<Glyph, 3>;

void learnGlyph(Glyph& glyph, const std::vector<float>& high, int width, int x, int y);
std::array<std::vector<float>, 3> matchGlyphs(const GlyphSet& glyphs, const std::vector<float>& high,
                                             int width, int height);
std::vector<float> highPass(const std::vector<unsigned char>& gray, int width, int height);

} // namespace lite::rhythm
