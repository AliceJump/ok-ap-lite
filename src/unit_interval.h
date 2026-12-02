#pragma once
#include <cfenv>
#include <clocale>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <iterator>
#include <limits>
#include <optional>
#include <string>

namespace lite::unit_interval {
class NearestRounding {
public:
    NearestRounding() : previous_(std::fegetround()) {
        ready = previous_ == FE_TONEAREST || (previous_ != -1 && std::fesetround(FE_TONEAREST) == 0);
    }
    ~NearestRounding() {
        if (ready && previous_ != FE_TONEAREST) std::fesetround(previous_);
    }
    NearestRounding(const NearestRounding&) = delete;
    NearestRounding& operator=(const NearestRounding&) = delete;
    bool ready{};
private:
    int previous_;
};
inline _locale_t numericLocale() {
    struct Invariant {
        _locale_t value = _create_locale(LC_NUMERIC, "C");
        ~Invariant() { if (value) _free_locale(value); }
    };
    static const Invariant locale;
    return locale.value;
}

inline bool equal(double left, double right) {
    return left == right && (left != 0 || std::signbit(left) == std::signbit(right));
}

inline std::optional<double> parse(const std::wstring& text) {
    const auto locale = numericLocale();
    if (!locale) return {};
    const NearestRounding rounding;
    if (!rounding.ready) return {};
    wchar_t* end{};
    const double number = _wcstod_l(text.c_str(), &end, locale);
    if (end == text.c_str() || end != text.c_str() + text.size() ||
        !std::isfinite(number) || number < 0 || number > 1)
        return {};
    return number;
}

inline std::optional<std::wstring> format(double value) {
    const auto locale = numericLocale();
    if (!locale || !std::isfinite(value) || value < 0 || value > 1) return {};
    const NearestRounding rounding;
    if (!rounding.ready) return {};
    wchar_t text[48]{};
    // Keep common probabilities readable, while retaining all bits of unusual values.
    for (int digits = 1; digits <= std::numeric_limits<double>::max_digits10; ++digits) {
        if (_swprintf_s_l(text, std::size(text), L"%.*g", locale, digits, value) <= 0) return {};
        if (equal(_wcstod_l(text, nullptr, locale), value)) return text;
    }
    return {};
}
} // namespace lite::unit_interval
