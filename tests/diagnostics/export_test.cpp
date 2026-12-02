#include "diagnostics/logs.h"
#include "game_screenshot.h"
#include "local_files.h"
#include <cstdio>
#include <string>
#include <vector>
int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    namespace fs = std::filesystem;
    using namespace lite;
    const fs::path root = argv[1];
    const auto data = root / "data";
    std::error_code ec;
    fs::create_directories(data / "screenshots", ec);
    if (ec)
        return 1;
    std::string contents;
    for (int i = 0; i < 7500; ++i)
        contents += "diagnostic event: selected native task, image changed at " + std::to_string(i % 67) + "\r\n";
    if (!files::write(data / "logs" / L"运行.log", contents) ||
        !files::write(data / "configs" / "private.json", "private-token"))
        return 1;
    std::string varied(160003, '\0');
    std::uint32_t random = 170165u;
    for (char& byte : varied) {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        byte = static_cast<char>(random);
    }
    for (size_t i = 32768; i < 65000; i += 259)
        varied.replace(i, 258, varied, i - 32768, 258);
    if (!files::write(data / "logs" / "boundaries.bin", varied) || !files::write(data / "logs" / "empty.log", ""))
        return 1;
    std::vector<unsigned> pixel(96 * 64, 0xff1478c4u);
    Image img{pixel.data(), 96, {0, 0, 96, 64}};
    if (!saveGamePng(data / "screenshots" / "first_original.png", img, false,
                     {{{3, 4, 12, 14}, "treasure_roi", .88, {255, 0, 0, 255}}}))
        return 1;
    fs::copy_file(data / "screenshots" / "first_original.png", data / "screenshots" / "second_original.png", ec);
    if (ec)
        return 1;
    const auto output = root / "test.zip";
    if (!files::write(output, "previous archive"))
        return 1;
    auto result = diagnostics::exportLogs(data, output);
    if (!result.ok || result.files != 6 || result.duplicateImages != 1 || result.bytes != fs::file_size(output)) {
        std::fprintf(stderr, "ZIP mismatch: ok=%d files=%llu duplicates=%llu bytes=%llu\n", int(result.ok),
                     static_cast<unsigned long long>(result.files),
                     static_cast<unsigned long long>(result.duplicateImages),
                     static_cast<unsigned long long>(result.bytes));
        return 1;
    }
    return 0;
}
