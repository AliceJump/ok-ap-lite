#pragma once
#include "plan.h"
#include <windows.h>

namespace lite::upstream {
// Pin each existing ancestor while accessing the leaf. Never follow directory
// junctions or symbolic links accidentally included in an old user_data tree.
class LockedPath {
public:
    LockedPath(const fs::path& path, bool directory, bool createDirectories = false);
    ~LockedPath();
    LockedPath(const LockedPath&) = delete;
    bool valid{}, present{};
    HANDLE file = INVALID_HANDLE_VALUE;

private:
    std::vector<HANDLE> handles_;
};
} // namespace lite::upstream
