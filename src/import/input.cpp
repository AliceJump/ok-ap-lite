#include "detail.h"
#include "../i18n/text.h"
#include "path.h"
#include <algorithm>

namespace lite::upstream {
LockedPath::LockedPath(const fs::path& path, bool directory, bool createDirectories) {
    if (!path.is_absolute() || !path.has_filename() || path != path.lexically_normal())
        return;
    fs::path current = path.root_path();
    for (const auto& piece : path.relative_path()) {
        if (piece.empty() || piece == L".." || piece == L"." || piece.native().find(L':') != std::wstring::npos)
            return;
        current /= piece;
        const bool isDir = current != path || directory;
        auto open = [&] {
            return CreateFileW(current.c_str(), isDir ? FILE_READ_ATTRIBUTES : GENERIC_READ,
                               FILE_SHARE_READ | (isDir ? FILE_SHARE_WRITE : 0), nullptr, OPEN_EXISTING,
                               FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        };
        HANDLE h = open();
        if (h == INVALID_HANDLE_VALUE) {
            const auto e = GetLastError();
            if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND)
                return;
            if (!createDirectories || !isDir) {
                valid = true;
                return;
            }
            if (!CreateDirectoryW(current.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
                return;
            h = open();
        }
        if (h == INVALID_HANDLE_VALUE)
            return;
        handles_.push_back(h);
        BY_HANDLE_FILE_INFORMATION info{};
        if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            isDir != bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            return;
        if (!isDir)
            file = h;
    }
    valid = present = true;
}
LockedPath::~LockedPath() {
    for (auto it = handles_.rbegin(); it != handles_.rend(); ++it)
        CloseHandle(*it);
}
bool directoryStatus(const fs::path& path, bool& exists) {
    LockedPath locked(path, true);
    exists = locked.present;
    return locked.valid;
}
bool readBytes(const fs::path& path, Bytes& bytes) {
    bytes.reset();
    LockedPath locked(path, false);
    if (!locked.valid || !locked.present)
        return locked.valid;
    LARGE_INTEGER size{};
    // These files are task JSON, the native INI, or individually encoded portraits.
    if (!GetFileSizeEx(locked.file, &size) || size.QuadPart < 0 || size.QuadPart > 64 * 1024 * 1024)
        return false;
    std::string data(static_cast<size_t>(size.QuadPart), '\0');
    DWORD n = 0;
    if (!ReadFile(locked.file, data.data(), static_cast<DWORD>(data.size()), &n, nullptr) || n != data.size())
        return false;
    bytes = std::move(data);
    return true;
}
bool jsonObject(const Bytes& data, Value& result, std::vector<std::wstring>* accountOrder) {
    if (accountOrder)
        accountOrder->clear();
    if (!data) {
        result = Value::object();
        return true;
    }
    std::string_view text(*data);
    if (text.substr(0, 3) == "\xef\xbb\xbf")
        text.remove_prefix(3);
    return daily::json::parse(files::fromUtf8(text), result, L"accounts", accountOrder) &&
           result.type == Type::object;
}
bool Input::object(const fs::path& relative, Value& value, bool& present,
                   std::vector<std::wstring>* accountOrder) {
    Bytes bytes;
    if (!readBytes(source / relative, bytes)) {
        plan.error = i18n::format(L"无法安全读取 {0}", {relative.generic_wstring()});
        return false;
    }
    present = bytes.has_value();
    plan.recognized |= present;
    if (!jsonObject(bytes, value, accountOrder)) {
        ++plan.skipped;
        value = {};
    }
    return true;
}
Value Input::task(const std::wstring& name) {
    Value result;
    bool present{};
    object(fs::path(L"configs") / (name + L".json"), result, present);
    return result;
}
bool canonicalUuid(std::wstring_view id) {
    if (id.size() != 36)
        return false;
    for (size_t i = 0; i < id.size(); ++i) {
        const auto c = id[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != L'-')
                return false;
        } else if (!(c >= L'0' && c <= L'9') && !(c >= L'a' && c <= L'f'))
            return false;
    }
    return true;
}
bool legitimateChange(const fs::path& p) {
    return p == L"settings.ini" || p == fs::path(L"configs") / L"account_scoped_overrides.json" ||
           p == fs::path(L"char") / L"bindings.json" ||
           (p.parent_path() == L"char" && p.extension() == L".png" && canonicalUuid(p.stem().native()));
}
bool preview(const fs::path& source, const fs::path& destination, Plan& plan) {
    plan = {};
    plan.destination = destination;
    bool exists{};
    if (!directoryStatus(source, exists) || !exists || !directoryStatus(destination, exists)) {
        plan.error = L"请选择可读取的普通目录。";
        return false;
    }
    auto contains = [](const fs::path& a, const fs::path& b) {
        auto ai = a.begin(), bi = b.begin();
        while (ai != a.end() && bi != b.end() && !_wcsicmp(ai->c_str(), bi->c_str())) {
            ++ai;
            ++bi;
        }
        return ai == a.end();
    };
    if (contains(source, destination) || contains(destination, source)) {
        plan.error = L"原助手目录与本机配置目录必须独立。";
        return false;
    }
    Input input{source, plan};
    Value daily;
    if (!collectTasks(input, daily) || !collectAccounts(input, daily) || !collectPortraits(input)) {
        if (plan.error.empty())
            plan.error = L"无法读取现有本机配置，已保留原文件。";
        return false;
    }
    if (!plan.recognized) {
        plan.error = L"此目录中未找到可导入的任务配置、头像索引或账号配置。";
        return false;
    }
    return true;
}
} // namespace lite::upstream
