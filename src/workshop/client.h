#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lite::workshop {

inline constexpr wchar_t kDefaultOrigin[] = L"https://ok-ap-workshop.longersausage.com";
inline constexpr char kOfficialPublicKeyBase64[] = "iOeumtr5T/46Q6AHwfSSNdrDB5a1e+9ZZ4bm7fgtslw=";

struct ReleaseMetadata {
    std::wstring origin;
    int workId{};
    int versionId{};
    std::wstring type;    // L"route", L"patrol", L"combat"
    std::wstring version; // semver e.g. L"1.0.0"
    std::string sha256;
    std::uint64_t fileSize{};
    std::string signatureBase64;
    std::wstring downloadUrl;
};

struct WorkVersionSummary {
    int id{};
    std::wstring version;
    std::wstring changelog;
    std::wstring createdAt;
    bool revoked{};
};

struct WorkSummary {
    int id{};
    std::wstring type; // route / patrol / combat
    std::wstring name;
    std::wstring author;
    std::wstring description;
    std::wstring latestVersion;
    int latestVersionId{};
    int downloads{};
    int likes{};
    double rating{};
    std::vector<std::wstring> tags;
    std::wstring status;
    std::wstring updatedAt;
};

struct WorkDetail {
    WorkSummary summary;
    std::wstring changelog;
    std::vector<WorkVersionSummary> versions;
};

struct CatalogQuery {
    std::wstring type; // empty = all, or "route" / "patrol" / "combat"
    std::wstring sort = L"updated"; // updated / downloads / likes / rating
    std::wstring query;
    std::wstring tag;
    int page = 1;
    int pageSize = 12;
};

struct CatalogPage {
    std::vector<WorkSummary> items;
    int total{};
    int page{1};
    int pageSize{12};
};

struct UpdateCheckItem {
    int workId{};
    int versionId{};
    bool revoked{};
    int latestVersionId{};
    std::wstring latestVersion;
};

// Verify Ed25519 signature + field invariants against the pinned public key.
bool verifyRelease(const ReleaseMetadata& release, const unsigned char publicKey[32], int expectedWorkId,
                   int expectedVersionId, std::wstring& error);

class WorkshopClient {
  public:
    explicit WorkshopClient(std::wstring origin = L"");

    const std::wstring& origin() const { return origin_; }

    bool fetchCatalog(const CatalogQuery& query, CatalogPage& out, std::wstring& error) const;
    bool fetchDetail(int workId, WorkDetail& out, std::wstring& error) const;
    bool downloadRelease(int workId, int versionId, std::vector<unsigned char>& outZip, ReleaseMetadata& outRelease,
                         std::wstring& error) const;
    bool checkUpdates(const std::vector<std::pair<int, int>>& tracked, std::vector<UpdateCheckItem>& out,
                      std::wstring& error) const;

  private:
    bool resolvePublicKey(std::array<unsigned char, 32>& out, std::wstring& error) const;

    std::wstring origin_;
    std::wstring mirror_;
    bool localAllowed_{};
};

} // namespace lite::workshop
