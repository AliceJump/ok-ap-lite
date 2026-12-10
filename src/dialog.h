#pragma once

#include "vision.h"
#include "collection/ocr.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace lite {

struct DialogState {
    std::uint64_t nextCheck = 0;
    std::uint64_t dialogUntil = 0;
    std::uint64_t sessionLimit = 0;
};

bool matchesSkipStoryPrompt(std::wstring_view text);
// The caller delivers at most one click per step, then supplies a fresh frame.
std::optional<Point> dialogStep(Reader& reader, DialogState& state, std::uint64_t now,
                                CollectionRecognizer* ocr = nullptr,
                                CollectionLanguage language = CollectionLanguage::zhCN,
                                bool confirmPopup = false);

} // namespace lite
