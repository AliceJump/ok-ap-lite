#include "catalog.h"
#include "../orders/names.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>

namespace lite::map {
namespace {
std::wstring normalized(const std::wstring& text) {
    if (text.empty())
        return {};
    static const auto module = LoadLibraryExW(L"normaliz.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using Normalize = int(WINAPI*)(NORM_FORM, LPCWSTR, int, LPWSTR, int);
    static const auto normalize =
        module ? reinterpret_cast<Normalize>(reinterpret_cast<void*>(GetProcAddress(module, "NormalizeString")))
               : nullptr;
    std::wstring n = text;
    if (normalize) {
        const int length = normalize(NormalizationKC, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (length > 0) {
            std::wstring converted(length, 0);
            int used =
                normalize(NormalizationKC, text.data(), static_cast<int>(text.size()), converted.data(), length);
            if (used > 0) {
                converted.resize(used);
                n = std::move(converted);
            }
        }
    }
    n = orders::names::simplify(n);
    const int count = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, n.data(), static_cast<int>(n.size()),
                                    nullptr, 0, nullptr, nullptr, 0);
    if (count > 0) {
        std::wstring lower(count, 0);
        if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, n.data(), static_cast<int>(n.size()),
                          lower.data(), count, nullptr, nullptr, 0))
            n = std::move(lower);
    }
    std::vector<WORD> types(n.size());
    if (!GetStringTypeW(CT_CTYPE1, n.data(), static_cast<int>(n.size()), types.data()))
        return {};
    std::wstring result;
    for (std::size_t i = 0; i < n.size(); ++i)
        if (types[i] & (C1_ALPHA | C1_DIGIT))
            result += n[i];
    return result;
}
// Gestalt pattern matching, as used by difflib.SequenceMatcher on short game labels.
unsigned common(std::wstring_view a, std::wstring_view b) {
    if (a.empty() || b.empty())
        return 0;
    std::vector<unsigned> runs(b.size() + 1);
    std::size_t ai = 0, bi = 0;
    unsigned best = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        unsigned previous = 0;
        for (std::size_t j = 0; j < b.size(); ++j) {
            const unsigned old = runs[j + 1];
            runs[j + 1] = a[i] == b[j] ? previous + 1 : 0;
            previous = old;
            if (runs[j + 1] > best) {
                best = runs[j + 1];
                ai = i + 1 - best;
                bi = j + 1 - best;
            }
        }
    }
    if (!best)
        return 0;
    return best + common(a.substr(0, ai), b.substr(0, bi)) + common(a.substr(ai + best), b.substr(bi + best));
}
double similarity(const std::wstring& a, const std::wstring& b) {
    return a == b ? 1. : 2. * common(a, b) / (a.size() + b.size());
}
std::vector<std::wstring> keys(const std::vector<std::wstring>& values) {
    std::vector<std::wstring> result;
    for (const auto& raw : values) {
        auto v = normalized(raw);
        if (!v.empty())
            result.push_back(std::move(v));
    }
    return result;
}
} // namespace
std::optional<daily::TextHit> named(const std::vector<daily::TextHit>& hits,
                                    const std::vector<std::wstring>& names,
                                    const std::vector<std::wstring>& alternatives) {
    const auto targets = keys(names), others = keys(alternatives);
    double best = 0., second = 0.;
    const daily::TextHit* pick = nullptr;
    for (const auto& hit : hits) {
        auto text = normalized(hit.text);
        if (text.empty() || text.size() > 256 || std::find(others.begin(), others.end(), text) != others.end())
            continue;
        double score = 0.;
        for (const auto& target : targets)
            score = std::max(score, similarity(text, target));
        if (score < .83)
            continue;
        if (score < 1. && std::any_of(others.begin(), others.end(),
                                      [&](const auto& other) { return score - similarity(text, other) < .10; }))
            continue;
        if (score > best) {
            second = best;
            best = score;
            pick = &hit;
        } else
            second = std::max(second, score);
    }
    return pick && best - second >= .10 ? std::optional<daily::TextHit>{*pick} : std::nullopt;
}
} // namespace lite::map
