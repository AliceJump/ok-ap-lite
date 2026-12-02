#pragma once
#include "options.h"

#include <filesystem>
#include <memory>

namespace lite::daily {
struct AccountOverrides {
    std::optional<bool> home, commission, claim, gameAuto, deleteReadMail;
    std::optional<std::wstring> stage;
};
struct Account {
    std::wstring id, username;
    AccountOverrides overrides;
};
struct ListChanges {
    unsigned valid{}, invalid{}, created{}, reused{};
};
std::filesystem::path dataDirectory();
class AccountStore {
  public:
    explicit AccountStore(std::filesystem::path file = {});
    ~AccountStore();
    AccountStore(const AccountStore&) = delete;
    AccountStore& operator=(const AccountStore&) = delete;
    bool load();
    const std::wstring& listText() const;
    const std::vector<Account>& accounts() const; // includes accounts with saved overrides outside the list
    std::vector<Account> ordered() const;         // only configured rounds, in the original order
    bool setList(std::wstring_view text, ListChanges* result = nullptr);
    bool setOverrides(std::wstring_view accountId, const AccountOverrides& values);
    bool clearOverrides(std::wstring_view accountId);
    const std::wstring& error() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite::daily
