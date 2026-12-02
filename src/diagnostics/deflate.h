#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <stdexcept>

// RFC 1951 fixed Huffman blocks with a bounded, per-block LZ77 dictionary.
// PNG/JPEG assets use ZIP's stored method; this stream is used only for logs/JSON.
namespace lite::diagnostics {
class Deflate {
    FILE* file_;
    std::array<unsigned char, 32768> out_{};
    std::size_t used_{};
    std::uint32_t bits_{};
    int count_{};
    void flush() {
        if (used_ && std::fwrite(out_.data(), 1, used_, file_) != used_)
            throw std::runtime_error("archive write");
        used_ = 0;
    }
    void put(std::uint32_t value, int n) {
        bits_ |= value << count_;
        count_ += n;
        while (count_ >= 8) {
            out_[used_++] = static_cast<unsigned char>(bits_);
            bits_ >>= 8;
            count_ -= 8;
            if (used_ == out_.size())
                flush();
        }
    }
    void huffman(unsigned value, int n) {
        unsigned out = 0;
        for (int i = 0; i < n; ++i) {
            out = (out << 1) | (value & 1);
            value >>= 1;
        }
        put(out, n);
    }
    void symbol(unsigned s) {
        if (s < 144)
            huffman(0x30 + s, 8);
        else if (s < 256)
            huffman(0x190 + s - 144, 9);
        else if (s < 280)
            huffman(s - 256, 7);
        else
            huffman(0xc0 + s - 280, 8);
    }
    void match(int length, int distance) {
        constexpr int lens[]{3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                             31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        constexpr int extra[]{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                              2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        constexpr int dist[]{1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                             33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                             1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        const int l = static_cast<int>(std::upper_bound(std::begin(lens), std::end(lens), length) - lens) - 1;
        const int d = static_cast<int>(std::upper_bound(std::begin(dist), std::end(dist), distance) - dist) - 1;
        symbol(257 + l);
        put(length - lens[l], extra[l]);
        huffman(d, 5);
        put(distance - dist[d], d < 4 ? 0 : d / 2 - 1);
    }

  public:
    explicit Deflate(FILE* f) : file_(f) {}
    void block(const unsigned char* p, int length) {
        put(0, 1);
        put(1, 2);
        std::array<int, 32768> head;
        head.fill(-1);
        auto hash = [&](int off) { return ((p[off] * 251u + p[off + 1]) * 251u + p[off + 2]) & 32767; };
        for (int i = 0; i < length;) {
            int prev = -1;
            if (i + 2 < length) {
                const auto h = hash(i);
                prev = head[h];
                head[h] = i;
            }
            int size = 0;
            if (prev >= 0 && i - prev <= 32768) {
                const int max = std::min(258, length - i);
                while (size < max && p[prev + size] == p[i + size])
                    ++size;
            }
            if (size < 3) {
                symbol(p[i++]);
                continue;
            }
            match(size, i - prev);
            const int end = i + size;
            for (++i; i < end; ++i)
                if (i + 2 < length)
                    head[hash(i)] = i;
        }
        symbol(256);
    }
    void finish() {
        put(1, 1);
        put(1, 2);
        symbol(256);
        if (count_)
            put(0, 8 - count_);
        flush();
    }
};
} // namespace lite::diagnostics
