#pragma once
#include "client.h"
#include "zip_reader.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace lite::workshop {

struct PackageManifest {
    std::wstring type; // L"route", L"patrol", L"combat"
    std::wstring name;
    std::wstring version;
    std::wstring description;
    std::wstring changelog;
    std::vector<std::wstring> tags;
    std::vector<std::wstring> requiredCharacters;
};

struct CombatPresetHint {
    bool nativeCompatible{};
    int suggestedPreset{-1}; // 0=default, 1=cathbelle C1, 2=luruka half, 3=luruka full, -1=custom python
    std::wstring summary;
};

struct PackageInspection {
    PackageManifest manifest;
    std::string sha256;
    CombatPresetHint combatHint;
    bool hasCustomPython{};
};

struct InstalledVersion {
    std::wstring origin;
    int workId{};
    int versionId{};
    std::wstring version;
    std::string sha256;
    PackageManifest manifest;
};

struct InstalledWork {
    std::string id; // UUID key -> folder name "workshop-<id>"
    std::wstring origin;
    int workId{};
    int versionId{};
    std::wstring type;
    std::wstring version;
    std::wstring name;
    PackageManifest manifest;
    std::filesystem::path installPath;
    std::string sha256;
    bool revoked{};
    bool canRollback{};
    CombatPresetHint combatHint;
};

std::filesystem::path defaultWorkshopRoot();

bool inspectPackage(const std::vector<unsigned char>& zipBytes, PackageInspection& out, ArchiveFiles& outFiles,
                    std::wstring& error);

class WorkshopStore {
  public:
    WorkshopStore();
    WorkshopStore(std::filesystem::path workshopDir, std::filesystem::path routeDir, std::filesystem::path patrolDir,
                  std::filesystem::path combatDir);

    std::vector<InstalledWork> installed() const;
    std::vector<std::pair<int, int>> trackedVersions(std::wstring_view origin) const;
    bool installZip(const std::vector<unsigned char>& zipBytes, const ReleaseMetadata* release, InstalledWork& out,
                    std::wstring& error);
    bool installLocalFile(const std::filesystem::path& zipPath, InstalledWork& out, std::wstring& error);
    bool rollback(const std::string& id, InstalledWork& out, std::wstring& error);
    bool uninstall(const std::string& id, std::wstring& error);
    bool applyUpdates(const std::vector<UpdateCheckItem>& updates, std::wstring_view origin);

  private:
    std::filesystem::path destinationFor(std::wstring_view type, const std::string& id) const;
    std::filesystem::path stateFile() const { return workshopDir_ / L"installed.json"; }
    std::filesystem::path packagesDir() const { return workshopDir_ / L"packages"; }

    std::filesystem::path workshopDir_;
    std::filesystem::path routeDir_;
    std::filesystem::path patrolDir_;
    std::filesystem::path combatDir_;
};

} // namespace lite::workshop
