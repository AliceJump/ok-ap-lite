#include "detail.h"
#include "path.h"
#include "../native_png.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace lite::upstream {
namespace {
bool binding(const Value& value, std::wstring& result) {
    if (value.type == Type::null) {
        result = L"BaseChar";
        return true;
    }
    if (value.type != Type::string || value.scalar.empty())
        return false;
    const auto identifierStart = [](wchar_t c) { return c == L'_' || IsCharAlphaW(c); };
    if (!identifierStart(value.scalar.front()) ||
        !std::all_of(value.scalar.begin() + 1, value.scalar.end(),
                     [&](wchar_t c) { return identifierStart(c) || (c >= L'0' && c <= L'9'); }))
        return false;
    result = value.scalar == L"unknown" || value.scalar == L"BaseChara" ? L"BaseChar" : value.scalar;
    return true;
}
bool readablePortrait(HANDLE handle) {
    std::array<unsigned char, 24> header{};
    DWORD count{};
    if (!ReadFile(handle, header.data(), static_cast<DWORD>(header.size()), &count, nullptr) ||
        count != header.size() || std::memcmp(header.data(), "\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16) != 0)
        return false;
    auto dimension = [&](size_t offset) {
        std::uint32_t n{};
        for (size_t i = 0; i < 4; ++i)
            n = n * 256 + header[offset + i];
        return n;
    };
    const auto w = dimension(16), h = dimension(20);
    // Legacy portraits can be larger than the game's 56×56 crop. Bound the
    // decompressed size before asking the system codec to normalize them.
    return w && h && std::uint64_t(w) * h <= 24 * 1024 * 1024;
}
} // namespace
bool collectPortraits(Input& input) {
    fs::path from = fs::path(L"user_data") / L"char";
    bool dir{};
    if (!directoryStatus(input.source / from, dir))
        return false;
    if (!dir)
        from = fs::path(L"user_data") / L"chara";
    Value source;
    bool present{};
    if (!input.object(from / L"bindings.json", source, present))
        return false;
    if (!present || source.type != Type::object)
        return true;
    Change index;
    index.relative = fs::path(L"char") / L"bindings.json";
    Value target;
    if (!readBytes(input.plan.destination / index.relative, index.before) || !jsonObject(index.before, target))
        return false;
    // An unreadable local index must never be silently rewritten.
    for (const auto& [id, entry] : target.members)
        if (!canonicalUuid(id) ||
            (entry.type != Type::null && (entry.type != Type::string || entry.scalar.empty())))
            return false;
    std::unique_ptr<NativePng> codec;
    for (const auto& [id, item] : source.members) {
        std::wstring label;
        if (!canonicalUuid(id) || !binding(item, label)) {
            ++input.plan.skipped;
            continue;
        }
        if (target.members.try_emplace(id, Value::text(label)).second)
            ++input.plan.bindings;
        else
            ++input.plan.kept;
        const auto filename = id + L".png";
        Change png;
        png.relative = fs::path(L"char") / filename;
        LockedPath existing(input.plan.destination / png.relative, false);
        if (!existing.valid)
            return false;
        if (existing.present)
            continue;
        const auto original = input.source / from / filename;
        LockedPath incoming(original, false);
        if (!incoming.valid)
            return false;
        if (!incoming.present)
            continue;
        if (!codec)
            codec = std::make_unique<NativePng>();
        png.portrait.resize(56 * 56);
        if (!readablePortrait(incoming.file) || !codec->read(original, png.portrait.data(), 56, 56)) {
            ++input.plan.skipped;
            continue;
        }
        for (auto& pixel : png.portrait)
            pixel |= 0xff000000u; // cv2.IMREAD_COLOR discards transparency.
        input.plan.changes.push_back(std::move(png));
        ++input.plan.pictures;
    }
    if (input.plan.bindings) {
        index.after = files::utf8(daily::json::stringify(target));
        if (index.after.empty())
            return false;
        input.plan.changes.push_back(std::move(index));
    }
    return true;
}
} // namespace lite::upstream
