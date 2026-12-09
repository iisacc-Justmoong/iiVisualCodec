#pragma once

#include <allocator.h>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>

namespace ii::visual::vision::ncnn_detail {
// One allocator belongs to one inference. It outlives that invocation's ncnn
// objects and accounts for worker-thread allocations against the caller's
// workspace budget. A failed allocation never changes the used byte count.
class BudgetAllocator final : public ncnn::Allocator {
public:
    explicit BudgetAllocator(std::size_t limit) : limit_(limit) {}
    void* fastMalloc(std::size_t size) override {
        constexpr std::size_t overhead = NCNN_MALLOC_ALIGN + NCNN_MALLOC_OVERREAD;
        std::lock_guard guard(mutex_);
        if (size > std::numeric_limits<std::size_t>::max() - overhead ||
            size + overhead > limit_ - used_) { exhausted_ = true; return nullptr; }
        auto* raw = static_cast<std::uint8_t*>(ncnn::fastMalloc(size + NCNN_MALLOC_ALIGN));
        if (!raw) { exhausted_ = true; return nullptr; }
        const auto cost = size + overhead;
        *reinterpret_cast<std::size_t*>(raw) = cost;
        used_ += cost;
        return raw + NCNN_MALLOC_ALIGN;
    }
    void fastFree(void* value) override {
        if (!value) return;
        auto* raw = static_cast<std::uint8_t*>(value) - NCNN_MALLOC_ALIGN;
        const auto cost = *reinterpret_cast<std::size_t*>(raw);
        { std::lock_guard guard(mutex_); used_ -= cost; }
        ncnn::fastFree(raw);
    }
    [[nodiscard]] bool exhausted() const { std::lock_guard guard(mutex_); return exhausted_; }
    [[nodiscard]] std::size_t used() const { std::lock_guard guard(mutex_); return used_; }
private:
    std::size_t limit_, used_ = 0;
    bool exhausted_ = false;
    mutable std::mutex mutex_;
};
} // namespace ii::visual::vision::ncnn_detail
