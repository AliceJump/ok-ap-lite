#include "detail.h"
#include "path.h"
#include "../native_png.h"
#include <algorithm>
#include <set>

namespace lite::upstream {
namespace {
constexpr wchar_t pendingName[] = L".upstream-import.pending";
constexpr char marker[] = "ok-ap-lite/upstream-import/1";
class Lock {
    HANDLE h_ = CreateMutexW(nullptr, FALSE, L"Local\\OkApLiteWrite-settings.ini");

public:
    bool acquired{};
    Lock() {
        const DWORD r = h_ ? WaitForSingleObject(h_, 5000) : WAIT_FAILED;
        acquired = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
    }
    ~Lock() {
        if (acquired)
            ReleaseMutex(h_);
        if (h_)
            CloseHandle(h_);
    }
};
fs::path artifact(const fs::path& stage, size_t i, const wchar_t* suffix) {
    return stage / (std::to_wstring(i) + suffix);
}
bool cleanup(const fs::path& stage) {
    std::error_code ec;
    {
        LockedPath pin(stage, true);
        if (!pin.valid || !pin.present)
            return pin.valid;
        std::vector<fs::path> remove;
        for (fs::directory_iterator it(stage, ec), end; !ec && it != end; it.increment(ec)) {
            const auto path = it->path();
            const auto name = path.filename().native(), ext = path.extension().native(),
                       stem = path.stem().native();
            const bool numbered = !stem.empty() && std::all_of(stem.begin(), stem.end(),
                                                               [](wchar_t c) { return c >= L'0' && c <= L'9'; });
            if (name != L"manifest.json" && name != L"committed" && !(canonicalUuid(stem) && ext == L".tmp") &&
                !(numbered &&
                  (ext == L".new" || ext == L".old" || ext == L".swap" || ext == L".put" || ext == L".started")))
                return false;
            const auto attrib = GetFileAttributesW(path.c_str());
            if (attrib == INVALID_FILE_ATTRIBUTES ||
                (attrib & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                return false;
            remove.push_back(path);
        }
        if (ec)
            return false;
        auto order = [](const fs::path& p) {
            return p.filename() == L"committed" ? 2 : (p.filename() == L"manifest.json" ? 1 : 0);
        };
        std::sort(remove.begin(), remove.end(), [&](const auto& a, const auto& b) { return order(a) < order(b); });
        for (const auto& path : remove)
            if (!DeleteFileW(path.c_str()))
                return false;
    }
    return !ec && RemoveDirectoryW(stage.c_str());
}
bool readJournal(const Value& manifest, std::vector<std::pair<fs::path, bool>>& changes) {
    const auto* version = manifest.at(L"format");
    const auto* entries = manifest.at(L"changes");
    if (!version || version->type != Type::string || version->scalar != files::fromUtf8(marker) || !entries ||
        entries->type != Type::array)
        return false;
    std::set<fs::path> seen;
    for (const auto& entry : entries->values) {
        const auto* relative = entry.at(L"path");
        const auto* before = entry.at(L"before");
        if (!relative || relative->type != Type::string || !before || before->type != Type::boolean)
            return false;
        fs::path path(relative->scalar);
        if (!legitimateChange(path) || !seen.insert(path).second)
            return false;
        changes.emplace_back(path, before->scalar == L"true");
    }
    return true;
}
bool recoverLocked(const fs::path& root) {
    const auto stage = root / pendingName;
    bool exists{};
    if (!directoryStatus(stage, exists))
        return false;
    if (!exists)
        return true;
    Bytes committed, journal;
    if (!readBytes(stage / L"committed", committed))
        return false;
    if (committed)
        return *committed == marker && cleanup(stage);
    if (!readBytes(stage / L"manifest.json", journal))
        return false;
    if (!journal)
        return cleanup(stage); // publication only begins after the journal is durable
    Value manifest;
    std::vector<std::pair<fs::path, bool>> changes;
    if (!jsonObject(journal, manifest) || !readJournal(manifest, changes))
        return false;
    for (size_t n = changes.size(); n; --n) {
        const auto i = n - 1;
        const auto& [relative, existed] = changes[i];
        const auto target = root / relative;
        Bytes started, put, current, after, displaced;
        if (!readBytes(artifact(stage, i, L".started"), started))
            return false;
        if (!started)
            continue;
        if (*started != marker || !readBytes(artifact(stage, i, L".put"), put) ||
            !readBytes(artifact(stage, i, L".swap"), displaced))
            return false;
        if (put && !displaced)
            continue; // the never-consumed rename source proves no replacement took place
        if (!readBytes(target, current) || !readBytes(artifact(stage, i, L".new"), after) || !after)
            return false;
        if (current != after && (current || !displaced))
            continue; // the old file, or another writer's more recent edit
        LockedPath parent(target.parent_path(), true);
        if (!parent.valid || !parent.present)
            return false;
        if (existed) {
            Bytes previous;
            if (displaced)
                previous = std::move(displaced);
            else if (!readBytes(artifact(stage, i, L".old"), previous) || !previous)
                return false;
            if (previous != current && !files::write(target, *previous, bool(current)))
                return false;
        } else if (current && !DeleteFileW(target.c_str()))
            return false;
    }
    // Once every file has been rolled back, subsequent recovery is cleanup-only.
    return files::write(stage / L"committed", marker, false) && cleanup(stage);
}
bool stageChanges(const Plan& plan, const fs::path& stage) {
    Value manifest = Value::object(), entries = Value::array();
    manifest.members[L"format"] = Value::text(files::fromUtf8(marker));
    std::unique_ptr<NativePng> codec;
    std::set<fs::path> seen;
    for (size_t i = 0; i < plan.changes.size(); ++i) {
        const auto& item = plan.changes[i];
        if (!legitimateChange(item.relative) || !seen.insert(item.relative).second)
            return false;
        Bytes now;
        if (!readBytes(plan.destination / item.relative, now) || now != item.before)
            return false;
        if (item.before && !files::write(artifact(stage, i, L".old"), *item.before, false))
            return false;
        const auto path = artifact(stage, i, L".new");
        if (item.portrait.empty()) {
            if (!files::write(path, item.after, false))
                return false;
        } else {
            if (item.portrait.size() != 56 * 56 || item.relative.extension() != L".png")
                return false;
            if (!codec)
                codec = std::make_unique<NativePng>();
            auto pixels = item.portrait;
            if (!codec->write(path, pixels.data(), 56, 56, 56))
                return false;
            HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                                   nullptr);
            if (h == INVALID_HANDLE_VALUE)
                return false;
            const bool flushed = FlushFileBuffers(h) != FALSE;
            CloseHandle(h);
            if (!flushed)
                return false;
        }
        Value entry = Value::object();
        entry.members[L"path"] = Value::text(item.relative.generic_wstring());
        entry.members[L"before"] = Value::boolean(item.before.has_value());
        entries.values.push_back(std::move(entry));
    }
    manifest.members[L"changes"] = std::move(entries);
    return files::write(stage / L"manifest.json", files::utf8(daily::json::stringify(manifest)), false);
}
bool publish(const Plan& plan, const fs::path& stage) {
    for (size_t i = 0; i < plan.changes.size(); ++i) {
        const auto& item = plan.changes[i];
        const auto target = plan.destination / item.relative;
        LockedPath parent(target.parent_path(), true, true);
        Bytes current, after;
        if (!parent.valid || !parent.present || !readBytes(target, current) || current != item.before ||
            !readBytes(artifact(stage, i, L".new"), after) || !after)
            return false;
        const auto put = artifact(stage, i, L".put"), swap = artifact(stage, i, L".swap");
        if (!files::write(put, *after, false) || !files::write(artifact(stage, i, L".started"), marker, false))
            return false;
        if (item.before) {
            // Capture the file actually displaced by this atomic replacement. If a
            // concurrent editor won after preflight, rollback restores their version.
            if (!ReplaceFileW(target.c_str(), put.c_str(), swap.c_str(), 0, nullptr, nullptr))
                return false;
            Bytes previous;
            if (!readBytes(swap, previous) || previous != item.before)
                return false;
        } else if (!MoveFileExW(put.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH))
            return false;
    }
    return files::write(stage / L"committed", marker, false);
}
} // namespace

bool recover(const fs::path& destination, std::wstring& error) {
    Lock lock;
    if (lock.acquired && recoverLocked(destination))
        return true;
    error = L"上次导入未能完成恢复。请关闭占用本机配置的程序后再次从上游导入。";
    return false;
}
bool apply(Plan& plan) {
    if (!plan.error.empty())
        return false;
    if (plan.changes.empty())
        return true;
    // Publish task switches last so a restarted host never sees newly enabled
    // tasks before their complete account store and portrait index are ready.
    auto settings = std::find_if(plan.changes.begin(), plan.changes.end(),
                                 [](const Change& change) { return change.relative == L"settings.ini"; });
    if (settings != plan.changes.end())
        std::rotate(settings, settings + 1, plan.changes.end());
    Lock lock;
    if (!lock.acquired || !recoverLocked(plan.destination)) {
        plan.error = L"本机配置正被使用或等待恢复，请重试。";
        return false;
    }
    LockedPath root(plan.destination, true, true);
    const auto stage = plan.destination / pendingName;
    if (!root.valid || !root.present || !CreateDirectoryW(stage.c_str(), nullptr)) {
        plan.error = L"无法创建本机导入临时目录。";
        return false;
    }
    bool success = false;
    {
        LockedPath pin(stage, true);
        success = pin.valid && pin.present && stageChanges(plan, stage) && publish(plan, stage);
    }
    if (!success) {
        plan.error = recoverLocked(plan.destination)
                         ? L"配置在预览后改变或文件不可写。已撤回本次写入，请重新预览。"
                         : L"有文件暂时无法恢复。请关闭占用文件的程序，再次从上游导入以继续恢复。";
        return false;
    }
    cleanup(stage); // the durable completion marker also makes cleanup safe on retry
    return true;
}
} // namespace lite::upstream
