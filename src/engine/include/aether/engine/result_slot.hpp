// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>

namespace aether::engine {

// Latest-value publication from the analysis thread to any number of readers. Results are immutable
// once published, so readers keep a shared_ptr without holding the lock.
template <class T>
class ResultSlot {
public:
    void publish(std::shared_ptr<const T> v) {
        std::lock_guard lock(mutex_);
        value_ = std::move(v);
        seq_.fetch_add(1, std::memory_order_release);
    }
    [[nodiscard]] std::shared_ptr<const T> get() const {
        std::lock_guard lock(mutex_);
        return value_;
    }
    [[nodiscard]] std::uint64_t sequence() const noexcept { return seq_.load(std::memory_order_acquire); }
    void clear() {
        std::lock_guard lock(mutex_);
        value_.reset();
        seq_.fetch_add(1, std::memory_order_release);
    }

private:
    mutable std::mutex mutex_;
    std::shared_ptr<const T> value_;
    std::atomic<std::uint64_t> seq_{0};
};

}  // namespace aether::engine
