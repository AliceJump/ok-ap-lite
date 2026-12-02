#pragma once
#include "accounts.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace lite::daily {
HWND showAccountsWindow(HWND owner, AccountStore& store, const DailyOptions& defaults,
                        const CommissionOptions& commission, const ClaimOptions& claim, bool editList = false);
HWND accountsWindow();
void refreshAccountsWindow(const DailyOptions& defaults,const CommissionOptions& commission,const ClaimOptions& claim);
} // namespace lite::daily
