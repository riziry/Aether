// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <type_traits>

namespace aether::audio {

// Wait-free single-producer / single-consumer ring buffer for trivially copyable elements.
// The producer (audio thread) only touches head_, the consumer only tail_; both are on their own cache
// line. Capacity is rounded up to a power of two and fixed at construction: no allocation afterwards.
template <class T>
class SpscRingBuffer {
    static_assert(std::is_trivially_copyable_v<T>);

public:
    explicit SpscRingBuffer(std::size_t minCapacity) {
        std::size_t cap = 2;
        while (cap < minCapacity) cap <<= 1;
        capacity_ = cap;
        mask_ = cap - 1;
        data_ = std::make_unique<T[]>(cap);
    }
    SpscRingBuffer(const SpscRingBuffer&) = delete;
    SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

    // Producer side.
    [[nodiscard]] std::size_t writable() const noexcept {
        const std::size_t h = head_.load(std::memory_order_relaxed);
        const std::size_t t = tail_.load(std::memory_order_acquire);
        return capacity_ - (h - t);
    }
    std::size_t write(const T* src, std::size_t n) noexcept {
        const std::size_t h = head_.load(std::memory_order_relaxed);
        const std::size_t t = tail_.load(std::memory_order_acquire);
        n = std::min(n, capacity_ - (h - t));
        const std::size_t first = std::min(n, capacity_ - (h & mask_));
        std::memcpy(data_.get() + (h & mask_), src, first * sizeof(T));
        if (n > first) std::memcpy(data_.get(), src + first, (n - first) * sizeof(T));
        head_.store(h + n, std::memory_order_release);
        return n;
    }

    // Consumer side.
    [[nodiscard]] std::size_t readable() const noexcept {
        const std::size_t t = tail_.load(std::memory_order_relaxed);
        const std::size_t h = head_.load(std::memory_order_acquire);
        return h - t;
    }
    std::size_t read(T* dst, std::size_t n) noexcept {
        const std::size_t t = tail_.load(std::memory_order_relaxed);
        const std::size_t h = head_.load(std::memory_order_acquire);
        n = std::min(n, h - t);
        const std::size_t first = std::min(n, capacity_ - (t & mask_));
        std::memcpy(dst, data_.get() + (t & mask_), first * sizeof(T));
        if (n > first) std::memcpy(dst + first, data_.get(), (n - first) * sizeof(T));
        tail_.store(t + n, std::memory_order_release);
        return n;
    }
    std::size_t skip(std::size_t n) noexcept {
        const std::size_t t = tail_.load(std::memory_order_relaxed);
        const std::size_t h = head_.load(std::memory_order_acquire);
        n = std::min(n, h - t);
        tail_.store(t + n, std::memory_order_release);
        return n;
    }

private:
#if defined(__cpp_lib_hardware_interference_size) && !defined(__GNUC__)
    static constexpr std::size_t kLine = std::hardware_destructive_interference_size;
#else
    static constexpr std::size_t kLine = 64;
#endif
    alignas(kLine) std::atomic<std::size_t> head_{0};
    alignas(kLine) std::atomic<std::size_t> tail_{0};
    alignas(kLine) std::size_t capacity_ = 0;
    std::size_t mask_ = 0;
    std::unique_ptr<T[]> data_;
};

}  // namespace aether::audio
