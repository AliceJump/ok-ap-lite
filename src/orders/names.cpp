#include "names.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <iterator>
#include <limits>

namespace lite::orders::names {
namespace {
using W = std::wstring_view;
struct BuildingPrefix {
    W prefix, separators;
};
struct IdleGap {
    W first, last;
};
struct Phrase {
    const wchar_t* source;
    const wchar_t* target;
};
#include "order_text.inc"

bool whitespace(wchar_t c) {
    return (c >= 9 && c <= 13) || (c >= 28 && c <= 32) || c == 0x85 || c == 0xa0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000;
}
std::wstring nfkc(W input) {
    if (input.empty() || input.size() > INT_MAX)
        return {};
    if (std::all_of(input.begin(), input.end(), [](wchar_t c) { return c < 128; }))
        return std::wstring(input);
    using Normalize = int(WINAPI*)(NORM_FORM, LPCWSTR, int, LPWSTR, int);
    static const auto normalize = [] {
        const auto lib = LoadLibraryExW(L"normaliz.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto address = lib ? GetProcAddress(lib, "NormalizeString") : nullptr;
        Normalize f{};
        static_assert(sizeof(f) == sizeof(address));
        std::memcpy(&f, &address, sizeof(f));
        return f;
    }();
    if (!normalize)
        return {};
    int n = normalize(NormalizationKC, input.data(), int(input.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring s(n, L'\0');
    n = normalize(NormalizationKC, input.data(), int(input.size()), s.data(), n);
    if (n < 0 && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        s.resize(-n);
        n = normalize(NormalizationKC, input.data(), int(input.size()), s.data(), int(s.size()));
    }
    if (n <= 0)
        return {};
    s.resize(n);
    return s;
}
char32_t pointAt(W s, std::size_t& i) {
    char32_t c = s[i++];
    if (c >= 0xd800 && c <= 0xdbff && i < s.size() && s[i] >= 0xdc00 && s[i] <= 0xdfff)
        c = 0x10000 + ((c - 0xd800) << 10) + (s[i++] - 0xdc00);
    return c;
}
void append(std::wstring& out, char32_t c) {
    if (c > 0xffff) {
        c -= 0x10000;
        out += wchar_t(0xd800 + (c >> 10));
        out += wchar_t(0xdc00 + (c & 1023));
    } else
        out += wchar_t(c);
}
template <class C, std::size_t N> char32_t mapChar(const C (&table)[N], char32_t c) {
    std::size_t first = 0, last = (N - 1) / 2;
    while (first < last) {
        const auto mid = first + (last - first) / 2;
        if (table[2 * mid] < c)
            first = mid + 1;
        else
            last = mid;
    }
    return first < (N - 1) / 2 && table[2 * first] == c ? table[2 * first + 1] : c;
}
bool same(W a, W b) {
    return a.size() == b.size() && (a.empty() || CompareStringOrdinal(a.data(), int(a.size()), b.data(),
                                                                      int(b.size()), TRUE) == CSTR_EQUAL);
}
template <std::size_t N> bool exact(W text, const W (&values)[N]) {
    return std::any_of(std::begin(values), std::end(values), [&](W v) { return same(text, v); });
}
std::size_t find(W label, W term, std::size_t from = 0) {
    if (term.empty())
        return W::npos;
    for (std::size_t i = from; i + term.size() <= label.size(); ++i)
        if (same(label.substr(i, term.size()), term))
            return i;
    return W::npos;
}
int digit(char32_t c) {
    if (c < 128)
        return c >= U'0' && c <= U'9' ? int(c - U'0') : -1;
    const auto end = std::upper_bound(std::begin(decimalZeros), std::end(decimalZeros), c);
    return end != std::begin(decimalZeros) && c - end[-1] < 10 ? int(c - end[-1]) : -1;
}
std::size_t runEnd(W s, std::size_t i) {
    while (i < s.size()) {
        auto next = i;
        if (digit(pointAt(s, next)) < 0)
            break;
        i = next;
    }
    return i;
}
} // namespace
std::wstring clean(W word) {
    auto result = nfkc(word);
    result.erase(std::remove_if(result.begin(), result.end(), whitespace), result.end());
    return result;
}
std::wstring simplify(W s) {
    std::wstring out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const auto current = s[i];
        auto p = std::lower_bound(std::begin(phrases), std::end(phrases), current,
                                  [](const Phrase& e, wchar_t c) { return e.source[0] < c; });
        const auto old = i;
        for (; p != std::end(phrases) && p->source[0] == current; ++p) {
            const W name = p->source;
            if (s.substr(i, name.size()) == name) {
                out += p->target;
                i += name.size();
                break;
            }
        }
        if (old != i)
            continue;
        const auto c = pointAt(s, i);
        const auto bmp = c <= 0xffff ? mapChar(bmpPairs, c) : c;
        append(out, bmp != c ? bmp : mapChar(widePairs, c));
    }
    return out;
}
std::wstring item(W word) {
    return simplify(clean(word));
}
std::optional<Tier> tier(W label) {
    const auto k = clean(label);
    if (exact(k, normalLabels))
        return Tier::normal;
    if (exact(k, intermediateLabels))
        return Tier::intermediate;
    if (exact(k, advancedLabels))
        return Tier::advanced;
    return {};
}
bool idle(W label) {
    // The upstream anchored patterns run on the raw OCR queue label. Only the
    // two Korean terms permit an internal whitespace gap.
    if (!label.empty() && label.back() == L'\n')
        label.remove_suffix(1);
    if (exact(label, queue_idleLabels))
        return true;
    for (const auto& gap : idleGaps) {
        if (label.size() < gap.first.size() + gap.last.size() ||
            !same(label.substr(0, gap.first.size()), gap.first) ||
            !same(label.substr(label.size() - gap.last.size()), gap.last))
            continue;
        const auto middle = label.substr(gap.first.size(), label.size() - gap.first.size() - gap.last.size());
        if (std::all_of(middle.begin(), middle.end(), whitespace))
            return true;
    }
    return false;
}
bool external(W label) {
    return std::any_of(std::begin(external_sourceLabels), std::end(external_sourceLabels),
                       [&](W term) { return find(label, term) != W::npos; });
}
std::wstring building(W label) {
    for (const auto& source : buildingPrefixes) {
        for (auto i = find(label, source.prefix); i != W::npos; i = find(label, source.prefix, i + 1)) {
            auto start = i + source.prefix.size(), end = start;
            while (end < label.size() && (whitespace(label[end]) || source.separators.find(label[end]) != W::npos))
                ++end;
            if (end > start && end < label.size())
                return item(label.substr(end));
        }
    }
    return {};
}
std::optional<int> integer(W s) {
    if (s.empty())
        return {};
    int value = 0;
    for (std::size_t i = 0; i < s.size();) {
        const int d = digit(pointAt(s, i));
        if (d < 0 || value > (std::numeric_limits<int>::max() - d) / 10)
            return {};
        value = value * 10 + d;
    }
    return value;
}
std::optional<Ratio> ratio(W text) {
    const auto value = clean(text);
    const W s = value;
    const auto slash = s.find(L'/');
    if (slash == W::npos || !slash)
        return {};
    const auto total = integer(s.substr(slash + 1));
    if (!total || *total <= 0)
        return {};
    const W stock = s.substr(0, slash);
    W body = stock;
    if (W(L"KkMm万萬").find(body.back()) != W::npos)
        body.remove_suffix(1);
    if (body.empty())
        return {};
    for (std::size_t i = 0; i < body.size();) {
        const auto c = pointAt(body, i);
        if (c != L'.' && c != L',' && digit(c) < 0)
            return {};
    }
    return Ratio{std::wstring(stock), *total};
}
std::optional<int> orderedCount(W s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto end = runEnd(s, i);
        if (i == end) {
            pointAt(s, i);
            continue;
        }
        if (end < s.size() && s[end] == L'/') {
            const auto tail = runEnd(s, end + 1);
            if (tail > end + 1) {
                const auto n = integer(s.substr(i, end - i)), total = integer(s.substr(end + 1, tail - end - 1));
                return n && total && *n <= *total ? n : std::nullopt;
            }
        }
        i = end;
    }
    return {};
}
std::optional<int> trailingStock(std::wstring s) {
    s.erase(std::remove(s.begin(), s.end(), L','), s.end());
    for (std::size_t i = 0; i < s.size();) {
        const auto end = runEnd(s, i);
        if (end == i) {
            pointAt(s, i);
            continue;
        }
        if (end == s.size())
            return i && s[i - 1] == L'.' ? std::nullopt : integer(W(s).substr(i));
        i = end;
    }
    return {};
}
} // namespace lite::orders::names
