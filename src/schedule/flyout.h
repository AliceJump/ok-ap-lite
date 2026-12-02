#pragma once
#include "schedule.h"
#include "../tray_details.h"

namespace lite::schedule {
class Flyout {
public:
    explicit Flyout(Backend& backend) : backend_(backend) {}
    bool children(int parent,std::vector<TrayDetailRow>& rows);
    bool activate(int row);
    bool commit(int row,const std::wstring& input,std::wstring& error);
private:
    struct Item { Entry plan; int row; };
    const Item* selected() const;
    bool reload(const std::wstring& selectKey={},const std::wstring& selectGroup={});
    bool save(const Timing& timing,std::wstring& error);
    Backend& backend_;
    std::vector<Item> items_;
    Timing draft_{};
    int selectedRow_{}, nextRow_=11000, pendingRemoval_{};
    std::size_t firstVisible_{};
    bool loaded_{}, creating_{};
    std::wstring feedback_;
};
} // namespace lite::schedule
