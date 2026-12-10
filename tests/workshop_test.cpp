#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "workshop/client.h"
#include "workshop/crypto.h"
#include "workshop/store.h"
#include "workshop/zip_reader.h"
#include "route/store.h"
#include "patrol/store.h"
#include "map/catalog.h"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace lite;
using namespace lite::workshop;
namespace fs = std::filesystem;

void check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "workshop_test FAILED: %s\n", msg);
        throw std::runtime_error(msg);
    }
}

std::vector<unsigned char> hexBytes(const char* hex) {
    std::vector<unsigned char> out;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    const std::size_t n = std::strlen(hex);
    for (std::size_t i = 0; i + 1 < n; i += 2)
        out.push_back(static_cast<unsigned char>((nib(hex[i]) << 4) | nib(hex[i + 1])));
    return out;
}

struct TempDir {
    fs::path dir;
    TempDir() {
        dir = fs::temp_directory_path() / (L"okap-ws-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                           std::to_wstring(GetTickCount64()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

void testCrypto() {
    check(sha256Hex(nullptr, 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "sha256 empty");
    const unsigned char abc[] = {'a', 'b', 'c'};
    check(sha256Hex(abc, 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256 abc");

    // RFC 8032 Section 7.1 TEST 1 (empty message)
    {
        const auto pk = hexBytes("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
        auto sig = hexBytes(
            "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
            "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
        check(verifyEd25519(sig.data(), nullptr, 0, pk.data()), "RFC 8032 vector 1 valid");
        sig[0] ^= 1;
        check(!verifyEd25519(sig.data(), nullptr, 0, pk.data()), "RFC 8032 vector 1 rejects tampered sig");
    }
    // RFC 8032 Section 7.1 TEST 2 (1-byte message 0x72)
    {
        const auto pk = hexBytes("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c");
        const auto sig = hexBytes(
            "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
            "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00");
        const unsigned char msg[1]{0x72};
        check(verifyEd25519(sig.data(), msg, 1, pk.data()), "RFC 8032 vector 2 valid");
        const unsigned char bad[1]{0x73};
        check(!verifyEd25519(sig.data(), bad, 1, pk.data()), "RFC 8032 vector 2 rejects tampered msg");
    }
    // RFC 8032 Section 7.1 TEST 3 (2-byte message 0xaf82)
    {
        const auto pk = hexBytes("fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025");
        const auto sig = hexBytes(
            "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
            "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a");
        const unsigned char msg[2]{0xaf, 0x82};
        check(verifyEd25519(sig.data(), msg, 2, pk.data()), "RFC 8032 vector 3 valid");
    }
}

void testZipAndDeflate() {
    // Test raw RFC 1951 dynamic-Huffman DEFLATE stream (btype=2, 1144 bytes -> 147 bytes).
    std::string payload;
    for (int i = 0; i < 25; ++i)
        payload += "ok-ap-lite workshop dynamic huffman test! ";
    for (int ch = 32; ch < 126; ++ch)
        payload.push_back(static_cast<char>(ch));
    static constexpr unsigned char kDynDeflate[147]{
        237, 202, 85,  2,   130, 48,  0,   0,   208, 171, 12,  187, 176, 187, 187, 187, 91,  39,  33,  72,  12,
        97,  136, 24,  119, 247, 32,  242, 190, 31,  18,  72,  168, 144, 34,  143, 25,  96,  32,  85,  208, 56,
        164, 0,   218, 148, 161, 196, 83,  128, 211, 89,  86,  130, 50,  192, 140, 134, 9,   128, 172, 105, 77,
        107, 254, 205, 4,   132, 205, 238, 112, 186, 220, 30,  175, 207, 31,  32,  131, 161, 112, 36,  26,  139,
        39,  146, 169, 116, 38,  155, 203, 23,  138, 165, 114, 165, 90,  171, 55,  154, 173, 118, 167, 219, 235,
        15,  134, 163, 241, 100, 58,  155, 47,  150, 171, 245, 102, 187, 219, 31,  142, 167, 51,  188, 80,  52,
        195, 94,  57,  254, 38,  136, 146, 140, 148, 187, 170, 97,  253, 97,  60,  205, 215, 251, 243, 253, 1};
    std::vector<unsigned char> inflated;
    check(inflateRaw(kDynDeflate, sizeof(kDynDeflate), inflated, payload.size() + 64), "inflateRaw dynamic Huffman");
    check(inflated.size() == payload.size() && std::memcmp(inflated.data(), payload.data(), payload.size()) == 0,
          "inflateRaw dynamic Huffman matches original bytes");

    // Path safety checks
    check(validPackagePath("manifest.json") && validPackagePath("subroutes/0001/0001.jsonl"), "valid paths");
    check(!validPackagePath("../evil.py") && !validPackagePath(".hidden") && !validPackagePath("CON.txt") &&
              !validPackagePath("__pycache__/a.py") && !validPackagePath("a\\b.json"),
          "reject unsafe paths");
    check(allowedPackageSuffix("route.json") && allowedPackageSuffix("0001.jsonl") && allowedPackageSuffix("meta.py"),
          "allowed suffixes");
    check(!allowedPackageSuffix("evil.exe") && !allowedPackageSuffix("script.bat"), "reject executable suffixes");

    // Stored ZIP roundtrip
    ArchiveFiles files;
    files["manifest.json"] = {'{', '}'};
    files["notes.txt"] = {'o', 'k'};
    const auto zip = packZipStored(files);
    ArchiveFiles unpacked;
    std::wstring err;
    check(unpackZip(zip.data(), zip.size(), unpacked, err) && unpacked == files, "pack/unpack roundtrip");
}

void testStoreLifecycle(const fs::path& mapAssets) {
    map::Catalog catalog;
    check(catalog.load(mapAssets), "load catalog");
    const map::Area* area = nullptr;
    const map::Waypoint* wp = nullptr;
    for (const auto& a : catalog.areas()) {
        const auto deps = patrol::departures(a);
        if (!deps.empty()) {
            area = &a;
            wp = deps[0];
            break;
        }
    }
    check(area && wp && wp->spawn, "found departure");

    TempDir tmp;
    WorkshopStore ws(tmp.dir / L"workshop", tmp.dir / L"route", tmp.dir / L"patrols", tmp.dir / L"combat");

    auto makePatrolZip = [&](const std::string& ver, const std::string& title) {
        ArchiveFiles f;
        const std::string manifest =
            "{\"schema_version\":1,\"api_version\":1,\"type\":\"patrol\",\"name\":\"" + title +
            "\",\"version\":\"" + ver + "\",\"description\":\"test patrol\",\"changelog\":\"init\"}";
        const std::string patrolJson =
            "{\"version\":1,\"name\":\"" + title + "\",\"area\":" + std::to_string(area->id) + ",\"waypoint\":" +
            std::to_string(wp->id) + ",\"points\":[{\"x\":" + std::to_string(wp->spawn->x) + ",\"z\":" +
            std::to_string(wp->spawn->y) + ",\"height\":0,\"options\":{}}],\"options\":{}}";
        f["manifest.json"].assign(manifest.begin(), manifest.end());
        f["patrol.json"].assign(patrolJson.begin(), patrolJson.end());
        return packZipStored(f);
    };

    // 1. Install v1.0.0 patrol work
    const auto zip1 = makePatrolZip("1.0.0", "Community Patrol");
    ReleaseMetadata rel1{};
    rel1.origin = kDefaultOrigin;
    rel1.workId = 42;
    rel1.versionId = 100;
    rel1.type = L"patrol";
    rel1.version = L"1.0.0";
    rel1.sha256 = sha256Hex(zip1.data(), zip1.size());
    rel1.fileSize = zip1.size();

    InstalledWork item1;
    std::wstring err;
    check(ws.installZip(zip1, &rel1, item1, err), "install patrol v1.0.0");
    check(item1.type == L"patrol" && item1.version == L"1.0.0" && !item1.canRollback, "v1.0.0 metadata");

    // Verify PatrolStore can directly load the installed workshop patrol!
    patrol::PatrolStore pstore(tmp.dir / L"patrols");
    patrol::Patrol loadedPatrol;
    const std::wstring folderKey = item1.installPath.filename().wstring();
    check(pstore.load(folderKey, catalog, loadedPatrol, err) && loadedPatrol.runnable(),
          "PatrolStore loads installed workshop patrol directly");

    // 2. Upgrade to v1.1.0 and rollback to v1.0.0
    const auto zip2 = makePatrolZip("1.1.0", "Community Patrol");
    ReleaseMetadata rel2 = rel1;
    rel2.versionId = 101;
    rel2.version = L"1.1.0";
    rel2.sha256 = sha256Hex(zip2.data(), zip2.size());
    rel2.fileSize = zip2.size();

    InstalledWork item2;
    check(ws.installZip(zip2, &rel2, item2, err), "upgrade patrol to v1.1.0");
    check(item2.id == item1.id && item2.version == L"1.1.0" && item2.canRollback, "upgrade keeps UUID & history");

    InstalledWork rolled;
    check(ws.rollback(item2.id, rolled, err) && rolled.version == L"1.0.0" && !rolled.canRollback,
          "rollback restores v1.0.0");

    // 3. Combat preset compatibility inspection
    ArchiveFiles cf;
    const std::string cManifest =
        "{\"schema_version\":1,\"api_version\":1,\"type\":\"combat\",\"name\":\"Cathbelle C1\",\"version\":\"1.0.0\"}";
    const std::string cMeta =
        "from src.combat.default_scheduler import DefaultScheduler\n"
        "META = {'name': 'Cathbelle C1', 'scheduler': DefaultScheduler, 'chars': (None, None, None), 'cathbelle_c1': True}\n";
    cf["manifest.json"].assign(cManifest.begin(), cManifest.end());
    cf["meta.py"].assign(cMeta.begin(), cMeta.end());
    const auto czip = packZipStored(cf);
    InstalledWork cItem;
    check(ws.installZip(czip, nullptr, cItem, err), "install local combat preset ZIP");
    check(cItem.combatHint.nativeCompatible && cItem.combatHint.suggestedPreset == 1,
          "detects native Cathbelle C1 combat preset");

    // 4. Revocation blocks reinstall
    check(ws.applyUpdates({{42, 100, true, 0, L""}}, kDefaultOrigin), "mark v1.0.0 revoked");
    check(ws.uninstall(item1.id, err) && !fs::exists(item1.installPath), "uninstall removes directory");
    InstalledWork blocked;
    check(!ws.installZip(zip1, &rel1, blocked, err), "revoked archive blocked from reinstall");
}

} // namespace

int main(int argc, char** argv) {
    try {
        const fs::path mapAssets = argc > 1 ? fs::path(argv[1]) : fs::path("assets/map");
        testCrypto();
        testZipAndDeflate();
        testStoreLifecycle(mapAssets);
        std::puts("workshop_test passed.");
        return 0;
    } catch (...) {
        return 1;
    }
}
