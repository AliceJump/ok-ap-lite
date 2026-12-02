#include "option_editor.h"
#include <cmath>
#include <cwchar>

namespace lite {
std::optional<int> parseOptionNumber(const OptionSpec& spec, const wchar_t* text) {
    wchar_t* end{};
    const double value = std::wcstod(text, &end);
    if (end == text)
        return {};
    while (*end == L' ' || *end == L'\t')
        ++end;
    const double scaled = value * spec.divisor;
    if (*end || !std::isfinite(scaled) || scaled < spec.min || scaled > spec.max ||
        std::abs(scaled - std::round(scaled)) > 1e-7)
        return {};
    return static_cast<int>(std::lround(scaled));
}

std::wstring optionTextLineEndings(const std::wstring& s, bool windows) {
    std::wstring out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != L'\r' && s[i] != L'\n') {
            out += s[i];
            continue;
        }
        if (s[i] == L'\r' && i + 1 < s.size() && s[i + 1] == L'\n')
            ++i;
        if (windows)
            out += L'\r';
        out += L'\n';
    }
    return out;
}
} // namespace lite
