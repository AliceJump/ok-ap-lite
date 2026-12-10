#pragma once
#include "runtime.h"

namespace lite::daily {
class Navigation {
public:
    Tick go(Frame& frame, Page destination, std::uint64_t now, unsigned timeoutMs = 30000,
            unsigned settleMs = 1500);
    Tick ensureMain(Frame& frame,std::uint64_t now,bool alreadyLoggedIn,
                    unsigned timeoutMs=90000,bool allowEscape=true);
    void reset() { *this = {}; }
    static bool visible(Frame& frame, Page page);
    static const wchar_t* name(Page page);
private:
    Tick advance(Frame&,Page,std::uint64_t,unsigned,unsigned,bool,bool,bool);
    Page destination_ = Page::unknown;
    std::uint64_t started_{}, next_{}, lastMain_{};
    std::optional<std::uint64_t> unknownSince_, mainSince_;
    bool settlingLogin_{}, awaitingReward_{};
};
} // namespace lite::daily
