#include "diagnostics/threads.h"
#include "local_files.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <fstream>
#include <string>

namespace {
DWORD WINAPI worker(void* stop) {
    WaitForSingleObject(static_cast<HANDLE>(stop), 30000);
    return 0;
}
} // namespace
int main() {
    namespace fs = std::filesystem;
    const auto root =
        fs::temp_directory_path() / (L"ok-ap-own-threads-" + lite::files::fromUtf8(lite::files::uniqueId()));
    if (!fs::create_directory(root))
        return 1;
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD tid{};
    HANDLE task = stop ? CreateThread(nullptr, 0, worker, stop, 0, &tid) : nullptr;
    bool ok = false;
    if (task) {
        const auto path = root / L"logs" / L"thread_dumps.txt";
        if (lite::diagnostics::writeThreadDump(root)) {
            std::ifstream in(path, std::ios::binary);
            std::string data{std::istreambuf_iterator<char>(in), {}};
            ok = data.find("Thread " + std::to_string(GetCurrentThreadId())) != data.npos &&
                 data.find("Thread " + std::to_string(tid)) != data.npos && data.find("+0x") != data.npos &&
                 data.find(":\\") == data.npos;
            if (!ok)
                std::fprintf(stderr, "Expected image-relative frames for both controlled threads, got %zu bytes\n",
                             data.size());
        }
        SetEvent(stop);
        WaitForSingleObject(task, 5000);
        CloseHandle(task);
        std::error_code ec;
        fs::remove(path, ec);
        fs::remove(path.parent_path(), ec);
    }
    if (stop)
        CloseHandle(stop);
    std::error_code ec;
    fs::remove(root, ec);
    return ok ? 0 : 1;
}
