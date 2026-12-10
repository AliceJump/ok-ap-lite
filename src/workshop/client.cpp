#include "client.h"
#include "crypto.h"
#include "zip_reader.h"
#include "../daily/json.h"
#include "../local_files.h"
#include "../route/store.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace lite::workshop {
namespace {
using daily::json::Value;
using Type = Value::Type;

struct UrlParts {
    bool https{};
    std::wstring host;
    INTERNET_PORT port{};
    std::wstring pathAndQuery;
    std::wstring origin;
};

bool isLoopbackHost(std::wstring_view host) {
    return host == L"127.0.0.1" || host == L"localhost" || host == L"::1" || host == L"[::1]";
}

std::wstring lowerWide(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s)
        out.push_back((c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c);
    return out;
}

bool parseUrl(std::wstring_view url, bool allowLocalHttp, UrlParts& out) {
    const auto schemePos = url.find(L"://");
    if (schemePos == std::wstring_view::npos)
        return false;
    const std::wstring scheme = lowerWide(url.substr(0, schemePos));
    if (scheme != L"https" && scheme != L"http")
        return false;
    const bool https = (scheme == L"https");
    const std::wstring_view rest = url.substr(schemePos + 3);
    const auto pathPos = rest.find(L'/');
    const std::wstring_view authority = pathPos == std::wstring_view::npos ? rest : rest.substr(0, pathPos);
    if (authority.empty() || authority.find(L'@') != std::wstring_view::npos)
        return false;
    std::wstring host;
    INTERNET_PORT port = https ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT;
    const auto colon = authority.rfind(L':');
    if (colon != std::wstring_view::npos && authority.find(L']') == std::wstring_view::npos) {
        host = lowerWide(authority.substr(0, colon));
        try {
            const int p = std::stoi(std::wstring(authority.substr(colon + 1)));
            if (p <= 0 || p > 65535)
                return false;
            port = static_cast<INTERNET_PORT>(p);
        } catch (...) {
            return false;
        }
    } else {
        host = lowerWide(authority);
    }
    if (host.empty())
        return false;
    if (!https && !(allowLocalHttp && isLoopbackHost(host)))
        return false;
    out.https = https;
    out.host = host;
    out.port = port;
    out.pathAndQuery = pathPos == std::wstring_view::npos ? L"/" : std::wstring(rest.substr(pathPos));
    out.origin = scheme + L"://" + lowerWide(authority);
    return true;
}

std::wstring urlEncode(std::wstring_view value) {
    const std::string utf8 = files::utf8(value);
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring out;
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out.push_back(static_cast<wchar_t>(c));
        } else {
            out.push_back(L'%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0fu]);
        }
    }
    return out;
}

std::wstring envWide(const wchar_t* name) {
    const DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (!n)
        return {};
    std::wstring out(n, L'\0');
    const DWORD got = GetEnvironmentVariableW(name, out.data(), n);
    if (!got || got >= n)
        return {};
    out.resize(got);
    return out;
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

bool validSha256Hex(std::string_view s) {
    if (s.size() != 64)
        return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    return true;
}

int jsonInt(const Value* v, int fallback = 0) {
    if (!v || v->type != Type::number)
        return fallback;
    try {
        return std::stoi(v->scalar);
    } catch (...) {
        return fallback;
    }
}

std::uint64_t jsonU64(const Value* v, std::uint64_t fallback = 0) {
    if (!v || v->type != Type::number)
        return fallback;
    try {
        return std::stoull(v->scalar);
    } catch (...) {
        return fallback;
    }
}

double jsonDouble(const Value* v, double fallback = 0.0) {
    if (!v || v->type != Type::number)
        return fallback;
    try {
        return std::stod(v->scalar);
    } catch (...) {
        return fallback;
    }
}

std::wstring jsonStr(const Value* v) { return (v && v->type == Type::string) ? v->scalar : L""; }

bool parseReleaseJson(const Value& obj, ReleaseMetadata& out) {
    if (obj.type != Type::object)
        return false;
    out.workId = jsonInt(obj.at(L"work_id"), 0);
    out.versionId = jsonInt(obj.at(L"version_id"), 0);
    out.type = jsonStr(obj.at(L"type"));
    out.version = jsonStr(obj.at(L"version"));
    out.sha256 = files::utf8(jsonStr(obj.at(L"sha256")));
    out.fileSize = jsonU64(obj.at(L"file_size"), 0);
    out.signatureBase64 = files::utf8(jsonStr(obj.at(L"signature")));
    out.downloadUrl = jsonStr(obj.at(L"url"));
    return true;
}

WorkSummary parseWorkSummary(const Value& obj) {
    WorkSummary w{};
    w.id = jsonInt(obj.at(L"id"), 0);
    w.type = jsonStr(obj.at(L"type"));
    w.name = jsonStr(obj.at(L"name"));
    if (const auto* author = obj.at(L"author")) {
        if (author->type == Type::string)
            w.author = author->scalar;
        else if (author->type == Type::object)
            w.author = jsonStr(author->at(L"login"));
    }
    w.description = jsonStr(obj.at(L"description"));
    w.downloads = jsonInt(obj.at(L"downloads"), 0);
    w.likes = jsonInt(obj.at(L"likes"), 0);
    w.rating = jsonDouble(obj.at(L"rating"), 0.0);
    w.status = jsonStr(obj.at(L"status"));
    w.updatedAt = jsonStr(obj.at(L"updated_at"));
    if (const auto* latest = obj.at(L"latest_version"); latest && latest->type == Type::object) {
        w.latestVersionId = jsonInt(latest->at(L"id"), 0);
        w.latestVersion = jsonStr(latest->at(L"version"));
    } else {
        w.latestVersionId = jsonInt(obj.at(L"latest_version_id"), 0);
        w.latestVersion = jsonStr(obj.at(L"version"));
    }
    if (const auto* tags = obj.at(L"tags"); tags && tags->type == Type::array) {
        for (const auto& t : tags->values)
            if (t.type == Type::string && !t.scalar.empty())
                w.tags.push_back(t.scalar);
    }
    return w;
}

struct HttpResponse {
    DWORD status{};
    std::vector<unsigned char> body;
    std::wstring releaseHeader;
    std::wstring locationHeader;
};

class WinHttpSession {
  public:
    WinHttpSession() {
        lib_ = LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        open_ = fn<decltype(open_)>("WinHttpOpen");
        connect_ = fn<decltype(connect_)>("WinHttpConnect");
        request_ = fn<decltype(request_)>("WinHttpOpenRequest");
        timeouts_ = fn<decltype(timeouts_)>("WinHttpSetTimeouts");
        send_ = fn<decltype(send_)>("WinHttpSendRequest");
        receive_ = fn<decltype(receive_)>("WinHttpReceiveResponse");
        headers_ = fn<decltype(headers_)>("WinHttpQueryHeaders");
        read_ = fn<decltype(read_)>("WinHttpReadData");
        close_ = fn<decltype(close_)>("WinHttpCloseHandle");
        option_ = fn<decltype(option_)>("WinHttpSetOption");
    }
    ~WinHttpSession() {
        if (lib_)
            FreeLibrary(lib_);
    }

    bool execute(const wchar_t* method, std::wstring url, bool allowLocalHttp, const std::string* jsonBody,
                 std::size_t maxBytes, bool followBinaryRedirects, HttpResponse& out, std::wstring& error) const {
        if (!open_ || !connect_ || !request_ || !timeouts_ || !send_ || !receive_ || !headers_ || !read_ || !close_ ||
            !option_) {
            error = L"无法加载 WinHTTP 网络组件。";
            return false;
        }
        HINTERNET session = open_(L"ok-ap-lite-workshop/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
        if (!session) {
            error = L"初始化网络会话失败。";
            return false;
        }
        timeouts_(session, 5000, 10000, 10000, 45000);
        struct CloseSession {
            decltype(&WinHttpCloseHandle) close;
            HINTERNET h;
            ~CloseSession() { if (h) close(h); }
        } sGuard{close_, session};

        for (int hops = 0; hops < 4; ++hops) {
            UrlParts parts{};
            if (!parseUrl(url, allowLocalHttp, parts)) {
                error = L"无效的工坊服务地址（仅支持 HTTPS）。";
                return false;
            }
            HINTERNET conn = connect_(session, parts.host.c_str(), parts.port, 0);
            if (!conn) {
                error = L"无法连接工坊服务器。";
                return false;
            }
            CloseSession cGuard{close_, conn};
            const DWORD flags = parts.https ? WINHTTP_FLAG_SECURE : 0u;
            HINTERNET req =
                request_(conn, method, parts.pathAndQuery.c_str(), nullptr, WINHTTP_NO_REFERER,
                         WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
            if (!req) {
                error = L"创建网络请求失败。";
                return false;
            }
            CloseSession rGuard{close_, req};

            DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
            option_(req, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

            const wchar_t* extraHdrs = jsonBody ? L"Content-Type: application/json\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS;
            const DWORD hdrLen = jsonBody ? static_cast<DWORD>(-1L) : 0u;
            const LPVOID bodyPtr = jsonBody && !jsonBody->empty() ? const_cast<char*>(jsonBody->data()) : WINHTTP_NO_REQUEST_DATA;
            const DWORD bodyLen = jsonBody ? static_cast<DWORD>(jsonBody->size()) : 0u;

            if (!send_(req, extraHdrs, hdrLen, bodyPtr, bodyLen, bodyLen, 0) || !receive_(req, nullptr)) {
                error = L"工坊网络请求失败，请检查网络连接。";
                return false;
            }

            DWORD status = 0;
            DWORD statusSz = sizeof(status);
            if (!headers_(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &statusSz,
                          nullptr)) {
                error = L"读取工坊响应状态码失败。";
                return false;
            }

            auto queryHeaderStr = [&](DWORD infoLevel, const wchar_t* customName) -> std::wstring {
                DWORD sz = 0;
                headers_(req, infoLevel, customName, nullptr, &sz, nullptr);
                if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || sz < sizeof(wchar_t))
                    return {};
                std::wstring buf(sz / sizeof(wchar_t), L'\0');
                if (!headers_(req, infoLevel, customName, buf.data(), &sz, nullptr))
                    return {};
                while (!buf.empty() && buf.back() == L'\0')
                    buf.pop_back();
                return buf;
            };

            if (followBinaryRedirects && (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)) {
                const std::wstring loc = queryHeaderStr(WINHTTP_QUERY_LOCATION, nullptr);
                if (loc.empty()) {
                    error = L"工坊重定向响应缺少目标地址。";
                    return false;
                }
                if (loc.rfind(L"https://", 0) == 0 || loc.rfind(L"http://", 0) == 0)
                    url = loc;
                else if (!loc.empty() && loc.front() == L'/')
                    url = parts.origin + loc;
                else
                    url = parts.origin + L"/" + loc;
                jsonBody = nullptr;
                continue;
            }

            out = {};
            out.status = status;
            out.releaseHeader = queryHeaderStr(WINHTTP_QUERY_CUSTOM, L"X-Workshop-Release");

            std::array<unsigned char, 65536> buf{};
            for (;;) {
                DWORD got = 0;
                if (!read_(req, buf.data(), static_cast<DWORD>(buf.size()), &got)) {
                    error = L"读取工坊响应数据失败。";
                    return false;
                }
                if (got == 0)
                    break;
                if (out.body.size() + got > maxBytes) {
                    error = L"工坊响应体超过大小限制。";
                    return false;
                }
                out.body.insert(out.body.end(), buf.data(), buf.data() + got);
            }
            if (status < 200 || status >= 300) {
                std::wstring detail;
                if (!out.body.empty()) {
                    Value errDoc;
                    const std::wstring txt = files::fromUtf8(
                        std::string_view(reinterpret_cast<const char*>(out.body.data()), out.body.size()));
                    if (daily::json::parse(txt, errDoc) && errDoc.type == Type::object)
                        detail = jsonStr(errDoc.at(L"error"));
                }
                error = L"工坊服务返回 HTTP " + std::to_wstring(status) + (detail.empty() ? L"" : L" · " + detail);
                return false;
            }
            return true;
        }
        error = L"工坊重定向次数过多。";
        return false;
    }

  private:
    template <class F> F fn(const char* name) const {
        const auto raw = lib_ ? GetProcAddress(lib_, name) : nullptr;
        F f{};
        static_assert(sizeof(f) == sizeof(raw));
        std::memcpy(&f, &raw, sizeof(f));
        return f;
    }
    HMODULE lib_{};
    decltype(&WinHttpOpen) open_{};
    decltype(&WinHttpConnect) connect_{};
    decltype(&WinHttpOpenRequest) request_{};
    decltype(&WinHttpSetTimeouts) timeouts_{};
    decltype(&WinHttpSendRequest) send_{};
    decltype(&WinHttpReceiveResponse) receive_{};
    decltype(&WinHttpQueryHeaders) headers_{};
    decltype(&WinHttpReadData) read_{};
    decltype(&WinHttpCloseHandle) close_{};
    decltype(&WinHttpSetOption) option_{};
};

} // namespace

bool verifyRelease(const ReleaseMetadata& release, const unsigned char publicKey[32], int expectedWorkId,
                   int expectedVersionId, std::wstring& error) {
    if (release.workId != expectedWorkId || release.versionId != expectedVersionId ||
        (release.type != L"route" && release.type != L"patrol" && release.type != L"combat") ||
        !validSemver(release.version) || !validSha256Hex(release.sha256) || release.fileSize == 0 ||
        release.fileSize > kMaxArchiveBytes) {
        error = L"工坊发布元数据格式无效。";
        return false;
    }
    std::vector<unsigned char> sig;
    if (!route::decodeBase64(release.signatureBase64, sig) || sig.size() != 64) {
        error = L"工坊发布签名编码无效。";
        return false;
    }
    const std::string msg = "ok-ap-v1\n" + std::to_string(release.workId) + "\n" +
                            std::to_string(release.versionId) + "\n" + files::utf8(release.type) + "\n" +
                            files::utf8(release.version) + "\n" + release.sha256 + "\n" +
                            std::to_string(release.fileSize);
    if (!verifyEd25519(sig.data(), reinterpret_cast<const unsigned char*>(msg.data()), msg.size(), publicKey)) {
        error = L"工坊发布 Ed25519 签名校验失败。";
        return false;
    }
    return true;
}

WorkshopClient::WorkshopClient(std::wstring origin) {
    std::wstring chosen = !origin.empty() ? std::move(origin) : envWide(L"OK_AP_WORKSHOP_URL");
    if (chosen.empty())
        chosen = kDefaultOrigin;
    UrlParts p{};
    if (parseUrl(chosen, true, p)) {
        origin_ = p.origin;
        localAllowed_ = isLoopbackHost(p.host);
    } else {
        origin_ = kDefaultOrigin;
    }
    const std::wstring envMirror = envWide(L"OK_AP_WORKSHOP_MIRROR");
    if (!envMirror.empty()) {
        UrlParts mp{};
        if (parseUrl(envMirror, localAllowed_, mp))
            mirror_ = mp.origin;
    }
}

bool WorkshopClient::resolvePublicKey(std::array<unsigned char, 32>& out, std::wstring& error) const {
    std::string b64 = files::utf8(envWide(L"OK_AP_WORKSHOP_PUBLIC_KEY"));
    if (b64.empty() && origin_ == kDefaultOrigin)
        b64 = kOfficialPublicKeyBase64;
    if (!b64.empty()) {
        std::vector<unsigned char> decoded;
        if (!route::decodeBase64(b64, decoded) || decoded.size() != 32) {
            error = L"工坊公钥格式无效。";
            return false;
        }
        std::memcpy(out.data(), decoded.data(), 32);
        return true;
    }
    WinHttpSession http;
    HttpResponse resp;
    if (!http.execute(L"GET", origin_ + L"/api/v1/config", localAllowed_, nullptr, 65536, false, resp, error))
        return false;
    Value doc;
    const std::wstring txt =
        files::fromUtf8(std::string_view(reinterpret_cast<const char*>(resp.body.data()), resp.body.size()));
    if (!daily::json::parse(txt, doc) || doc.type != Type::object || jsonInt(doc.at(L"api_version"), 0) != 1) {
        error = L"不支持的工坊 API 版本。";
        return false;
    }
    std::vector<unsigned char> decoded;
    if (!route::decodeBase64(files::utf8(jsonStr(doc.at(L"public_key"))), decoded) || decoded.size() != 32) {
        error = L"服务器返回的工坊公钥无效。";
        return false;
    }
    std::memcpy(out.data(), decoded.data(), 32);
    return true;
}

bool WorkshopClient::fetchCatalog(const CatalogQuery& query, CatalogPage& out, std::wstring& error) const {
    std::wstring qs = L"?page=" + std::to_wstring(std::max(1, query.page)) + L"&page_size=" +
                      std::to_wstring(std::clamp(query.pageSize, 1, 48));
    if (!query.type.empty())
        qs += L"&type=" + urlEncode(query.type);
    if (!query.sort.empty())
        qs += L"&sort=" + urlEncode(query.sort);
    if (!query.query.empty())
        qs += L"&q=" + urlEncode(query.query);
    if (!query.tag.empty())
        qs += L"&tag=" + urlEncode(query.tag);

    WinHttpSession http;
    HttpResponse resp;
    if (!http.execute(L"GET", origin_ + L"/api/v1/works" + qs, localAllowed_, nullptr, 2 * 1024 * 1024, false, resp,
                      error)) {
        if (mirror_.empty() || !http.execute(L"GET", mirror_ + L"/api/v1/works" + qs, localAllowed_, nullptr,
                                             2 * 1024 * 1024, false, resp, error))
            return false;
    }
    Value doc;
    const std::wstring txt =
        files::fromUtf8(std::string_view(reinterpret_cast<const char*>(resp.body.data()), resp.body.size()));
    if (!daily::json::parse(txt, doc) || doc.type != Type::object) {
        error = L"工坊目录 JSON 解析失败。";
        return false;
    }
    out = {};
    out.total = jsonInt(doc.at(L"total"), 0);
    out.page = jsonInt(doc.at(L"page"), query.page);
    out.pageSize = jsonInt(doc.at(L"page_size"), query.pageSize);
    if (const auto* items = doc.at(L"items"); items && items->type == Type::array) {
        for (const auto& item : items->values)
            if (item.type == Type::object)
                out.items.push_back(parseWorkSummary(item));
    }
    return true;
}

bool WorkshopClient::fetchDetail(int workId, WorkDetail& out, std::wstring& error) const {
    const std::wstring path = L"/api/v1/works/" + std::to_wstring(workId);
    WinHttpSession http;
    HttpResponse resp;
    if (!http.execute(L"GET", origin_ + path, localAllowed_, nullptr, 2 * 1024 * 1024, false, resp, error)) {
        if (mirror_.empty() ||
            !http.execute(L"GET", mirror_ + path, localAllowed_, nullptr, 2 * 1024 * 1024, false, resp, error))
            return false;
    }
    Value doc;
    const std::wstring txt =
        files::fromUtf8(std::string_view(reinterpret_cast<const char*>(resp.body.data()), resp.body.size()));
    if (!daily::json::parse(txt, doc) || doc.type != Type::object) {
        error = L"工坊作品详情 JSON 解析失败。";
        return false;
    }
    out = {};
    out.summary = parseWorkSummary(doc);
    out.changelog = jsonStr(doc.at(L"changelog"));
    if (const auto* versions = doc.at(L"versions"); versions && versions->type == Type::array) {
        for (const auto& v : versions->values) {
            if (v.type != Type::object)
                continue;
            WorkVersionSummary vs{};
            vs.id = jsonInt(v.at(L"id"), 0);
            vs.version = jsonStr(v.at(L"version"));
            vs.changelog = jsonStr(v.at(L"changelog"));
            vs.createdAt = jsonStr(v.at(L"created_at"));
            if (const auto* rev = v.at(L"revoked"); rev && rev->type == Type::boolean)
                vs.revoked = (rev->scalar == L"true");
            if (out.summary.latestVersionId == 0 && !vs.revoked) {
                out.summary.latestVersionId = vs.id;
                out.summary.latestVersion = vs.version;
                if (out.changelog.empty())
                    out.changelog = vs.changelog;
            }
            out.versions.push_back(std::move(vs));
        }
    }
    return true;
}

bool WorkshopClient::downloadRelease(int workId, int versionId, std::vector<unsigned char>& outZip,
                                     ReleaseMetadata& outRelease, std::wstring& error) const {
    std::array<unsigned char, 32> pubKey{};
    if (!resolvePublicKey(pubKey, error))
        return false;

    const std::wstring path = L"/api/v1/works/" + std::to_wstring(workId) + L"/download?version_id=" +
                              std::to_wstring(versionId) + L"&format=zip";
    WinHttpSession http;
    HttpResponse resp;
    if (!http.execute(L"GET", origin_ + path, localAllowed_, nullptr, kMaxArchiveBytes, true, resp, error)) {
        if (mirror_.empty() ||
            !http.execute(L"GET", mirror_ + path, localAllowed_, nullptr, kMaxArchiveBytes, true, resp, error))
            return false;
    }

    ReleaseMetadata meta{};
    if (!resp.releaseHeader.empty()) {
        Value relDoc;
        if (!daily::json::parse(resp.releaseHeader, relDoc) || !parseReleaseJson(relDoc, meta)) {
            error = L"解析 X-Workshop-Release 响应头失败。";
            return false;
        }
        if (!verifyRelease(meta, pubKey.data(), workId, versionId, error))
            return false;
        outZip = std::move(resp.body);
    } else {
        Value relDoc;
        const std::wstring txt =
            files::fromUtf8(std::string_view(reinterpret_cast<const char*>(resp.body.data()), resp.body.size()));
        if (!daily::json::parse(txt, relDoc) || !parseReleaseJson(relDoc, meta)) {
            error = L"解析工坊下载元数据失败。";
            return false;
        }
        if (!verifyRelease(meta, pubKey.data(), workId, versionId, error))
            return false;
        HttpResponse fileResp;
        const std::wstring fileUrl =
            !meta.downloadUrl.empty() ? meta.downloadUrl : (origin_ + L"/api/v1/versions/" + std::to_wstring(versionId) + L"/file");
        if (!http.execute(L"GET", fileUrl, localAllowed_, nullptr, static_cast<std::size_t>(meta.fileSize), true,
                          fileResp, error))
            return false;
        outZip = std::move(fileResp.body);
    }

    if (outZip.size() != meta.fileSize || sha256Hex(outZip.data(), outZip.size()) != meta.sha256) {
        outZip.clear();
        error = L"下载的工坊压缩包 SHA-256 校验失败。";
        return false;
    }
    meta.origin = origin_;
    outRelease = std::move(meta);
    return true;
}

bool WorkshopClient::checkUpdates(const std::vector<std::pair<int, int>>& tracked, std::vector<UpdateCheckItem>& out,
                                  std::wstring& error) const {
    out.clear();
    if (tracked.empty())
        return true;
    WinHttpSession http;
    for (std::size_t start = 0; start < tracked.size(); start += 100) {
        Value req = Value::object();
        Value arr = Value::array();
        const std::size_t end = std::min(tracked.size(), start + 100);
        for (std::size_t i = start; i < end; ++i) {
            Value row = Value::object();
            row.members[L"work_id"] = Value::number(std::to_wstring(tracked[i].first));
            row.members[L"version_id"] = Value::number(std::to_wstring(tracked[i].second));
            arr.values.push_back(std::move(row));
        }
        req.members[L"items"] = std::move(arr);
        const std::string body = files::utf8(daily::json::stringifyCompact(req));
        HttpResponse resp;
        if (!http.execute(L"POST", origin_ + L"/api/v1/updates", localAllowed_, &body, 2 * 1024 * 1024, false, resp,
                          error))
            return false;
        Value doc;
        const std::wstring txt =
            files::fromUtf8(std::string_view(reinterpret_cast<const char*>(resp.body.data()), resp.body.size()));
        if (!daily::json::parse(txt, doc) || doc.type != Type::object) {
            error = L"工坊更新检查响应无效。";
            return false;
        }
        if (const auto* items = doc.at(L"items"); items && items->type == Type::array) {
            for (const auto& item : items->values) {
                if (item.type != Type::object)
                    continue;
                UpdateCheckItem u{};
                u.workId = jsonInt(item.at(L"work_id"), 0);
                u.versionId = jsonInt(item.at(L"version_id"), 0);
                if (const auto* rev = item.at(L"revoked"); rev && rev->type == Type::boolean)
                    u.revoked = (rev->scalar == L"true");
                if (const auto* latest = item.at(L"latest"); latest && latest->type == Type::object) {
                    u.latestVersionId = jsonInt(latest->at(L"id"), 0);
                    u.latestVersion = jsonStr(latest->at(L"version"));
                }
                out.push_back(std::move(u));
            }
        }
    }
    return true;
}

} // namespace lite::workshop
