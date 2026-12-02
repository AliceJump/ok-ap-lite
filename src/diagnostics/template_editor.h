#pragma once
#include <filesystem>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace lite::diagnostics {
// root contains the same ok_templates/ used by the manual screenshot action.
bool showTemplateEditor(HWND owner, const std::filesystem::path& root = {});
HWND templateEditorWindow();
} // namespace lite::diagnostics
