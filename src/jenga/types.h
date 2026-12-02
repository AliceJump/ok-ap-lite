#pragma once

#include <cstdint>

namespace lite::jenga {

enum class Kind : std::uint32_t { unknown, monkey, owl, rabbit };
enum class Result : std::uint32_t { none, perfect, good, miss };

struct Piece {
    double x{}, top{}, bottom{}, width{}, confidence{1};
    Kind kind{Kind::unknown};
};

struct Observation {
    Piece carried, tower, bird;
};

struct Prediction {
    double delay, scale, flight, error, margin, offset;
};

} // namespace lite::jenga
