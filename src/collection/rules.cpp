#include "rules.h"
#include "ocr_fix.h"
#include "resources.h"
#define PCRE2_CODE_UNIT_WIDTH 16
#include "vendor/pcre2.h"

#include <algorithm>
#include <list>
#include <memory>
#include <mutex>

namespace lite {
namespace {
#define LITE_COLLECTION_RULES
#include "templates.inc"
#undef LITE_COLLECTION_RULES

bool space(wchar_t c) {
    WORD type{};
    return (c >= 0x1c && c <= 0x1f) || (GetStringTypeW(CT_CTYPE1, &c, 1, &type) && (type & C1_SPACE));
}
bool newline(wchar_t c) {
    return c == L'\r' || c == L'\n' || c == L'\v' || c == L'\f' || (c >= 0x1c && c <= 0x1e) || c == 0x85 ||
           c == 0x2028 || c == 0x2029;
}
bool comma(wchar_t c) {
    return std::wstring_view(L",，、､﹐﹑،").find(c) != std::wstring_view::npos;
}
std::wstring trimmed(std::wstring_view s) {
    while (!s.empty() && space(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && space(s.back()))
        s.remove_suffix(1);
    return std::wstring(s);
}
std::vector<std::wstring> splitRules(const std::wstring& text) {
    std::vector<std::wstring> out;
    std::size_t first = 0;
    int depth = 0;
    auto take = [&](std::size_t end) {
        auto item = trimmed(std::wstring_view(text).substr(first, end - first));
        if (!item.empty())
            out.push_back(std::move(item));
        first = end + 1;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const wchar_t c = text[i];
        if (newline(c)) {
            take(i);
            depth = 0;
            continue;
        }
        if (c == L'\\' && i + 1 < text.size() && !newline(text[i + 1])) {
            ++i;
            continue;
        }
        if (c == L'[') {
            auto j = i + 1;
            if (j < text.size() && text[j] == L'^')
                ++j;
            if (j < text.size() && text[j] == L']')
                ++j;
            for (; j < text.size() && !newline(text[j]); ++j) {
                if (text[j] == L'\\' && j + 1 < text.size())
                    ++j;
                else if (text[j] == L']') {
                    i = j;
                    break;
                }
            }
        } else if (c == L'{' && i + 1 < text.size()) {
            auto j = i + 1;
            while (j < text.size() && text[j] >= L'0' && text[j] <= L'9')
                ++j;
            if (j < text.size() && text[j] == L',') {
                ++j;
                while (j < text.size() && text[j] >= L'0' && text[j] <= L'9')
                    ++j;
                if (j < text.size() && text[j] == L'}')
                    i = j;
            }
        } else if (c == L'(' && text.compare(i, 3, L"(?#") == 0) {
            auto j = i + 3;
            for (; j < text.size() && !newline(text[j]); ++j) {
                if (text[j] == L'\\' && j + 1 < text.size())
                    ++j;
                else if (text[j] == L')') {
                    i = j;
                    break;
                }
            }
        } else if (c == L'(')
            ++depth;
        else if (c == L')')
            --depth;
        else if (comma(c) && depth == 0)
            take(i);
    }
    take(text.size());
    return out;
}

struct Pcre {
    collection::Library lib{L"libpcre2-16-0.dll"};
    decltype(&pcre2_compile) compile = lib.function<decltype(compile)>("pcre2_compile_16");
    decltype(&pcre2_code_free) freeCode = lib.function<decltype(freeCode)>("pcre2_code_free_16");
    decltype(&pcre2_get_error_message) message = lib.function<decltype(message)>("pcre2_get_error_message_16");
    decltype(&pcre2_match_data_create) create = lib.function<decltype(create)>("pcre2_match_data_create_16");
    decltype(&pcre2_match_data_free) freeData = lib.function<decltype(freeData)>("pcre2_match_data_free_16");
    decltype(&pcre2_match) match = lib.function<decltype(match)>("pcre2_match_16");
    bool available() const { return compile && freeCode && message && create && freeData && match; }
};
std::shared_ptr<const Pcre> acquirePcre() {
    static std::weak_ptr<const Pcre> last;
    static std::mutex lock;
    std::lock_guard<std::mutex> guard(lock);
    if (auto live = last.lock())
        return live;
    auto created = std::make_shared<Pcre>();
    if (created->available())
        last = created;
    return created;
}

struct Translated {
    std::wstring pattern;
    std::wstring error;
    std::size_t offset{};
};
std::optional<unsigned> unicodeName(const std::wstring& name) {
    if (name.empty() || std::any_of(name.begin(), name.end(), [](wchar_t c) { return c > 127; }))
        return {};
    auto library = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library)
        return {};
    using Lookup = int32_t(__cdecl*)(int, const char*, int32_t*);
    auto lookup = reinterpret_cast<Lookup>(reinterpret_cast<void*>(GetProcAddress(library, "u_charFromName")));
    int32_t code = -1;
    if (lookup) {
        std::string ascii(name.begin(), name.end());
        int32_t error = 0;
        code = lookup(0, ascii.c_str(), &error);
        if (error > 0) {
            error = 0;
            code = lookup(3, ascii.c_str(), &error);
        }
        if (error > 0)
            code = -1;
    }
    FreeLibrary(library);
    return code >= 0 ? std::optional<unsigned>(static_cast<unsigned>(code)) : std::nullopt;
}
Translated pythonEscapes(const std::wstring& rule) {
    Translated result;
    bool inClass = false;
    for (std::size_t i = 0; i < rule.size(); ++i) {
        const wchar_t c = rule[i];
        if (!inClass && c == L'(' && rule.compare(i, 3, L"(?#") == 0) {
            auto j = i + 3;
            for (; j < rule.size(); ++j) {
                if (rule[j] == L'\\' && j + 1 < rule.size())
                    ++j;
                else if (rule[j] == L')')
                    break;
            }
            if (j < rule.size()) {
                result.pattern += L"(?#)";
                i = j;
                continue;
            }
        }
        if (c == L'[')
            inClass = true;
        if (c == L']')
            inClass = false;
        if (c != L'\\' || i + 1 == rule.size()) {
            result.pattern += c;
            continue;
        }
        const wchar_t escape = rule[++i];
        if (escape == L'N') {
            const auto end = rule.find(L'}', i + 2);
            const auto value = (i + 1 < rule.size() && rule[i + 1] == L'{' && end != rule.npos)
                                   ? unicodeName(rule.substr(i + 2, end - i - 2))
                                   : std::nullopt;
            if (!value) {
                result.error = L"未知的 Unicode 字符名称。";
                result.offset = i;
                return result;
            }
            wchar_t digits[12]{};
            std::swprintf(digits, std::size(digits), L"%x", *value);
            result.pattern += L"\\x{" + std::wstring(digits) + L"}";
            i = end;
        } else if (escape == L'u' || escape == L'U') {
            const std::size_t length = escape == L'u' ? 4 : 8;
            const auto digits = rule.substr(i + 1, length);
            if (digits.size() != length || digits.find_first_not_of(L"0123456789abcdefABCDEF") != digits.npos) {
                result.error = L"Unicode 转义长度或字符无效。";
                result.offset = i;
                return result;
            }
            const auto value = std::wcstoul(digits.c_str(), nullptr, 16);
            if (value > 0x10ffff) {
                result.error = L"Unicode 码点超出范围。";
                result.offset = i;
                return result;
            }
            result.pattern += L"\\x{" + digits + L"}";
            i += length;
        } else {
            // Python re rejects unknown escaped ASCII letters. Do not
            // accidentally enable a PCRE-only control verb with a typo.
            if (((escape >= L'a' && escape <= L'z') || (escape >= L'A' && escape <= L'Z')) &&
                std::wstring_view(L"abfnrtvABdDsSwWZxN").find(escape) == std::wstring_view::npos) {
                result.error = L"未知的正则转义。";
                result.offset = i;
                return result;
            }
            result.pattern += L'\\';
            result.pattern += escape;
        }
    }
    return result;
}
struct Patterns {
    std::shared_ptr<const Pcre> owner;
    std::vector<pcre2_code*> codes;
    std::optional<std::wstring> error;
    bool missing{};
    explicit Patterns(const std::vector<std::wstring>& rules) {
        if (rules.empty())
            return;
        owner = acquirePcre();
        if (!owner->available()) {
            missing=true;
            error=L"请先在组件管理中安装或修复正则识别组件。";
            return;
        }
        for (std::size_t i = 0; i < rules.size(); ++i) {
            const auto& rule = rules[i];
            auto translated = pythonEscapes(rule);
            PCRE2_SIZE offset = translated.offset;
            if (translated.error.empty()) {
                int err{};
                auto* code =
                    owner->compile(reinterpret_cast<PCRE2_SPTR>(translated.pattern.data()),
                                   translated.pattern.size(), PCRE2_UTF | PCRE2_UCP, &err, &offset, nullptr);
                if (code) {
                    codes.push_back(code);
                    continue;
                }
                PCRE2_UCHAR msg[192]{};
                owner->message(err, msg, 192);
                translated.error = reinterpret_cast<const wchar_t*>(msg);
            }
            const auto preview = rule.size() > 28 ? rule.substr(0, 25) + L"…" : rule;
            error = L"第 " + std::to_wstring(i + 1) + L" 条规则「" + preview + L"」第 " +
                    std::to_wstring(offset + 1) + L" 个字符有误。" + translated.error;
            return;
        }
    }
    ~Patterns() {
        for (auto* c : codes)
            owner->freeCode(c);
    }
    Patterns(const Patterns&) = delete;
    bool matches(const std::wstring& normal, const std::wstring& compact,bool onError=true) const {
        if (error)
            return onError;
        if (codes.empty())
            return false;
        auto* results = owner->create(1, nullptr);
        if (!results)
            return onError;
        bool blocked = false;
        for (auto* c : codes) {
            for (const auto* name : {&normal, &compact}) {
                const int status = owner->match(c, reinterpret_cast<PCRE2_SPTR>(name->data()), name->size(), 0,
                                                0, results, nullptr);
                if (status != PCRE2_ERROR_NOMATCH) {
                    blocked = status>=0 || onError;
                    break;
                }
                if (normal == compact)
                    break;
            }
            if (blocked)
                break;
        }
        owner->freeData(results);
        return blocked;
    }
};
struct RuleCache {
    struct Entry {
        std::wstring text;
        bool builtIn;
        std::shared_ptr<const Patterns> value;
    };
    std::mutex lock;
    std::list<Entry> entries;
};
RuleCache& ruleCache() {
    static RuleCache cache;
    return cache;
}
struct ErrorCache {
    struct Entry {
        std::wstring text;
        std::optional<std::wstring> error;
    };
    std::mutex lock;
    std::list<Entry> entries;
};
ErrorCache& errorCache() {
    static ErrorCache cache;
    return cache;
}
std::shared_ptr<const Patterns> cached(const std::wstring& text, bool builtIn) {
    auto& cache = ruleCache();
    std::lock_guard<std::mutex> guard(cache.lock);
    for (auto i = cache.entries.begin(); i != cache.entries.end(); ++i)
        if (i->text == text && i->builtIn == builtIn) {
            cache.entries.splice(cache.entries.begin(), cache.entries, i);
            return cache.entries.front().value;
        }
    auto rules = builtIn ? std::vector<std::wstring>{text} : splitRules(text);
    auto result = std::make_shared<Patterns>(rules);
    if(result->missing)return result; // a user may install the package without restarting the tray
    cache.entries.push_front({text, builtIn, result});
    if (cache.entries.size() > 8)
        cache.entries.pop_back();
    return result;
}

std::wstring normalized(const std::wstring& input) {
    // Available since Windows Vista. Resolve on first use to keep the tracker
    // light when OCR is disabled.
    static HMODULE lib = LoadLibraryExW(L"normaliz.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using Fn = int(WINAPI*)(NORM_FORM, LPCWSTR, int, LPWSTR, int);
    static auto fn =
        lib ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(lib, "NormalizeString"))) : nullptr;
    if (!fn || input.empty())
        return {};
    int required = fn(NormalizationKC, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (required <= 0)
        return {};
    std::wstring out(required, L'\0');
    int count = fn(NormalizationKC, input.data(), static_cast<int>(input.size()), out.data(), required);
    if (count <= 0)
        return {};
    out.resize(count);
    return trimmed(out);
}
} // namespace

std::optional<std::wstring> collectionRuleError(const std::wstring& rules) {
    if (rules.empty())
        return {};
    {
        auto& cache = errorCache();
        std::lock_guard<std::mutex> guard(cache.lock);
        for (auto i = cache.entries.begin(); i != cache.entries.end(); ++i) {
            if (i->text == rules) {
                cache.entries.splice(cache.entries.begin(), cache.entries, i);
                return i->error;
            }
        }
    }
    {
        auto& cache = ruleCache();
        std::lock_guard<std::mutex> guard(cache.lock);
        for (const auto& entry : cache.entries) {
            if (!entry.builtIn && entry.text == rules) {
                auto err = entry.value->error;
                if (!entry.value->missing) {
                    auto& ec = errorCache();
                    std::lock_guard<std::mutex> eg(ec.lock);
                    ec.entries.push_front({rules, err});
                    if (ec.entries.size() > 16)
                        ec.entries.pop_back();
                }
                return err;
            }
        }
    }
    Patterns compiled(splitRules(rules));
    auto err = compiled.error;
    if (!compiled.missing) {
        auto& ec = errorCache();
        std::lock_guard<std::mutex> eg(ec.lock);
        ec.entries.push_front({rules, err});
        if (ec.entries.size() > 16)
            ec.entries.pop_back();
    }
    return err;
}

bool ocrfix::search(std::wstring_view expectedRegex,std::wstring_view recognized) {
    const std::wstring original(expectedRegex),text(recognized);
    auto transformed=ocrfix::regex(original);
    auto compiled=cached(transformed,true);
    if(compiled->error && transformed!=original)compiled=cached(original,true);
    return compiled->matches(text,text,false);
}

namespace collection {
RuleState ruleState(const std::wstring& text) {
    auto p = cached(text, false);
    if(p->missing)return RuleState::missing;
    if (p->error)
        return RuleState::invalid;
    return p->codes.empty() ? RuleState::empty : RuleState::valid;
}
RuleState pickupRuleState(CollectionLanguage language) {
    const auto i=static_cast<std::size_t>(language);
    if(i>=std::size(blockedLabels))return RuleState::invalid;
    auto p=cached(blockedLabels[i],true);
    return p->missing?RuleState::missing:(p->error?RuleState::invalid:RuleState::valid);
}
void releaseRules() {
    {
        auto& cache = ruleCache();
        std::lock_guard<std::mutex> guard(cache.lock);
        cache.entries.clear();
    }
    {
        auto& ec = errorCache();
        std::lock_guard<std::mutex> guard(ec.lock);
        ec.entries.clear();
    }
}
bool acceptsName(const std::wstring& name, const std::wstring& custom, CollectionLanguage language,
                 bool pickup) {
    auto normal = normalized(name);
    if (normal.empty())
        return false;
    auto compact = normal;
    compact.erase(std::remove_if(compact.begin(), compact.end(), space), compact.end());
    if (cached(custom, false)->matches(normal, compact))
        return false;
    const auto i = static_cast<std::size_t>(language);
    return !pickup ||
           (i < std::size(blockedLabels) && !cached(blockedLabels[i], true)->matches(normal, compact));
}
} // namespace collection
} // namespace lite
