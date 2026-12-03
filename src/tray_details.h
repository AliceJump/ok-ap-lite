#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace lite {
enum class TrayRowKind { action, branch, toggle, choice, text, number };
struct TrayDetailRow {
    int id{};
    TrayRowKind kind=TrayRowKind::action;
    std::wstring label, value, help;
    bool checked{}, disabled{}, hasImage{}, multiline{};
    std::uint8_t badge{};
};
// Live provider owned by the host. Its stable IDs start at 4000. Text fields
// use value verbatim. For a commit failure, return false and set error.
struct TrayMenuProvider {
    void* context{};
    bool (*children)(void*,int parentRow,std::vector<TrayDetailRow>& out){};
    bool (*activate)(void*,int rowId){};
    bool (*commit)(void*,int rowId,const std::wstring& value,std::wstring& error){};
    const std::uint32_t* (*image)(void*,int rowId,int& width,int& height){};
    void (*closed)(void*){};
};
void setTrayMenuProvider(TrayMenuProvider provider);
bool showTrayManagementRow(int row);
bool showTrayComponentActions(int row);
} // namespace lite
