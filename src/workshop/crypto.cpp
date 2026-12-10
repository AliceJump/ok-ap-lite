#include "crypto.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <cstring>
#include <vector>

namespace lite::workshop {
namespace {

struct BcryptHash {
    HMODULE lib = LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template <class F> F fn(const char* name) const {
        const auto raw = lib ? GetProcAddress(lib, name) : nullptr;
        F f{};
        static_assert(sizeof(f) == sizeof(raw));
        std::memcpy(&f, &raw, sizeof(f));
        return f;
    }
    decltype(&BCryptOpenAlgorithmProvider) open = fn<decltype(open)>("BCryptOpenAlgorithmProvider");
    decltype(&BCryptCloseAlgorithmProvider) close = fn<decltype(close)>("BCryptCloseAlgorithmProvider");
    decltype(&BCryptCreateHash) create = fn<decltype(create)>("BCryptCreateHash");
    decltype(&BCryptDestroyHash) destroy = fn<decltype(destroy)>("BCryptDestroyHash");
    decltype(&BCryptHashData) update = fn<decltype(update)>("BCryptHashData");
    decltype(&BCryptFinishHash) finish = fn<decltype(finish)>("BCryptFinishHash");

    ~BcryptHash() {
        if (lib)
            FreeLibrary(lib);
    }

    bool compute(LPCWSTR algId, const unsigned char* data, std::size_t len, unsigned char* out, ULONG outLen) const {
        if (!open || !close || !create || !destroy || !update || !finish)
            return false;
        BCRYPT_ALG_HANDLE alg{};
        BCRYPT_HASH_HANDLE hash{};
        bool ok = open(&alg, algId, nullptr, 0) >= 0 && create(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
        if (ok && len > 0) {
            std::size_t off = 0;
            while (off < len) {
                const ULONG chunk = static_cast<ULONG>(len - off > 0x10000000u ? 0x10000000u : len - off);
                if (update(hash, const_cast<PUCHAR>(data + off), chunk, 0) < 0) {
                    ok = false;
                    break;
                }
                off += chunk;
            }
        }
        if (ok)
            ok = finish(hash, out, outLen, 0) >= 0;
        if (hash)
            destroy(hash);
        if (alg)
            close(alg, 0);
        return ok;
    }
};

// Portable radix-2^16 Ed25519 arithmetic (TweetNaCl public-domain algorithm).
using i64 = std::int64_t;
using u8 = unsigned char;
using gf = i64[16];

constexpr gf kGf0{};
constexpr gf kGf1{1};
constexpr gf kD{0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
                0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203};
constexpr gf kD2{0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
                 0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406};
constexpr gf kX{0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
                0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169};
constexpr gf kY{0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
                0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666};
constexpr gf kI{0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
                0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83};

void set25519(gf r, const gf a) {
    for (int i = 0; i < 16; ++i) r[i] = a[i];
}

void car25519(gf o) {
    for (int i = 0; i < 16; ++i) {
        o[i] += (1LL << 16);
        const i64 c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}

void sel25519(gf p, gf q, int b) {
    const i64 c = ~(b - 1);
    for (int i = 0; i < 16; ++i) {
        const i64 t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

void pack25519(u8* o, const gf n) {
    gf m{}, t{};
    for (int i = 0; i < 16; ++i) t[i] = n[i];
    car25519(t);
    car25519(t);
    car25519(t);
    for (int j = 0; j < 2; ++j) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; ++i) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        const int b = static_cast<int>((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        sel25519(t, m, 1 - b);
    }
    for (int i = 0; i < 16; ++i) {
        o[2 * i] = static_cast<u8>(t[i] & 0xff);
        o[2 * i + 1] = static_cast<u8>(t[i] >> 8);
    }
}

int neq25519(const gf a, const gf b) {
    u8 c[32]{}, d[32]{};
    pack25519(c, a);
    pack25519(d, b);
    unsigned diff = 0;
    for (int i = 0; i < 32; ++i) diff |= c[i] ^ d[i];
    return diff != 0;
}

u8 par25519(const gf a) {
    u8 d[32]{};
    pack25519(d, a);
    return d[0] & 1u;
}

void unpack25519(gf o, const u8* n) {
    for (int i = 0; i < 16; ++i)
        o[i] = static_cast<i64>(n[2 * i]) + (static_cast<i64>(n[2 * i + 1]) << 8);
    o[15] &= 0x7fff;
}

void A(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; ++i) o[i] = a[i] + b[i];
}

void Z(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; ++i) o[i] = a[i] - b[i];
}

void M(gf o, const gf a, const gf b) {
    i64 t[31]{};
    for (int i = 0; i < 16; ++i)
        for (int j = 0; j < 16; ++j)
            t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; ++i) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; ++i) o[i] = t[i];
    car25519(o);
    car25519(o);
}

void S(gf o, const gf a) { M(o, a, a); }

void inv25519(gf o, const gf i) {
    gf c{};
    set25519(c, i);
    for (int a = 253; a >= 0; --a) {
        S(c, c);
        if (a != 2 && a != 4) M(c, c, i);
    }
    set25519(o, c);
}

void pow2523(gf o, const gf i) {
    gf c{};
    set25519(c, i);
    for (int a = 250; a >= 0; --a) {
        S(c, c);
        if (a != 1) M(c, c, i);
    }
    set25519(o, c);
}

void edAdd(gf p[4], gf q[4]) {
    gf a{}, b{}, c{}, d{}, t{}, e{}, f{}, g{}, h{};
    Z(a, p[1], p[0]);
    Z(t, q[1], q[0]);
    M(a, a, t);
    A(b, p[0], p[1]);
    A(t, q[0], q[1]);
    M(b, b, t);
    M(c, p[3], q[3]);
    M(c, c, kD2);
    M(d, p[2], q[2]);
    A(d, d, d);
    Z(e, b, a);
    Z(f, d, c);
    A(g, d, c);
    A(h, b, a);
    M(p[0], e, f);
    M(p[1], h, g);
    M(p[2], g, f);
    M(p[3], e, h);
}

void cswap(gf p[4], gf q[4], u8 b) {
    for (int i = 0; i < 4; ++i) sel25519(p[i], q[i], b);
}

void packPoint(u8 r[32], gf p[4]) {
    gf tx{}, ty{}, zi{};
    inv25519(zi, p[2]);
    M(tx, p[0], zi);
    M(ty, p[1], zi);
    pack25519(r, ty);
    r[31] ^= static_cast<u8>(par25519(tx) << 7);
}

void scalarmult(gf p[4], gf q[4], const u8 s[32]) {
    set25519(p[0], kGf0);
    set25519(p[1], kGf1);
    set25519(p[2], kGf1);
    set25519(p[3], kGf0);
    for (int i = 255; i >= 0; --i) {
        const u8 b = static_cast<u8>((s[i / 8] >> (i & 7)) & 1u);
        cswap(p, q, b);
        edAdd(q, p);
        edAdd(p, p);
        cswap(p, q, b);
    }
}

void scalarbase(gf p[4], const u8 s[32]) {
    gf q[4]{};
    set25519(q[0], kX);
    set25519(q[1], kY);
    set25519(q[2], kGf1);
    M(q[3], kX, kY);
    scalarmult(p, q, s);
}

bool unpackneg(gf r[4], const u8 p[32]) {
    gf t{}, chk{}, num{}, den{}, den2{}, den4{}, den6{};
    set25519(r[2], kGf1);
    unpack25519(r[1], p);
    S(num, r[1]);
    M(den, num, kD);
    Z(num, num, r[2]);
    A(den, r[2], den);
    S(den2, den);
    S(den4, den2);
    M(den6, den4, den2);
    M(t, den6, num);
    M(t, t, den);
    pow2523(t, t);
    M(t, t, num);
    M(t, t, den);
    M(t, t, den);
    M(r[0], t, den);
    S(chk, r[0]);
    M(chk, chk, den);
    if (neq25519(chk, num)) M(r[0], r[0], kI);
    S(chk, r[0]);
    M(chk, chk, den);
    if (neq25519(chk, num)) return false;
    if (par25519(r[0]) == (p[31] >> 7)) Z(r[0], kGf0, r[0]);
    M(r[3], r[0], r[1]);
    return true;
}

void reduceScalar(u8 r[64]) {
    static constexpr i64 kL[32]{0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                                0xa2, 0xde, 0xf9, 0xde, 0x14, 0,    0,    0,    0,    0,    0,
                                0,    0,    0,    0,    0,    0,    0,    0,    0,    0x10};
    i64 x[64]{};
    for (int i = 0; i < 64; ++i) x[i] = r[i];
    for (int i = 63; i >= 32; --i) {
        i64 carry = 0;
        for (int j = i - 32; j < i - 12; ++j) {
            x[j] += carry - 16 * x[i] * kL[j - (i - 32)];
            carry = (x[j] + 128) >> 8;
            x[j] -= carry << 8;
        }
        x[i - 12] += carry;
        x[i] = 0;
    }
    i64 carry = 0;
    for (int j = 0; j < 32; ++j) {
        x[j] += carry - (x[31] >> 4) * kL[j];
        carry = x[j] >> 8;
        x[j] &= 255;
    }
    for (int j = 0; j < 32; ++j) x[j] -= carry * kL[j];
    for (int i = 0; i < 32; ++i) {
        x[i + 1] += x[i] >> 8;
        r[i] = static_cast<u8>(x[i] & 255);
    }
}

bool scalarLessThanL(const u8 s[32]) {
    // Reject non-canonical S >= L per RFC 8032.
    static constexpr u8 kL[32]{0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                               0xa2, 0xde, 0xf9, 0xde, 0x14, 0,    0,    0,    0,    0,    0,
                               0,    0,    0,    0,    0,    0,    0,    0,    0,    0x10};
    for (int i = 31; i >= 0; --i) {
        if (s[i] < kL[i]) return true;
        if (s[i] > kL[i]) return false;
    }
    return false;
}

} // namespace

std::string sha256Hex(const unsigned char* data, std::size_t len) {
    unsigned char digest[32]{};
    BcryptHash h;
    if (!h.compute(BCRYPT_SHA256_ALGORITHM, data, len, digest, sizeof(digest)))
        return {};
    static constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (unsigned char b : digest) {
        out.push_back(hex[b >> 4]);
        out.push_back(hex[b & 0x0fu]);
    }
    return out;
}

bool sha512Bytes(const unsigned char* data, std::size_t len, std::array<unsigned char, 64>& out) {
    BcryptHash h;
    return h.compute(BCRYPT_SHA512_ALGORITHM, data, len, out.data(), static_cast<ULONG>(out.size()));
}

bool verifyEd25519(const unsigned char signature[64], const unsigned char* message, std::size_t messageLen,
                   const unsigned char publicKey[32]) {
    if (!signature || !publicKey || (messageLen > 0 && !message))
        return false;
    if (!scalarLessThanL(signature + 32))
        return false;
    gf p[4]{}, q[4]{};
    if (!unpackneg(q, publicKey))
        return false;

    std::vector<u8> hramInput;
    hramInput.reserve(64 + messageLen);
    hramInput.insert(hramInput.end(), signature, signature + 32);
    hramInput.insert(hramInput.end(), publicKey, publicKey + 32);
    if (messageLen > 0)
        hramInput.insert(hramInput.end(), message, message + messageLen);

    std::array<u8, 64> h{};
    if (!sha512Bytes(hramInput.data(), hramInput.size(), h))
        return false;
    reduceScalar(h.data());

    scalarmult(p, q, h.data());
    scalarbase(q, signature + 32);
    edAdd(p, q);
    u8 check[32]{};
    packPoint(check, p);

    unsigned diff = 0;
    for (int i = 0; i < 32; ++i)
        diff |= check[i] ^ signature[i];
    return diff == 0;
}

} // namespace lite::workshop
