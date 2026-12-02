#pragma once
#include "options.h"

#include <filesystem>
#include <cstdint>
#include <functional>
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
enum class AccountSection { daily, commission, claim, home };
enum class ListEdit { include, exclude, earlier, later };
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
    // Inline list operations keep registry identity even when an account is outside the execution list.
    bool addListed(std::wstring_view username, std::wstring& selectedId);
    bool rename(std::wstring_view accountId, std::wstring_view username);
    bool changeListing(std::wstring_view accountId, ListEdit edit);
    bool editList(std::wstring_view text);
    bool setOverrides(std::wstring_view accountId, const AccountOverrides& values);
    bool changeOverrides(std::wstring_view accountId, const std::function<void(AccountOverrides&)>& edit);
    bool inheritTask(std::wstring_view accountId, AccountSection section);
    bool clearOverrides(std::wstring_view accountId);
    bool hasOverrides(std::wstring_view accountId) const;
    bool hasTaskOverrides(std::wstring_view accountId, AccountSection section) const;
    const std::wstring& error() const;
    std::uint64_t editRevision() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite::daily
