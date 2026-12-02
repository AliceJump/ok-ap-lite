#pragma once
#include "../diagnostics/options.h"
#include "../treasure.h"
#include "round.h"
#include <optional>
#include <string>
#include <string_view>

namespace lite::notices {
struct Message {
    std::wstring title, body;
    bool warning{}, transient{};
};
class Events {
public:
    std::optional<Message> start(unsigned serial, int job, const diagnostics::Options& options);
    std::optional<Message> finish(unsigned serial, int job, bool failed, std::wstring_view status);
    std::optional<Message> round(unsigned serial, const Round& result);
    std::optional<Message> report(unsigned serial, std::wstring_view issue);
    std::optional<Message> treasure(TreasureEvent event, const std::vector<Rect>* bands);
    void resetTreasure() { previous_ = TreasureEvent::none; }
private:
    unsigned started_{}, ended_{}, round_{}, reported_{};
    TreasureEvent previous_{};
};
} // namespace lite::notices
