#include "collection/ocr_model.h"
#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <thread>

namespace {
using namespace lite;
using namespace std::chrono_literals;
void check(bool result, const char* message) {
    if (!result) throw std::runtime_error(message);
}
void cancelDuringStartup(Image picture) {
    GameOcr service;
    check(service.read(picture, CollectionLanguage::zhCN).status == OcrStatus::pending, "cold request did not start");
    const auto deadline = std::chrono::steady_clock::now() + 15s;
    while (!GetModuleHandleW(L"onnxruntime.dll") && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(1ms);
    check(GetModuleHandleW(L"onnxruntime.dll") != nullptr, "installed ONNX runtime did not load");
    service.cancel();
    // Destruction joins the worker, including session construction already in flight.
}
void cancelDuringRecognition(Image picture) {
    collection::OcrModel engine(CollectionLanguage::zhCN);
    std::atomic<std::uint64_t> generation{2};
    check(engine.recognize(picture, 1., generation, 1).status == OcrStatus::pending,
          "an already superseded generation must return pending");
    bool observedCancellation = false;
    for (auto delay : {0ms, 8ms, 30ms}) {
        const auto current = generation.load();
        std::atomic<bool> started{};
        OcrResult result;
        std::exception_ptr failure;
        std::thread worker([&] {
            started.store(true, std::memory_order_release);
            try {
                result = engine.recognize(picture, 1., generation, current);
            } catch (...) {
                failure = std::current_exception();
            }
        });
        while (!started.load(std::memory_order_acquire)) std::this_thread::yield();
        std::this_thread::sleep_for(delay);
        generation.fetch_add(1);
        engine.cancel();
        worker.join();
        if (failure) std::rethrow_exception(failure);
        observedCancellation |= result.status == OcrStatus::pending;
    }
    check(observedCancellation, "the running engine did not observe cancellation");
    const Image small{picture.pixels, picture.stride, {0, 0, 200, 48}};
    check(engine.recognize(small, 1., generation, generation.load()).status == OcrStatus::ready,
          "a new request could not use the same model after cancellation");
}
}
int main() {
    try {
        constexpr int width = 1920, height = 1080;
        std::vector<std::uint32_t> pixels(width * height, 0x303030);
        const lite::Image picture{pixels.data(), width, {0, 0, width, height}};
        cancelDuringStartup(picture);
        check(!GetModuleHandleW(L"onnxruntime.dll"), "startup cancellation left the model loaded after joining");
        cancelDuringRecognition(picture);
        check(!GetModuleHandleW(L"onnxruntime.dll"), "the last model did not release its DLL");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Release OCR cancellation: %s\n", error.what());
        return 1;
    }
    std::puts("Shipping OCR objects survived cold shutdown, stale generations and interrupted inference, then recognized again.");
    return 0;
}
