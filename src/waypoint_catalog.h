#pragma once
#include <iterator>
#include <string_view>

namespace lite::waypoints {
struct Destination { const wchar_t* key; const wchar_t* name; const wchar_t* area; };
// Only labels and stable IDs are needed in the menu; terrain stays in the map component.
inline constexpr Destination destinations[]{
#include "map_waypoints.inc"
};
inline int indexOf(std::wstring_view key) {
    for (std::size_t i = 0; i < std::size(destinations); ++i)
        if (key == destinations[i].key) return static_cast<int>(i);
    return -1;
}
} // namespace lite::waypoints
