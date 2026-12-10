#include "zip_reader.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <set>

namespace lite::workshop {
namespace {

constexpr auto kCrcTable = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k)
            c = (c >> 1) ^ ((c & 1u) ? 0xedb88320u : 0u);
        t[i] = c;
    }
    return t;
}();

std::uint16_t readU16(const unsigned char* p) {
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t readU32(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

void writeU16(std::vector<unsigned char>& out, std::uint16_t v) {
    out.push_back(static_cast<unsigned char>(v & 0xffu));
    out.push_back(static_cast<unsigned char>((v >> 8) & 0xffu));
}

void writeU32(std::vector<unsigned char>& out, std::uint32_t v) {
    out.push_back(static_cast<unsigned char>(v & 0xffu));
    out.push_back(static_cast<unsigned char>((v >> 8) & 0xffu));
    out.push_back(static_cast<unsigned char>((v >> 16) & 0xffu));
    out.push_back(static_cast<unsigned char>((v >> 24) & 0xffu));
}

std::string lowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s)
        out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

bool isReservedWindowsComponent(std::string_view part) {
    std::string base = lowerAscii(part);
    const auto dot = base.find('.');
    if (dot != std::string::npos)
        base.resize(dot);
    static constexpr const char* kReserved[]{
        "con", "prn", "aux", "nul",
        "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
        "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
    };
    for (const char* r : kReserved)
        if (base == r)
            return true;
    return false;
}

// Compact RFC 1951 canonical Huffman decoder.
struct BitReader {
    const unsigned char* data{};
    std::size_t len{};
    std::size_t pos{};
    std::uint32_t bitBuf{};
    int bitCount{};

    bool ensure(int n) {
        while (bitCount < n) {
            if (pos >= len)
                return false;
            bitBuf |= static_cast<std::uint32_t>(data[pos++]) << bitCount;
            bitCount += 8;
        }
        return true;
    }

    bool readBits(int n, std::uint32_t& out) {
        if (n == 0) {
            out = 0;
            return true;
        }
        if (!ensure(n))
            return false;
        out = bitBuf & ((1u << n) - 1u);
        bitBuf >>= n;
        bitCount -= n;
        return true;
    }

    void alignByte() {
        const int drop = bitCount & 7;
        bitBuf >>= drop;
        bitCount -= drop;
    }

    bool readBytes(unsigned char* dst, std::size_t n) {
        alignByte();
        while (n > 0 && bitCount >= 8) {
            *dst++ = static_cast<unsigned char>(bitBuf & 0xffu);
            bitBuf >>= 8;
            bitCount -= 8;
            --n;
        }
        if (pos + n > len)
            return false;
        if (n > 0) {
            std::memcpy(dst, data + pos, n);
            pos += n;
        }
        return true;
    }
};

struct HuffTree {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<int> symbols;

    bool build(const int* lengths, int numSymbols) {
        count.fill(0);
        for (int i = 0; i < numSymbols; ++i) {
            if (lengths[i] < 0 || lengths[i] > kMaxBits)
                return false;
            ++count[lengths[i]];
        }
        if (count[0] == numSymbols) {
            symbols.clear();
            return true;
        }
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0)
                return false;
        }
        std::array<int, kMaxBits + 1> offs{};
        for (int len = 1; len < kMaxBits; ++len)
            offs[len + 1] = offs[len] + count[len];
        symbols.assign(static_cast<std::size_t>(numSymbols), 0);
        for (int sym = 0; sym < numSymbols; ++sym) {
            if (lengths[sym] != 0)
                symbols[static_cast<std::size_t>(offs[lengths[sym]]++)] = sym;
        }
        return true;
    }

    bool decode(BitReader& br, int& sym) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            std::uint32_t bit = 0;
            if (!br.readBits(1, bit))
                return false;
            code |= static_cast<int>(bit);
            const int cnt = count[len];
            if (code - cnt < first) {
                const int pos = index + (code - first);
                if (pos < 0 || static_cast<std::size_t>(pos) >= symbols.size())
                    return false;
                sym = symbols[static_cast<std::size_t>(pos)];
                return true;
            }
            index += cnt;
            first = (first + cnt) << 1;
            code <<= 1;
        }
        return false;
    }
};

bool decodeHuffmanBlock(BitReader& br, const HuffTree& litLen, const HuffTree& distTree,
                        std::vector<unsigned char>& out, std::size_t maxOutBytes) {
    static constexpr int kLenBase[29]{3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr int kLenExtra[29]{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                       2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr int kDistBase[30]{1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                       193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr int kDistExtra[30]{0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                        6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

    for (;;) {
        int sym = 0;
        if (!litLen.decode(br, sym))
            return false;
        if (sym < 256) {
            if (out.size() >= maxOutBytes)
                return false;
            out.push_back(static_cast<unsigned char>(sym));
        } else if (sym == 256) {
            return true;
        } else if (sym <= 285) {
            const int li = sym - 257;
            std::uint32_t extra = 0;
            if (!br.readBits(kLenExtra[li], extra))
                return false;
            const std::size_t length = static_cast<std::size_t>(kLenBase[li] + extra);
            int dsym = 0;
            if (!distTree.decode(br, dsym) || dsym < 0 || dsym >= 30)
                return false;
            std::uint32_t dextra = 0;
            if (!br.readBits(kDistExtra[dsym], dextra))
                return false;
            const std::size_t dist = static_cast<std::size_t>(kDistBase[dsym] + dextra);
            if (dist == 0 || dist > out.size() || out.size() + length > maxOutBytes)
                return false;
            for (std::size_t i = 0; i < length; ++i)
                out.push_back(out[out.size() - dist]);
        } else {
            return false;
        }
    }
}

} // namespace

std::uint32_t crc32(const unsigned char* data, std::size_t len) {
    std::uint32_t c = 0xffffffffu;
    for (std::size_t i = 0; i < len; ++i)
        c = kCrcTable[(c ^ data[i]) & 0xffu] ^ (c >> 8);
    return ~c;
}

bool validPackagePath(std::string_view name) {
    if (name.empty() || name.size() > 240)
        return false;
    std::size_t pos = 0;
    while (pos <= name.size()) {
        const auto slash = name.find('/', pos);
        const std::string_view part =
            slash == std::string_view::npos ? name.substr(pos) : name.substr(pos, slash - pos);
        if (part.empty() || part.size() > 255 || part.front() == '.' || part.back() == ' ' || part.back() == '.')
            return false;
        if (lowerAscii(part) == "__pycache__" || isReservedWindowsComponent(part))
            return false;
        for (unsigned char c : part) {
            if (c < 32 || c == '\\' || c == '<' || c == '>' || c == ':' || c == '"' || c == '|' || c == '?' ||
                c == '*')
                return false;
        }
        if (slash == std::string_view::npos)
            break;
        pos = slash + 1;
    }
    return true;
}

bool allowedPackageSuffix(std::string_view path) {
    const auto dot = path.rfind('.');
    if (dot == std::string_view::npos)
        return false;
    const std::string ext = lowerAscii(path.substr(dot));
    static constexpr const char* kAllowed[]{".py", ".json", ".jsonl", ".md", ".txt", ".png", ".webp"};
    for (const char* ok : kAllowed)
        if (ext == ok)
            return true;
    return false;
}

bool inflateRaw(const unsigned char* src, std::size_t srcLen, std::vector<unsigned char>& out,
                std::size_t maxOutBytes) {
    out.clear();
    BitReader br{src, srcLen};
    std::uint32_t bfinal = 0;
    do {
        std::uint32_t btype = 0;
        if (!br.readBits(1, bfinal) || !br.readBits(2, btype))
            return false;
        if (btype == 0) {
            unsigned char hdr[4]{};
            if (!br.readBytes(hdr, 4))
                return false;
            const std::uint16_t len = readU16(hdr);
            const std::uint16_t nlen = readU16(hdr + 2);
            if (static_cast<std::uint16_t>(~len) != nlen || out.size() + len > maxOutBytes)
                return false;
            const std::size_t base = out.size();
            out.resize(base + len);
            if (len > 0 && !br.readBytes(out.data() + base, len))
                return false;
        } else if (btype == 1) {
            int litLengths[288];
            for (int i = 0; i <= 143; ++i) litLengths[i] = 8;
            for (int i = 144; i <= 255; ++i) litLengths[i] = 9;
            for (int i = 256; i <= 279; ++i) litLengths[i] = 7;
            for (int i = 280; i <= 287; ++i) litLengths[i] = 8;
            int distLengths[32];
            for (int i = 0; i < 32; ++i) distLengths[i] = 5;
            HuffTree litTree, distTree;
            if (!litTree.build(litLengths, 288) || !distTree.build(distLengths, 32))
                return false;
            if (!decodeHuffmanBlock(br, litTree, distTree, out, maxOutBytes))
                return false;
        } else if (btype == 2) {
            std::uint32_t hlit = 0, hdist = 0, hclen = 0;
            if (!br.readBits(5, hlit) || !br.readBits(5, hdist) || !br.readBits(4, hclen))
                return false;
            const int nLit = static_cast<int>(hlit) + 257;
            const int nDist = static_cast<int>(hdist) + 1;
            const int nCode = static_cast<int>(hclen) + 4;
            if (nLit > 286 || nDist > 30)
                return false;
            static constexpr int kOrder[19]{16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            int codeLengths[19]{};
            for (int i = 0; i < nCode; ++i) {
                std::uint32_t v = 0;
                if (!br.readBits(3, v))
                    return false;
                codeLengths[kOrder[i]] = static_cast<int>(v);
            }
            HuffTree codeTree;
            if (!codeTree.build(codeLengths, 19))
                return false;
            std::vector<int> lengths(static_cast<std::size_t>(nLit + nDist), 0);
            int idx = 0;
            while (idx < nLit + nDist) {
                int sym = 0;
                if (!codeTree.decode(br, sym))
                    return false;
                if (sym < 16) {
                    lengths[idx++] = sym;
                } else if (sym == 16) {
                    if (idx == 0)
                        return false;
                    std::uint32_t rep = 0;
                    if (!br.readBits(2, rep))
                        return false;
                    const int count = static_cast<int>(rep) + 3;
                    const int prev = lengths[idx - 1];
                    if (idx + count > nLit + nDist)
                        return false;
                    for (int k = 0; k < count; ++k)
                        lengths[idx++] = prev;
                } else if (sym == 17) {
                    std::uint32_t rep = 0;
                    if (!br.readBits(3, rep))
                        return false;
                    const int count = static_cast<int>(rep) + 3;
                    if (idx + count > nLit + nDist)
                        return false;
                    for (int k = 0; k < count; ++k)
                        lengths[idx++] = 0;
                } else if (sym == 18) {
                    std::uint32_t rep = 0;
                    if (!br.readBits(7, rep))
                        return false;
                    const int count = static_cast<int>(rep) + 11;
                    if (idx + count > nLit + nDist)
                        return false;
                    for (int k = 0; k < count; ++k)
                        lengths[idx++] = 0;
                } else {
                    return false;
                }
            }
            HuffTree litTree, distTree;
            if (!litTree.build(lengths.data(), nLit) || !distTree.build(lengths.data() + nLit, nDist))
                return false;
            if (!decodeHuffmanBlock(br, litTree, distTree, out, maxOutBytes))
                return false;
        } else {
            return false;
        }
    } while (!bfinal);
    return true;
}

bool unpackZip(const unsigned char* data, std::size_t len, ArchiveFiles& out, std::wstring& error) {
    out.clear();
    if (!data || len < 22 || len > kMaxArchiveBytes) {
        error = L"ZIP 文件大小无效或超过 32 MiB。";
        return false;
    }

    // Locate End of Central Directory (EOCD) signature 0x06054b50 from end of archive.
    std::size_t eocd = std::string::npos;
    const std::size_t minPos = len > 65557 ? len - 65557 : 0;
    for (std::size_t i = len - 22; ; --i) {
        if (readU32(data + i) == 0x06054b50u) {
            const std::uint16_t commentLen = readU16(data + i + 20);
            if (i + 22 + commentLen == len) {
                eocd = i;
                break;
            }
        }
        if (i == minPos)
            break;
    }
    if (eocd == std::string::npos) {
        error = L"无效的 ZIP 文件（找不到目录结尾）。";
        return false;
    }

    const std::uint16_t entryCount = readU16(data + eocd + 10);
    const std::uint32_t cdSize = readU32(data + eocd + 12);
    const std::uint32_t cdOffset = readU32(data + eocd + 16);
    if (entryCount > kMaxEntries || static_cast<std::size_t>(cdOffset) + cdSize > eocd) {
        error = L"ZIP 条目数过多或目录损坏。";
        return false;
    }

    std::size_t pos = cdOffset;
    std::size_t remaining = kMaxUnpackedBytes;
    std::set<std::string> seenLower;

    for (std::uint16_t i = 0; i < entryCount; ++i) {
        if (pos + 46 > static_cast<std::size_t>(cdOffset) + cdSize || readU32(data + pos) != 0x02014b50u) {
            error = L"ZIP 中央目录记录损坏。";
            return false;
        }
        const std::uint16_t flags = readU16(data + pos + 8);
        const std::uint16_t method = readU16(data + pos + 10);
        const std::uint32_t expectedCrc = readU32(data + pos + 16);
        const std::uint32_t compSize = readU32(data + pos + 20);
        const std::uint32_t uncompSize = readU32(data + pos + 24);
        const std::uint16_t nameLen = readU16(data + pos + 28);
        const std::uint16_t extraLen = readU16(data + pos + 30);
        const std::uint16_t commentLen = readU16(data + pos + 32);
        const std::uint32_t extAttr = readU32(data + pos + 38);
        const std::uint32_t localOff = readU32(data + pos + 42);

        if (pos + 46 + nameLen + extraLen + commentLen > static_cast<std::size_t>(cdOffset) + cdSize) {
            error = L"ZIP 中央目录长度越界。";
            return false;
        }
        std::string rawName(reinterpret_cast<const char*>(data + pos + 46), nameLen);
        pos += 46 + nameLen + extraLen + commentLen;

        const bool isDir = !rawName.empty() && rawName.back() == '/';
        if (isDir)
            rawName.pop_back();
        if (!validPackagePath(rawName)) {
            error = L"ZIP 包含不安全或非法路径。";
            return false;
        }
        const std::string lower = lowerAscii(rawName);
        if (!seenLower.insert(lower).second) {
            error = L"ZIP 包含重复文件名。";
            return false;
        }
        if ((flags & 1u) != 0 || (extAttr & 0x0400u) != 0 || (method != 0 && method != 8)) {
            error = L"ZIP 包含加密或不支持的条目类型。";
            return false;
        }
        if (isDir) {
            if (uncompSize != 0) {
                error = L"ZIP 目录条目大小异常。";
                return false;
            }
            continue;
        }
        if (!allowedPackageSuffix(rawName) || uncompSize > remaining) {
            error = L"ZIP 包含不支持的文件扩展名或总解压体积超限。";
            return false;
        }

        if (static_cast<std::size_t>(localOff) + 30 > cdOffset || readU32(data + localOff) != 0x04034b50u) {
            error = L"ZIP 本地文件头损坏。";
            return false;
        }
        const std::uint16_t localNameLen = readU16(data + localOff + 26);
        const std::uint16_t localExtraLen = readU16(data + localOff + 28);
        const std::size_t dataStart = static_cast<std::size_t>(localOff) + 30 + localNameLen + localExtraLen;
        if (dataStart + compSize > cdOffset) {
            error = L"ZIP 文件数据区越界。";
            return false;
        }

        std::vector<unsigned char> content;
        if (method == 0) {
            if (compSize != uncompSize) {
                error = L"ZIP STORED 条目大小不匹配。";
                return false;
            }
            content.assign(data + dataStart, data + dataStart + compSize);
        } else {
            content.reserve(uncompSize);
            if (!inflateRaw(data + dataStart, compSize, content, uncompSize) || content.size() != uncompSize) {
                error = L"ZIP DEFLATE 解压失败。";
                return false;
            }
        }
        if (crc32(content.data(), content.size()) != expectedCrc) {
            error = L"ZIP CRC-32 校验失败。";
            return false;
        }
        remaining -= content.size();
        out.emplace(std::move(rawName), std::move(content));
    }
    return true;
}

std::vector<unsigned char> packZipStored(const ArchiveFiles& files) {
    std::vector<unsigned char> out;
    struct CdRec {
        std::string name;
        std::uint32_t crc;
        std::uint32_t size;
        std::uint32_t offset;
    };
    std::vector<CdRec> records;
    for (const auto& [name, content] : files) {
        const std::uint32_t off = static_cast<std::uint32_t>(out.size());
        const std::uint32_t crc = crc32(content.data(), content.size());
        const std::uint32_t sz = static_cast<std::uint32_t>(content.size());
        writeU32(out, 0x04034b50u);
        writeU16(out, 20);
        writeU16(out, 0x0800u); // UTF-8
        writeU16(out, 0);       // STORED
        writeU16(out, 0);
        writeU16(out, 0);
        writeU32(out, crc);
        writeU32(out, sz);
        writeU32(out, sz);
        writeU16(out, static_cast<std::uint16_t>(name.size()));
        writeU16(out, 0);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), content.begin(), content.end());
        records.push_back({name, crc, sz, off});
    }
    const std::uint32_t cdStart = static_cast<std::uint32_t>(out.size());
    for (const auto& r : records) {
        writeU32(out, 0x02014b50u);
        writeU16(out, 20);
        writeU16(out, 20);
        writeU16(out, 0x0800u);
        writeU16(out, 0);
        writeU16(out, 0);
        writeU16(out, 0);
        writeU32(out, r.crc);
        writeU32(out, r.size);
        writeU32(out, r.size);
        writeU16(out, static_cast<std::uint16_t>(r.name.size()));
        writeU16(out, 0);
        writeU16(out, 0);
        writeU16(out, 0);
        writeU16(out, 0);
        writeU32(out, 0);
        writeU32(out, r.offset);
        out.insert(out.end(), r.name.begin(), r.name.end());
    }
    const std::uint32_t cdSize = static_cast<std::uint32_t>(out.size()) - cdStart;
    writeU32(out, 0x06054b50u);
    writeU16(out, 0);
    writeU16(out, 0);
    writeU16(out, static_cast<std::uint16_t>(records.size()));
    writeU16(out, static_cast<std::uint16_t>(records.size()));
    writeU32(out, cdSize);
    writeU32(out, cdStart);
    writeU16(out, 0);
    return out;
}

} // namespace lite::workshop
