#pragma once

#include <atomic>
#include <cstdint>

#if defined(OKAP_BUILD_OCR)
#define OKAP_OCR_API extern "C" __declspec(dllexport)
#else
#define OKAP_OCR_API extern "C"
#endif

struct OkapOcrModel;

OKAP_OCR_API int okap_ocr_abi();
OKAP_OCR_API OkapOcrModel* okap_ocr_load(const wchar_t* path, char* error, unsigned errorCapacity);
OKAP_OCR_API void okap_ocr_free(OkapOcrModel* model);
// Returns 1 on success, 0 if cancelled, -1 on failure. outData stays valid until the next okap_ocr_run or okap_ocr_free.
OKAP_OCR_API int okap_ocr_run(OkapOcrModel* model, const float* input, int n, int c, int h, int w,
                              const std::atomic<bool>* cancel, const float** outData, std::int64_t* outDims,
                              int* outRank, char* error, unsigned errorCapacity);
