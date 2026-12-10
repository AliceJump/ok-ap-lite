#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace lite::components {
enum class PackId { runtime, vision, ocrCore, ocrMain, ocrKo, ocrRegex, uiLocales, maps };
struct Package {
    PackId id{};
    std::wstring name, asset;
    std::string sha256;
    std::uint64_t downloadBytes{}, installedBytes{};
};
const std::vector<Package>& catalog();
const Package* package(PackId id);
// Both editions look here for offline archives. The full ZIP also includes an installed store.
const std::filesystem::path& adjacentComponents();
// An installed directory only becomes visible after verification and atomic
// publication of the entire package. No lookup initiates a network request.
std::filesystem::path installedRoot(PackId id);
std::filesystem::path installedFile(PackId id,const std::filesystem::path& relative);
bool installed(PackId id);
void cleanupOldVersions(PackId id);
void cleanupOldVersions();
bool removeLocal(PackId id,std::wstring* error=nullptr);
bool installLocal(PackId id,const std::filesystem::path& source,std::wstring* error=nullptr,
                  const std::atomic<bool>* cancel=nullptr);
bool installOnline(PackId id,std::wstring* error=nullptr,const std::atomic<bool>* cancel=nullptr);
bool onlineAvailable();
// Readers in this native module only. Other processes are protected by the file lease.
bool holdsLease(PackId id);
std::wstring_view idName(PackId id);
const Package* byName(std::wstring_view id);

// Held by path-based users while a component is loaded. Installation and
// removal take the exclusive side of this lock outside the version directory.
class Lease {
public:
    Lease() = default;
    ~Lease();
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    Lease(Lease&& other) noexcept;
    Lease& operator=(Lease&& other) noexcept;
    bool acquire(PackId id);
    void reset();
private:
    void* handle_{};
    PackId id_{};
};
} // namespace lite::components
