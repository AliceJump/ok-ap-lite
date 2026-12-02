#pragma once
#include "project.h"
#include "../../local_files.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace lite::diagnostics::templates {
using daily::json::Value;
using Type = Value::Type;
int numericId(const Value&, const wchar_t* key);
const Value* record(const Value& array, int id);
std::wstring sourceName(const Value& image);
std::wstring categoryName(const Value& categories, int id);
std::optional<Rect> geometry(const Value& annotation);
bool inside(Rect, int width, int height);
bool readBytes(const fs::path&, std::optional<std::string>&);
bool ordinary(const fs::path&, bool directory);
bool fail(std::wstring& error, const wchar_t* message);

class ProjectLock {
public:
    explicit ProjectLock(const fs::path& root);
    ~ProjectLock();
    explicit operator bool() const { return locked_; }
    ProjectLock(const ProjectLock&) = delete;
    ProjectLock& operator=(const ProjectLock&) = delete;

private:
    HANDLE mutex_{};
    bool locked_{};
};
} // namespace lite::diagnostics::templates
