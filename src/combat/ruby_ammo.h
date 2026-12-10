#pragma once
#include "../vision.h"
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace lite::combat {

// Optional external text recognizer receiving a black-on-white BGR32 padded glyph image.
using AmmoRecognizer = std::function<std::pair<std::string, float>(const Image&)>;

// Read Ruby's 0..12 side ammo counter from a 1920x1080 logical frame.
// Returns std::nullopt when obscured or unreadable.
std::optional<int> readRubyAmmo(Reader& reader, const AmmoRecognizer& recognize = {});

} // namespace lite::combat
