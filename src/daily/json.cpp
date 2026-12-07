#include "json.h"
#include <cwchar>
#include <limits>

namespace lite::daily::json {
Value Value::object() {
    Value v;
    v.type = Type::object;
    return v;
}
Value Value::array() {
    Value v;
    v.type = Type::array;
    return v;
}
Value Value::text(std::wstring s) {
    Value v;
    v.type = Type::string;
    v.scalar = std::move(s);
    return v;
}
Value Value::boolean(bool b) {
    Value v;
    v.type = Type::boolean;
    v.scalar = b ? L"true" : L"false";
    return v;
}
Value Value::number(std::wstring s) {
    Value v;
    v.type = Type::number;
    v.scalar = std::move(s);
    return v;
}
bool Value::operator==(const Value& other) const {
    return type == other.type && scalar == other.scalar && members == other.members && values == other.values;
}
const Value* Value::at(std::wstring_view key) const {
    if (type != Type::object)
        return nullptr;
    auto it = members.find(std::wstring(key));
    return it == members.end() ? nullptr : &it->second;
}
namespace {
struct Parser {
    std::wstring_view text;
    size_t pos = 0;
    std::wstring_view orderedMember;
    std::vector<std::wstring>* childKeys{};
    void whitespace() {
        while (pos < text.size() &&
               (text[pos] == L' ' || text[pos] == L'\r' || text[pos] == L'\n' || text[pos] == L'\t'))
            ++pos;
    }
    bool eat(wchar_t c) {
        if (pos == text.size() || text[pos] != c)
            return false;
        ++pos;
        return true;
    }
    bool hex(unsigned& cp) {
        cp = 0;
        for (int i = 0; i < 4; ++i) {
            if (pos == text.size())
                return false;
            wchar_t c = text[pos++];
            int a = c >= L'0' && c <= L'9'   ? c - L'0'
                    : c >= L'a' && c <= L'f' ? c - L'a' + 10
                    : c >= L'A' && c <= L'F' ? c - L'A' + 10
                                             : -1;
            if (a < 0)
                return false;
            cp = cp * 16 + a;
        }
        return true;
    }
    bool string(std::wstring& s) {
        if (!eat(L'"'))
            return false;
        while (pos < text.size()) {
            wchar_t c = text[pos++];
            if (c == L'"')
                return true;
            if (c < 32)
                return false;
            if (c != L'\\') {
                s += c;
                continue;
            }
            if (pos == text.size())
                return false;
            c = text[pos++];
            if (c == L'"' || c == L'\\' || c == L'/') {
                s += c;
                continue;
            }
            const wchar_t* escapes = L"bfnrt";
            const wchar_t* found = std::wcschr(escapes, c);
            if (c && found) {
                s += L"\b\f\n\r\t"[found - escapes];
                continue;
            }
            unsigned cp = 0;
            if (c != L'u' || !hex(cp))
                return false;
            if (cp >= 0xd800 && cp <= 0xdbff) {
                unsigned low = 0;
                if (!eat(L'\\') || !eat(L'u') || !hex(low) || low < 0xdc00 || low > 0xdfff)
                    return false;
                if (sizeof(wchar_t) == 2) {
                    s += static_cast<wchar_t>(cp);
                    s += static_cast<wchar_t>(low);
                } else
                    s += static_cast<wchar_t>(0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00));
            } else if (cp >= 0xdc00 && cp <= 0xdfff)
                return false;
            else
                s += static_cast<wchar_t>(cp);
        }
        return false;
    }
    bool digits() {
        const size_t start = pos;
        while (pos < text.size() && text[pos] >= L'0' && text[pos] <= L'9')
            ++pos;
        return pos > start;
    }
    bool number(std::wstring& n) {
        const size_t start = pos;
        eat(L'-');
        if (!eat(L'0') && !digits())
            return false;
        if (eat(L'.') && !digits())
            return false;
        if (eat(L'e') || eat(L'E')) {
            if (!eat(L'+'))
                eat(L'-');
            if (!digits())
                return false;
        }
        n = text.substr(start, pos - start);
        return true;
    }
    bool value(Value& out, unsigned depth = 0, bool recordKeys = false) {
        whitespace();
        if (depth > 96 || pos == text.size())
            return false;
        if (eat(L'{')) {
            out = Value::object();
            whitespace();
            if (eat(L'}'))
                return true;
            do {
                whitespace();
                std::wstring key;
                if (!string(key))
                    return false;
                whitespace();
                if (!eat(L':'))
                    return false;
                Value v;
                const bool collectChild = childKeys && depth == 0 && key == orderedMember;
                if (collectChild)
                    childKeys->clear();
                if (!value(v, depth + 1, collectChild))
                    return false;
                if (recordKeys && out.members.find(key) == out.members.end())
                    childKeys->push_back(key);
                out.members[std::move(key)] = std::move(v);
                whitespace();
            } while (eat(L','));
            return eat(L'}');
        }
        if (eat(L'[')) {
            out = Value::array();
            whitespace();
            if (eat(L']'))
                return true;
            do {
                Value v;
                if (!value(v, depth + 1))
                    return false;
                out.values.push_back(std::move(v));
                whitespace();
            } while (eat(L','));
            return eat(L']');
        }
        if (text[pos] == L'"') {
            std::wstring s;
            if (!string(s))
                return false;
            out = Value::text(std::move(s));
            return true;
        }
        for (auto lit : {L"true", L"false", L"null"}) {
            const size_t n = std::wcslen(lit);
            if (text.substr(pos, n) == lit) {
                pos += n;
                out = lit[0] == L'n' ? Value{} : Value::boolean(lit[0] == L't');
                return true;
            }
        }
        out.type = Value::Type::number;
        return number(out.scalar);
    }
};
void format(const Value& v, std::wstring& out, unsigned depth, bool compact) {
    using T = Value::Type;
    switch (v.type) {
    case T::null:
        out += L"null";
        return;
    case T::boolean:
    case T::number:
        out += v.scalar;
        return;
    case T::string:
        out += quote(v.scalar);
        return;
    case T::array:
    case T::object:
        break;
    }
    const bool obj = v.type == T::object;
    out += obj ? L'{' : L'[';
    bool any = false;
    auto item = [&](const Value& a, const std::wstring* key) {
        if (any)
            out += L',';
        any = true;
        if (!compact) {
            out += L'\n';
            out.append((depth + 1) * 2, L' ');
        }
        if (key) {
            out += quote(*key);
            out += compact ? L":" : L": ";
        }
        format(a, out, depth + 1, compact);
    };
    if (obj) {
        for (const auto& pair : v.members)
            item(pair.second, &pair.first);
    } else
        for (const auto& a : v.values)
            item(a, nullptr);
    if (any && !compact) {
        out += L'\n';
        out.append(depth * 2, L' ');
    }
    out += obj ? L'}' : L']';
}
} // namespace
bool parse(std::wstring_view text, Value& value) {
    return parse(text, value, {}, nullptr);
}
bool parse(std::wstring_view text, Value& value, std::wstring_view member, std::vector<std::wstring>* keys) {
    if (keys)
        keys->clear();
    Parser p{text, 0, member, keys};
    Value v;
    if (!p.value(v))
        return false;
    p.whitespace();
    if (p.pos != text.size())
        return false;
    value = std::move(v);
    return true;
}
std::wstring quote(std::wstring_view s) {
    std::wstring v = L"\"";
    for (wchar_t c : s) {
        if (c == L'"' || c == L'\\') {
            v += L'\\';
            v += c;
        } else if (c < 32) {
            wchar_t esc[7]{};
            std::swprintf(esc, 7, L"\\u%04x", static_cast<unsigned>(c));
            v += esc;
        } else
            v += c;
    }
    return v + L'"';
}
std::wstring stringify(const Value& value) {
    std::wstring out;
    format(value, out, 0, false);
    return out + L'\n';
}
std::wstring stringifyCompact(const Value& value) {
    std::wstring out;
    format(value, out, 0, true);
    return out;
}
} // namespace lite::daily::json
