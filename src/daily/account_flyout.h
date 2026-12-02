#pragma once
#include "../tray_details.h"
#include "accounts.h"
#include <array>
#include <cstdint>
#include <utility>

namespace lite {
struct PanelCommands;
struct TaskOptions;
} // namespace lite

namespace lite::daily {
// Constructed only for the advanced tray's account menu. The account/store and
// option IDs stay stable across nested hover panes and inline field commits.
class AccountFlyout {
  public:
    explicit AccountFlyout(AccountStore& store) : store_(store) {}
    void update(const TaskOptions& options, const PanelCommands& commands);
    bool children(int parent, std::vector<TrayDetailRow>& out);
    bool activate(int row);
    bool commit(int row, const std::wstring& value, std::wstring& error);
    TrayMenuProvider provider();
    bool takeChanged() { return std::exchange(changed_, false); }
    const std::wstring& error() const { return error_; }

  private:
    AccountStore& store_;
    AccountSection section_ = AccountSection::daily;
    std::wstring selected_, error_;
    std::array<bool, 5> defaults_{};
    std::wstring defaultStage_;
    std::array<unsigned, 4> missing_{};
    std::array<bool, 4> locked_{};
    unsigned missingRuntime_{};
    bool listLocked_{}, centerPage_{true}, changed_{};
    std::size_t page_{}, pages_{1};
    std::vector<std::pair<int, std::wstring>> shown_;

    const Account* selected() const;
    void reconcile();
    bool fieldWritable(int field) const;
    bool groupWritable() const;
    bool saved(bool success);
    void accountChoices(std::vector<TrayDetailRow>& out);
};
} // namespace lite::daily
