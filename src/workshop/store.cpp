#include "store.h"
#include "crypto.h"
#include "../daily/json.h"
#include "../local_files.h"
#include "../patrol/store.h"

#include <algorithm>
#include <fstream>
#include <mutex>

namespace lite::workshop {
namespace {
namespace fs = std::filesystem;
using daily::json::Value;
using Type = Value::Type;

std::recursive_mutex& wsMutex() {
    static std::recursive_mutex m;
    return m;
}

std::wstring jsonStr(const Value* v) { return (v && v->type == Type::string) ? v->scalar : L""; }

int jsonInt(const Value* v, int fallback = 0) {
    if (!v || v->type != Type::number)
        return fallback;
    try {
        return std::stoi(v->scalar);
    } catch (...) {
        return fallback;
    }
}

bool readFileBytes(const fs::path& p, std::vector<unsigned char>& out) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    const auto sz = f.tellg();
    if (!f || sz < 0 || static_cast<std::size_t>(sz) > kMaxArchiveBytes)
        return false;
    f.seekg(0);
    out.resize(static_cast<std::size_t>(sz));
    return sz == 0 || static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz));
}

bool validSemver(std::wstring_view v) {
    int parts = 0;
    std::size_t pos = 0;
    while (pos <= v.size()) {
        const auto dot = v.find(L'.', pos);
        const std::wstring_view part = dot == std::wstring_view::npos ? v.substr(pos) : v.substr(pos, dot - pos);
        if (part.empty() || part.size() > 6 ||
            !std::all_of(part.begin(), part.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
            return false;
        ++parts;
        if (dot == std::wstring_view::npos)
            break;
        pos = dot + 1;
    }
    return parts == 3;
}

CombatPresetHint analyzeCombatMeta(const ArchiveFiles& files) {
    CombatPresetHint hint{};
    const auto it = files.find("meta.py");
    if (it == files.end()) {
        hint.summary = L"缺少 meta.py";
        return hint;
    }
    const std::string src(reinterpret_cast<const char*>(it->second.data()), it->second.size());
    int pyFiles = 0;
    for (const auto& [name, _] : files)
        if (name.size() > 3 && name.substr(name.size() - 3) == ".py")
            ++pyFiles;
    const bool usesDefaultScheduler = src.find("DefaultScheduler") != std::string::npos && pyFiles == 1;
    if (usesDefaultScheduler) {
        hint.nativeCompatible = true;
        if (src.find("cathbelle_c1") != std::string::npos && src.find("True") != std::string::npos) {
            hint.suggestedPreset = 1;
            hint.summary = L"原生兼容 · 姬瑟贝露 1 命策略预设";
        } else if (src.find("luruka_heavy_mode") != std::string::npos && src.find("\"full\"") != std::string::npos) {
            hint.suggestedPreset = 3;
            hint.summary = L"原生兼容 · 璐璐卡满蓄减防策略预设";
        } else if (src.find("luruka_heavy_mode") != std::string::npos && src.find("\"half\"") != std::string::npos) {
            hint.suggestedPreset = 2;
            hint.summary = L"原生兼容 · 璐璐卡半蓄减防策略预设";
        } else {
            hint.suggestedPreset = 0;
            hint.summary = L"原生兼容 · 默认自动战斗策略";
        }
    } else {
        hint.nativeCompatible = false;
        hint.suggestedPreset = -1;
        hint.summary = L"含自定义 Python 调度器（已下载保存，仅原版 ok-ap 运行）";
    }
    return hint;
}

Value manifestToJson(const PackageManifest& m) {
    Value obj = Value::object();
    obj.members[L"type"] = Value::text(m.type);
    obj.members[L"name"] = Value::text(m.name);
    obj.members[L"version"] = Value::text(m.version);
    obj.members[L"description"] = Value::text(m.description);
    obj.members[L"changelog"] = Value::text(m.changelog);
    Value tags = Value::array();
    for (const auto& t : m.tags) tags.values.push_back(Value::text(t));
    obj.members[L"tags"] = std::move(tags);
    Value chars = Value::array();
    for (const auto& c : m.requiredCharacters) chars.values.push_back(Value::text(c));
    obj.members[L"characters"] = std::move(chars);
    return obj;
}

PackageManifest manifestFromJson(const Value& obj) {
    PackageManifest m{};
    m.type = jsonStr(obj.at(L"type"));
    m.name = jsonStr(obj.at(L"name"));
    m.version = jsonStr(obj.at(L"version"));
    m.description = jsonStr(obj.at(L"description"));
    m.changelog = jsonStr(obj.at(L"changelog"));
    if (const auto* tags = obj.at(L"tags"); tags && tags->type == Type::array)
        for (const auto& t : tags->values)
            if (t.type == Type::string) m.tags.push_back(t.scalar);
    if (const auto* chars = obj.at(L"characters"); chars && chars->type == Type::array)
        for (const auto& c : chars->values)
            if (c.type == Type::string) m.requiredCharacters.push_back(c.scalar);
    return m;
}

Value versionToJson(const InstalledVersion& v) {
    Value obj = Value::object();
    obj.members[L"origin"] = Value::text(v.origin);
    obj.members[L"work_id"] = Value::number(std::to_wstring(v.workId));
    obj.members[L"version_id"] = Value::number(std::to_wstring(v.versionId));
    obj.members[L"version"] = Value::text(v.version);
    obj.members[L"sha256"] = Value::text(files::fromUtf8(v.sha256));
    obj.members[L"manifest"] = manifestToJson(v.manifest);
    return obj;
}

InstalledVersion versionFromJson(const Value& obj) {
    InstalledVersion v{};
    v.origin = jsonStr(obj.at(L"origin"));
    v.workId = jsonInt(obj.at(L"work_id"), 0);
    v.versionId = jsonInt(obj.at(L"version_id"), 0);
    v.version = jsonStr(obj.at(L"version"));
    v.sha256 = files::utf8(jsonStr(obj.at(L"sha256")));
    if (const auto* m = obj.at(L"manifest"); m && m->type == Type::object)
        v.manifest = manifestFromJson(*m);
    return v;
}

bool writeTree(const fs::path& dest, const ArchiveFiles& files, const std::string& key, std::wstring& error) {
    std::error_code ec;
    const fs::path tmp = dest.parent_path() / (L".ws-stage-" + files::fromUtf8(files::uniqueId()));
    fs::create_directories(tmp, ec);
    if (ec) {
        error = L"无法创建工坊安装临时目录。";
        return false;
    }
    auto cleanupTmp = [&] {
        std::error_code ce;
        fs::remove_all(tmp, ce);
    };
    for (const auto& [rel, content] : files) {
        const fs::path target = tmp / files::fromUtf8(rel);
        fs::create_directories(target.parent_path(), ec);
        if (ec) {
            cleanupTmp();
            error = L"创建安装子目录失败。";
            return false;
        }
        const std::string_view sv(reinterpret_cast<const char*>(content.data()), content.size());
        if (!files::write(target, sv)) {
            cleanupTmp();
            error = L"写入工坊文件失败。";
            return false;
        }
    }
    if (!files::write(tmp / L".ok-ap-workshop", key)) {
        cleanupTmp();
        error = L"写入工坊标记文件失败。";
        return false;
    }
    fs::create_directories(dest.parent_path(), ec);
    if (fs::exists(dest, ec)) {
        fs::remove_all(dest, ec);
        if (ec) {
            cleanupTmp();
            error = L"替换旧版本工坊目录失败。";
            return false;
        }
    }
    fs::rename(tmp, dest, ec);
    if (ec) {
        cleanupTmp();
        error = L"移动工坊目录失败。";
        return false;
    }
    return true;
}

} // namespace

std::filesystem::path defaultWorkshopRoot() {
    const auto root = files::dataRoot();
    return root.empty() ? fs::path{} : root / L"workshop";
}

bool inspectPackage(const std::vector<unsigned char>& zipBytes, PackageInspection& out, ArchiveFiles& outFiles,
                    std::wstring& error) {
    out = {};
    outFiles.clear();
    if (!unpackZip(zipBytes.data(), zipBytes.size(), outFiles, error))
        return false;
    const auto mit = outFiles.find("manifest.json");
    if (mit == outFiles.end() || mit->second.size() > 65536) {
        error = L"作品包缺少有效的 manifest.json。";
        return false;
    }
    const std::wstring text =
        files::fromUtf8(std::string_view(reinterpret_cast<const char*>(mit->second.data()), mit->second.size()));
    Value doc;
    if (!daily::json::parse(text, doc) || doc.type != Type::object) {
        error = L"manifest.json 解析失败。";
        return false;
    }
    if (jsonInt(doc.at(L"schema_version"), 0) != 1 || jsonInt(doc.at(L"api_version"), 0) != 1) {
        error = L"不支持的作品包 manifest 版本。";
        return false;
    }
    const std::wstring type = jsonStr(doc.at(L"type"));
    const std::wstring name = jsonStr(doc.at(L"name"));
    const std::wstring version = jsonStr(doc.at(L"version"));
    if ((type != L"route" && type != L"patrol" && type != L"combat") || name.empty() || name.size() > 80 ||
        !validSemver(version)) {
        error = L"作品包 manifest 类型、名称或版本号无效。";
        return false;
    }

    if (type == L"route" && outFiles.find("route.json") == outFiles.end()) {
        error = L"路线作品包缺少 route.json。";
        return false;
    }
    if (type == L"patrol" && outFiles.find("patrol.json") == outFiles.end()) {
        error = L"巡游作品包缺少 patrol.json。";
        return false;
    }
    if (type == L"combat" && outFiles.find("meta.py") == outFiles.end()) {
        error = L"战斗方案包缺少 meta.py。";
        return false;
    }

    out.manifest.type = type;
    out.manifest.name = name;
    out.manifest.version = version;
    out.manifest.description = jsonStr(doc.at(L"description"));
    out.manifest.changelog = jsonStr(doc.at(L"changelog"));
    if (const auto* tags = doc.at(L"tags"); tags && tags->type == Type::array)
        for (const auto& t : tags->values)
            if (t.type == Type::string && !t.scalar.empty())
                out.manifest.tags.push_back(t.scalar);
    if (const auto* req = doc.at(L"requires"); req && req->type == Type::object) {
        if (const auto* chars = req->at(L"characters"); chars && chars->type == Type::array)
            for (const auto& c : chars->values)
                if (c.type == Type::string && !c.scalar.empty())
                    out.manifest.requiredCharacters.push_back(c.scalar);
    }
    out.sha256 = sha256Hex(zipBytes.data(), zipBytes.size());
    for (const auto& [fname, _] : outFiles)
        if (fname.size() > 3 && fname.substr(fname.size() - 3) == ".py" && fname != "meta.py")
            out.hasCustomPython = true;
    if (type == L"combat") {
        out.combatHint = analyzeCombatMeta(outFiles);
    } else {
        out.combatHint.nativeCompatible = true;
        out.combatHint.suggestedPreset = -1;
        out.combatHint.summary = type == L"route" ? L"原生路线数据 · 安装后可直接在路线管理运行"
                                                  : L"原生巡游数据 · 安装后可直接在巡游管理运行";
    }
    return true;
}

WorkshopStore::WorkshopStore() {
    const auto base = files::dataRoot();
    workshopDir_ = defaultWorkshopRoot();
    routeDir_ = base.empty() ? fs::path{} : base / L"route";
    patrolDir_ = patrol::defaultPatrolsRoot();
    combatDir_ = base.empty() ? fs::path{} : base / L"combat";
}

WorkshopStore::WorkshopStore(fs::path workshopDir, fs::path routeDir, fs::path patrolDir, fs::path combatDir)
    : workshopDir_(std::move(workshopDir)), routeDir_(std::move(routeDir)), patrolDir_(std::move(patrolDir)),
      combatDir_(std::move(combatDir)) {}

fs::path WorkshopStore::destinationFor(std::wstring_view type, const std::string& id) const {
    const std::wstring dirName = L"workshop-" + files::fromUtf8(id);
    if (type == L"route")
        return routeDir_ / dirName;
    if (type == L"patrol")
        return patrolDir_ / dirName;
    return combatDir_ / dirName;
}

namespace {
bool loadStateDoc(const fs::path& path, Value& doc) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        doc = Value::object();
        doc.members[L"items"] = Value::object();
        doc.members[L"revoked"] = Value::object();
        return true;
    }
    std::vector<unsigned char> raw;
    if (!readFileBytes(path, raw))
        return false;
    const std::wstring txt =
        files::fromUtf8(std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size()));
    if (!daily::json::parse(txt, doc) || doc.type != Type::object)
        return false;
    if (!doc.at(L"items") || doc.at(L"items")->type != Type::object)
        doc.members[L"items"] = Value::object();
    if (!doc.at(L"revoked") || doc.at(L"revoked")->type != Type::object)
        doc.members[L"revoked"] = Value::object();
    return true;
}

bool saveStateDoc(const fs::path& path, const Value& doc) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    const std::string encoded = files::utf8(daily::json::stringify(doc));
    return !encoded.empty() && files::write(path, encoded);
}

bool isShaRevoked(const Value& doc, std::wstring_view origin, const std::string& sha) {
    const auto* revoked = doc.at(L"revoked");
    if (!revoked || revoked->type != Type::object)
        return false;
    const std::wstring wSha = files::fromUtf8(sha);
    auto checkMap = [&](const Value& m) {
        if (m.type != Type::object) return false;
        for (const auto& [_, v] : m.members)
            if (v.type == Type::string && v.scalar == wSha)
                return true;
        return false;
    };
    if (!origin.empty()) {
        if (const auto* bucket = revoked->at(origin))
            return checkMap(*bucket);
        return false;
    }
    for (const auto& [_, bucket] : revoked->members)
        if (checkMap(bucket))
            return true;
    return false;
}
} // namespace

std::vector<InstalledWork> WorkshopStore::installed() const {
    std::lock_guard<std::recursive_mutex> lock(wsMutex());
    std::vector<InstalledWork> out;
    Value doc;
    if (!loadStateDoc(stateFile(), doc))
        return out;
    const auto* items = doc.at(L"items");
    if (!items || items->type != Type::object)
        return out;
    for (const auto& [wKey, item] : items->members) {
        if (item.type != Type::object)
            continue;
        InstalledWork row{};
        row.id = files::utf8(wKey);
        row.origin = jsonStr(item.at(L"origin"));
        row.workId = jsonInt(item.at(L"work_id"), 0);
        row.versionId = jsonInt(item.at(L"version_id"), 0);
        row.type = jsonStr(item.at(L"type"));
        row.sha256 = files::utf8(jsonStr(item.at(L"sha256")));
        if (const auto* m = item.at(L"manifest"); m && m->type == Type::object)
            row.manifest = manifestFromJson(*m);
        row.version = row.manifest.version;
        row.name = row.manifest.name;
        row.installPath = destinationFor(row.type, row.id);
        row.revoked = isShaRevoked(doc, row.origin, row.sha256);
        if (const auto* hist = item.at(L"history"); hist && hist->type == Type::array) {
            for (const auto& hv : hist->values) {
                const auto v = versionFromJson(hv);
                if (!v.sha256.empty() && !isShaRevoked(doc, v.origin, v.sha256)) {
                    row.canRollback = true;
                    break;
                }
            }
        }
        if (const auto* ch = item.at(L"combat_preset")) {
            row.combatHint.suggestedPreset = jsonInt(ch, -1);
            row.combatHint.nativeCompatible = (row.combatHint.suggestedPreset >= 0);
        } else {
            row.combatHint.nativeCompatible = (row.type != L"combat");
        }
        row.combatHint.summary = jsonStr(item.at(L"compat_summary"));
        out.push_back(std::move(row));
    }
    return out;
}

std::vector<std::pair<int, int>> WorkshopStore::trackedVersions(std::wstring_view origin) const {
    std::lock_guard<std::recursive_mutex> lock(wsMutex());
    std::vector<std::pair<int, int>> out;
    Value doc;
    if (!loadStateDoc(stateFile(), doc))
        return out;
    if (const auto* items = doc.at(L"items"); items && items->type == Type::object) {
        for (const auto& [_, item] : items->members) {
            if (item.type != Type::object) continue;
            if (jsonStr(item.at(L"origin")) == origin) {
                const int wid = jsonInt(item.at(L"work_id"), 0);
                const int vid = jsonInt(item.at(L"version_id"), 0);
                if (wid > 0 && vid > 0)
                    out.emplace_back(wid, vid);
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

bool WorkshopStore::installZip(const std::vector<unsigned char>& zipBytes, const ReleaseMetadata* release,
                               InstalledWork& out, std::wstring& error) {
    PackageInspection info;
    ArchiveFiles files;
    if (!inspectPackage(zipBytes, info, files, error))
        return false;
    if (release) {
        if (release->sha256 != info.sha256 || release->fileSize != zipBytes.size() ||
            release->type != info.manifest.type || release->version != info.manifest.version) {
            error = L"发布元数据与压缩包内容不匹配。";
            return false;
        }
    }

    std::lock_guard<std::recursive_mutex> lock(wsMutex());
    Value doc;
    if (!loadStateDoc(stateFile(), doc)) {
        error = L"读取工坊安装记录失败。";
        return false;
    }
    const std::wstring origin = release ? release->origin : L"";
    if (isShaRevoked(doc, origin, info.sha256)) {
        error = L"此版本已被撤销，无法安装。";
        return false;
    }

    auto& items = doc.members[L"items"];
    std::string key;
    if (release && release->workId > 0) {
        for (const auto& [k, existing] : items.members) {
            if (existing.type == Type::object && jsonInt(existing.at(L"work_id"), 0) == release->workId &&
                jsonStr(existing.at(L"origin")) == origin) {
                key = files::utf8(k);
                break;
            }
        }
    }
    if (key.empty())
        key = files::uniqueId();
    const std::wstring wKey = files::fromUtf8(key);

    Value history = Value::array();
    if (const auto* old = items.at(wKey); old && old->type == Type::object) {
        if (jsonStr(old->at(L"type")) != info.manifest.type) {
            error = L"已安装作品的类型不可更改。";
            return false;
        }
        if (const auto* oldHist = old->at(L"history"); oldHist && oldHist->type == Type::array)
            history = *oldHist;
        const std::string oldSha = files::utf8(jsonStr(old->at(L"sha256")));
        if (!oldSha.empty() && oldSha != info.sha256) {
            InstalledVersion prev{};
            prev.origin = jsonStr(old->at(L"origin"));
            prev.workId = jsonInt(old->at(L"work_id"), 0);
            prev.versionId = jsonInt(old->at(L"version_id"), 0);
            prev.sha256 = oldSha;
            if (const auto* m = old->at(L"manifest"); m && m->type == Type::object)
                prev.manifest = manifestFromJson(*m);
            prev.version = prev.manifest.version;
            history.values.push_back(versionToJson(prev));
        }
    }

    std::error_code ec;
    fs::create_directories(packagesDir(), ec);
    const fs::path archivePath = packagesDir() / (files::fromUtf8(info.sha256) + L".zip");
    if (!files::write(archivePath, std::string_view(reinterpret_cast<const char*>(zipBytes.data()), zipBytes.size()))) {
        error = L"缓存工坊压缩包失败。";
        return false;
    }

    const fs::path dest = destinationFor(info.manifest.type, key);
    if (!writeTree(dest, files, key, error))
        return false;

    Value entry = Value::object();
    entry.members[L"origin"] = Value::text(origin);
    entry.members[L"work_id"] = Value::number(std::to_wstring(release ? release->workId : 0));
    entry.members[L"version_id"] = Value::number(std::to_wstring(release ? release->versionId : 0));
    entry.members[L"type"] = Value::text(info.manifest.type);
    entry.members[L"sha256"] = Value::text(files::fromUtf8(info.sha256));
    entry.members[L"manifest"] = manifestToJson(info.manifest);
    entry.members[L"history"] = std::move(history);
    entry.members[L"combat_preset"] = Value::number(std::to_wstring(info.combatHint.suggestedPreset));
    entry.members[L"compat_summary"] = Value::text(info.combatHint.summary);
    items.members[wKey] = std::move(entry);

    if (!saveStateDoc(stateFile(), doc)) {
        error = L"保存工坊安装状态失败。";
        return false;
    }

    out = {};
    out.id = key;
    out.origin = origin;
    out.workId = release ? release->workId : 0;
    out.versionId = release ? release->versionId : 0;
    out.type = info.manifest.type;
    out.version = info.manifest.version;
    out.name = info.manifest.name;
    out.manifest = info.manifest;
    out.installPath = dest;
    out.sha256 = info.sha256;
    out.combatHint = info.combatHint;
    out.canRollback = !items.members[wKey].at(L"history")->values.empty();
    return true;
}

bool WorkshopStore::installLocalFile(const fs::path& zipPath, InstalledWork& out, std::wstring& error) {
    std::vector<unsigned char> data;
    if (!readFileBytes(zipPath, data)) {
        error = L"无法读取本地 ZIP 文件。";
        return false;
    }
    return installZip(data, nullptr, out, error);
}

bool WorkshopStore::rollback(const std::string& id, InstalledWork& out, std::wstring& error) {
    std::lock_guard<std::recursive_mutex> lock(wsMutex());
    Value doc;
    if (!loadStateDoc(stateFile(), doc)) {
        error = L"读取工坊安装记录失败。";
        return false;
    }
    auto& items = doc.members[L"items"];
    const std::wstring wKey = files::fromUtf8(id);
    auto itCur = items.members.find(wKey);
    if (itCur == items.members.end() || itCur->second.type != Type::object) {
        error = L"未找到已安装的工坊作品。";
        return false;
    }
    auto& cur = itCur->second;
    auto itHist = cur.members.find(L"history");
    if (itHist == cur.members.end() || itHist->second.type != Type::array || itHist->second.values.empty()) {
        error = L"没有可回退的历史版本。";
        return false;
    }
    auto& hist = itHist->second;
    int prevIdx = -1;
    for (int i = static_cast<int>(hist.values.size()) - 1; i >= 0; --i) {
        const auto v = versionFromJson(hist.values[i]);
        if (!v.sha256.empty() && !isShaRevoked(doc, v.origin, v.sha256)) {
            prevIdx = i;
            break;
        }
    }
    if (prevIdx < 0) {
        error = L"没有未撤销的历史版本可回退。";
        return false;
    }
    const auto targetVer = versionFromJson(hist.values[prevIdx]);
    std::vector<unsigned char> zipBytes;
    if (!readFileBytes(packagesDir() / (files::fromUtf8(targetVer.sha256) + L".zip"), zipBytes) ||
        sha256Hex(zipBytes.data(), zipBytes.size()) != targetVer.sha256) {
        error = L"本地缓存的历史版本压缩包缺失或损坏。";
        return false;
    }
    PackageInspection info;
    ArchiveFiles files;
    if (!inspectPackage(zipBytes, info, files, error))
        return false;

    const fs::path dest = destinationFor(info.manifest.type, id);
    if (!writeTree(dest, files, id, error))
        return false;

    hist.values.resize(static_cast<std::size_t>(prevIdx));
    cur.members[L"origin"] = Value::text(targetVer.origin);
    cur.members[L"work_id"] = Value::number(std::to_wstring(targetVer.workId));
    cur.members[L"version_id"] = Value::number(std::to_wstring(targetVer.versionId));
    cur.members[L"sha256"] = Value::text(files::fromUtf8(targetVer.sha256));
    cur.members[L"manifest"] = manifestToJson(info.manifest);
    cur.members[L"combat_preset"] = Value::number(std::to_wstring(info.combatHint.suggestedPreset));
    cur.members[L"compat_summary"] = Value::text(info.combatHint.summary);

    if (!saveStateDoc(stateFile(), doc)) {
        error = L"保存工坊回退状态失败。";
        return false;
    }
    for (const auto& w : installed())
        if (w.id == id) {
            out = w;
            return true;
        }
    return true;
}

bool WorkshopStore::uninstall(const std::string& id, std::wstring& error) {
    std::lock_guard<std::recursive_mutex> lock(wsMutex());
    Value doc;
    if (!loadStateDoc(stateFile(), doc)) {
        error = L"读取工坊安装记录失败。";
        return false;
    }
    auto& items = doc.members[L"items"];
    const std::wstring wKey = files::fromUtf8(id);
    const auto it = items.members.find(wKey);
    if (it == items.members.end()) {
        error = L"未找到已安装的工坊作品。";
        return false;
    }
    const std::wstring type = jsonStr(it->second.at(L"type"));
    const fs::path dest = destinationFor(type, id);
    std::error_code ec;
    if (fs::exists(dest, ec)) {
        fs::remove_all(dest, ec);
        if (ec) {
            error = L"删除已安装工坊目录失败。";
            return false;
        }
    }
    items.members.erase(it);
    if (!saveStateDoc(stateFile(), doc)) {
        error = L"更新工坊状态失败。";
        return false;
    }
    return true;
}

bool WorkshopStore::applyUpdates(const std::vector<UpdateCheckItem>& updates, std::wstring_view origin) {
    std::lock_guard<std::recursive_mutex> lock(wsMutex());
    Value doc;
    if (!loadStateDoc(stateFile(), doc))
        return false;
    auto& revokedRoot = doc.members[L"revoked"];
    const std::wstring originKey(origin);
    if (!revokedRoot.at(originKey) || revokedRoot.at(originKey)->type != Type::object)
        revokedRoot.members[originKey] = Value::object();
    auto& bucket = revokedRoot.members[originKey];

    // Map known (work_id, version_id) -> sha256
    std::map<std::pair<int, int>, std::string> known;
    if (const auto* items = doc.at(L"items"); items && items->type == Type::object) {
        for (const auto& [_, item] : items->members) {
            if (jsonStr(item.at(L"origin")) == origin) {
                const int wid = jsonInt(item.at(L"work_id"), 0);
                const int vid = jsonInt(item.at(L"version_id"), 0);
                const std::string sha = files::utf8(jsonStr(item.at(L"sha256")));
                if (wid > 0 && vid > 0 && !sha.empty())
                    known[{wid, vid}] = sha;
            }
        }
    }
    for (const auto& u : updates) {
        const std::wstring k = std::to_wstring(u.workId) + L"/" + std::to_wstring(u.versionId);
        if (u.revoked) {
            if (auto it = known.find({u.workId, u.versionId}); it != known.end())
                bucket.members[k] = Value::text(files::fromUtf8(it->second));
        } else {
            bucket.members.erase(k);
        }
    }
    return saveStateDoc(stateFile(), doc);
}

} // namespace lite::workshop
