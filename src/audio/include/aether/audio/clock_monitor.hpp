// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace aether::audio {

// System time in 100 ns units on the same clock as WASAPI stream timestamps (QueryPerformanceCounter).
[[nodiscard]] std::int64_t systemTime100ns() noexcept;

// Estimates a device's true sample rate from (frame position, system time) pairs by least squares over a
// sliding window. update() is called from the audio thread (no allocation, O(window) every few hundred ms);
// rate()/ppm() may be read from any thread.
class ClockMonitor {
public:
    void reset(double nominalRate) noexcept;
    // framePos: device frames; qpc100ns: system time in 100 ns units.
    void update(std::int64_t framePos, std::int64_t qpc100ns) noexcept;

    [[nodiscard]] double rate() const noexcept { return rate_.load(std::memory_order_relaxed); }
    [[nodiscard]] double ppm() const noexcept { return ppm_.load(std::memory_order_relaxed); }
    // Seconds of history in the current estimate.
    [[nodiscard]] double span() const noexcept { return span_.load(std::memory_order_relaxed); }

private:
    static constexpr std::size_t kPoints = 128;
    static constexpr std::int64_t kInterval = 2'500'000;  // record a point every 250 ms
    std::array<std::int64_t, kPoints> pos_{};
    std::array<std::int64_t, kPoints> time_{};
    std::size_t count_ = 0, head_ = 0;
    std::int64_t lastTime_ = 0;
    std::int64_t firstTime_ = 0;  // ignore the first second: stream start-up (pre-roll) distorts the slope
    double nominal_ = 0.0;
    std::atomic<double> rate_{0.0}, ppm_{0.0}, span_{0.0};
};

}  // namespace aether::audio
