#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "components/catalog.h"
#include <cstring>
#include <utility>

namespace lite {

// Each active client owns a normal Windows loader reference. The module and
// all of its vision code are released when the last client drops its reference.
class VisionModule {
  public:
    VisionModule() = default;
    ~VisionModule() { reset(); }
    VisionModule(const VisionModule&) = delete;
    VisionModule& operator=(const VisionModule&) = delete;
    VisionModule(VisionModule&& from) noexcept
        : library_(std::exchange(from.library_, nullptr)), pinned_(std::exchange(from.pinned_, INVALID_HANDLE_VALUE)),
          lease_(std::move(from.lease_)) {}
    VisionModule& operator=(VisionModule&& from) noexcept {
        if (this != &from) {
            reset();
            library_ = std::exchange(from.library_, nullptr);
            pinned_ = std::exchange(from.pinned_, INVALID_HANDLE_VALUE);
            lease_ = std::move(from.lease_);
        }
        return *this;
    }
    bool load();
    void reset();
    explicit operator bool() const { return library_ != nullptr; }
    template <class Function> Function symbol(const char* name) const {
        const auto proc = library_ ? GetProcAddress(library_, name) : nullptr;
        static_assert(sizeof(Function) == sizeof(proc));
        Function fn{};
        std::memcpy(&fn, &proc, sizeof(fn));
        return fn;
    }

  private:
    HMODULE library_{};
    HANDLE pinned_{INVALID_HANDLE_VALUE};
    components::Lease lease_;
};

} // namespace lite
