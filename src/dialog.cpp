#include "dialog.h"

#include "text_button.h"

#include <cwctype>
#include <initializer_list>
#include <string>

namespace lite {
namespace {

// 1920x1080 versions of SkipDialogTask's boxes, including the wide Japanese text.
constexpr Rect storyBox{1083, 770, 430, 56};
constexpr Rect closeBox{791, 836, 333, 53};
// Centered row: translations shift the checkbox horizontally inside [0.36, 0.48].
constexpr Rect rememberBox{691, 537, 231, 35};
constexpr Rect confirmBox{1105, 641, 43, 45};
constexpr Rect skipPromptBox{518, 478, 884, 64};
// Generic system prompt panel (centered 960x260) confirm button and remember checkbox bands.
constexpr Rect confirmButtonBand{422, 559, 1075, 143};
constexpr Rect rememberCheckboxBand{835, 521, 115, 68};

constexpr auto storyStyle = darkTextButton(.15,.85,.70);
constexpr TextButtonStyle closeStyle{{0,0,200,180,25,255},{84,40,34,96,68,52},.30,.70,.75,1.2};

std::wstring toLowerAscii(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t& ch : out)
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch + (L'a' - L'A'));
    return out;
}

bool isWordChar(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_';
}

bool hasBoundedGap(std::wstring_view s, std::size_t gapStart, std::size_t gapEnd, std::size_t maxCodePoints) {
    std::size_t count = 0;
    for (std::size_t i = gapStart; i < gapEnd; ++i) {
        const wchar_t ch = s[i];
        if (ch == L'\n' || ch == L'\r') return false;
        if (ch >= 0xDC00u && ch <= 0xDFFFu) continue;
        if (++count > maxCodePoints) return false;
    }
    return true;
}

bool hasPair(std::wstring_view s, std::initializer_list<const wchar_t*> firsts,
             std::initializer_list<const wchar_t*> seconds, std::size_t maxGap,
             bool firstEndBoundary = false, bool secondWordBounds = false) {
    for (const wchar_t* firstPtr : firsts) {
        const std::wstring_view first(firstPtr);
        for (std::size_t pos = s.find(first); pos != std::wstring_view::npos; pos = s.find(first, pos + 1)) {
            const std::size_t afterFirst = pos + first.size();
            if (firstEndBoundary && afterFirst < s.size() && isWordChar(s[afterFirst])) continue;
            for (const wchar_t* secondPtr : seconds) {
                const std::wstring_view second(secondPtr);
                for (std::size_t hit = s.find(second, afterFirst); hit != std::wstring_view::npos;
                     hit = s.find(second, hit + 1)) {
                    if (!hasBoundedGap(s, afterFirst, hit, maxGap)) break;
                    if (secondWordBounds) {
                        if (hit > 0 && isWordChar(s[hit - 1])) continue;
                        const std::size_t afterSecond = hit + second.size();
                        if (afterSecond < s.size() && isWordChar(s[afterSecond])) continue;
                    }
                    return true;
                }
            }
        }
    }
    return false;
}

std::optional<Point> skipPopupTarget(Reader& reader) {
    auto confirm = findTemplate(reader, "confirm_button_2", confirmBox);
    if (!confirm) return {};
    if (auto unchecked = findTemplate(reader, "dialog_remember_uncheck", rememberBox))
        return unchecked;
    if (findTemplate(reader, "dialog_remember_check", rememberBox))
        return confirm;
    return {};
}

std::optional<Point> confirmPopupTarget(Reader& reader) {
    auto confirm = findTemplate(reader, "confirm_button_2", confirmButtonBand);
    if (!confirm) confirm = findTemplate(reader, "confirm_button_3", confirmButtonBand);
    if (!confirm) return {};
    if (!findTemplate(reader, "dialog_remember_check", rememberCheckboxBand)) {
        if (auto unchecked = findTemplate(reader, "dialog_remember_uncheck", rememberCheckboxBand))
            return unchecked;
    }
    return confirm;
}

bool isOpenSkipPopup(Reader& reader, CollectionRecognizer* ocr, CollectionLanguage language) {
    if (!ocr) return false;
    const Image crop = reader.read(skipPromptBox);
    if (!crop) return false;
    const OcrResult result = ocr->read(crop, language);
    if (result.status != OcrStatus::ready) return false;
    std::wstring combined;
    for (const auto& line : result.lines) {
        if (matchesSkipStoryPrompt(line.text)) return true;
        combined += line.text;
    }
    return matchesSkipStoryPrompt(combined);
}

} // namespace

bool matchesSkipStoryPrompt(std::wstring_view text) {
    if (text.empty()) return false;
    if (hasPair(text, {L"跳过"}, {L"剧情"}, 6)) return true;
    if (hasPair(text, {L"跳過"}, {L"劇情"}, 6)) return true;
    if (hasPair(text, {L"ストーリー", L"シナリオ", L"ムービー"}, {L"スキップ"}, 12)) return true;
    if (hasPair(text, {L"스토리", L"장면"}, {L"건너뛰", L"스킵"}, 12)) return true;
    const std::wstring lower = toLowerAscii(text);
    if (hasPair(lower, {L"skip"}, {L"story", L"scene", L"cutscene"}, 24, true, true)) return true;
    if (hasPair(lower, {L"omitir", L"saltar"}, {L"historia", L"escena"}, 24)) return true;
    return false;
}

std::optional<Point> dialogStep(Reader& reader, DialogState& state, std::uint64_t now,
                                CollectionRecognizer* ocr, CollectionLanguage language, bool confirmPopup) {
    if (now < state.nextCheck) return {};
    const bool sameSession = now < state.dialogUntil && now < state.sessionLimit;
    if (auto skip = findTemplate(reader, "skip_dialog")) {
        if (!sameSession) state.sessionLimit = now + 5000;
        state.dialogUntil = now + 1000;
        state.nextCheck = now + 150;
        return skip;
    }

    if (sameSession) {
        if (auto target = skipPopupTarget(reader)) {
            state.dialogUntil = now + 1000;
            state.nextCheck = now + 500;
            return target;
        }
        auto confirm = findTextButton(reader, storyBox, storyStyle);
        if (confirm) {
            state.dialogUntil = now + 1000;
            state.nextCheck = now + 150;
        }
        return confirm;
    }

    if (auto target = skipPopupTarget(reader)) {
        if (isOpenSkipPopup(reader, ocr, language)) {
            state.sessionLimit = now + 5000;
            state.dialogUntil = now + 1000;
            state.nextCheck = now + 500;
            return target;
        }
    }

    auto tutorial = findTextButton(reader, closeBox, closeStyle);
    if (!tutorial) tutorial = findTemplate(reader, "tutorial_arrow_right");
    if (tutorial) {
        state.nextCheck = now + 150;
        return tutorial;
    }

    if (confirmPopup) {
        if (auto target = confirmPopupTarget(reader)) {
            state.nextCheck = now + 200;
            return target;
        }
    }
    return {};
}

} // namespace lite
