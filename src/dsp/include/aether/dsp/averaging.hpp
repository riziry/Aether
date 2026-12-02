// SPDX-License-Identifier: GPL-3.0-or-later
//
// Averaging primitives. See docs/DSP.md for the mathematical definition of every mode.
//
// Time (frame) averaging of spectra:
//   None         - the most recent frame only.
//   Fifo         - arithmetic mean of the last M frames (sliding window). M can be given as a frame count or
//                  derived from a time span ("time-based averaging"). For large M the window is kept in at
//                  most S slots holding the sum of g = ceil(M/S) consecutive frames ("blocked FIFO"), which
//                  bounds memory; the effective window then extends by up to g-1 frames.
//   Exponential  - first-order recursive average  A_n = a*F_n + (1-a)*A_{n-1},  a = 1 - exp(-hop/tau).
//   Infinite     - cumulative arithmetic mean since the last reset.
// The averaged quantity determines the physical meaning: averaging power spectra is power (RMS) averaging;
// averaging cross-spectra (complex) is vector averaging, the basis of the H1 transfer-function estimate.
#pragma once

#include "aether/dsp/types.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace aether::dsp {

enum class AverageMode { None, Fifo, Exponential, Infinite };

[[nodiscard]] std::string_view averageModeName(AverageMode m);
[[nodiscard]] std::optional<AverageMode> averageModeFromName(std::string_view s);

// Exponential smoothing coefficient for a given update interval and time constant.
[[nodiscard]] inline double exponentialAlpha(double hopSeconds, double tauSeconds) {
    if (tauSeconds <= 0.0) return 1.0;
    return 1.0 - std::exp(-hopSeconds / tauSeconds);
}

template <class T>
class SpectralAverager {
public:
    static constexpr std::size_t kDefaultBudgetBytes = 8u << 20;

    // FIFO ring slots for `bins` values of `elementSize` bytes within the memory budget (4 .. 64). Frames beyond
    // the slot count are grouped (summed) per slot.
    [[nodiscard]] static std::size_t fifoSlots(std::size_t bins, std::size_t elementSize, std::size_t budgetBytes = kDefaultBudgetBytes) {
        return std::clamp<std::size_t>(budgetBytes / std::max<std::size_t>(1, bins * elementSize), 4, 64);
    }

    // forcedSlots > 0 fixes the FIFO layout. Averagers whose results are combined (Gxy / Gxx) must share one
    // layout, otherwise they average different frames (field audit AUD-17). (Not named "slots": Qt macro.)
    void configure(std::size_t bins, AverageMode mode, std::size_t fifoFrames = 1, double alpha = 1.0,
                   std::size_t budgetBytes = kDefaultBudgetBytes, std::size_t forcedSlots = 0) {
        bins_ = bins;
        mode_ = mode;
        alpha_ = std::clamp(alpha, 1e-9, 1.0);
        fifoFrames_ = std::max<std::size_t>(1, fifoFrames);
        const std::size_t maxSlots = forcedSlots > 0 ? forcedSlots : fifoSlots(bins, sizeof(T), budgetBytes);
        slots_ = std::min(fifoFrames_, maxSlots);
        group_ = (fifoFrames_ + slots_ - 1) / slots_;
        state_.assign(bins, T{});
        partial_.assign(mode == AverageMode::Fifo ? bins : 0, T{});
        ring_.assign(mode == AverageMode::Fifo ? slots_ * bins : 0, T{});
        reset();
    }

    void reset() {
        std::fill(state_.begin(), state_.end(), T{});
        std::fill(partial_.begin(), partial_.end(), T{});
        std::fill(ring_.begin(), ring_.end(), T{});
        frames_ = 0;
        partialCount_ = 0;
        filled_ = 0;
        head_ = 0;
        pushes_ = 0;
    }

    void add(std::span<const T> frame) {
        const std::size_t n = std::min(frame.size(), bins_);
        switch (mode_) {
            case AverageMode::None:
                std::copy_n(frame.begin(), n, state_.begin());
                frames_ = 1;
                break;
            case AverageMode::Infinite:
                for (std::size_t i = 0; i < n; ++i) state_[i] += frame[i];
                ++frames_;
                break;
            case AverageMode::Exponential: {
                // Until 1/alpha frames have been seen, use the cumulative mean so the average starts unbiased.
                ++frames_;
                const double a = std::max(alpha_, 1.0 / static_cast<double>(frames_));
                for (std::size_t i = 0; i < n; ++i) state_[i] += (frame[i] - state_[i]) * a;
                break;
            }
            case AverageMode::Fifo: {
                for (std::size_t i = 0; i < n; ++i) partial_[i] += frame[i];
                if (++partialCount_ == group_) pushPartial();
                break;
            }
        }
    }

    // Writes the current average into out (size >= bins).
    void average(std::span<T> out) const {
        const std::size_t n = std::min(out.size(), bins_);
        switch (mode_) {
            case AverageMode::None:
            case AverageMode::Exponential: std::copy_n(state_.begin(), n, out.begin()); break;
            case AverageMode::Infinite: {
                const double s = frames_ ? 1.0 / static_cast<double>(frames_) : 0.0;
                for (std::size_t i = 0; i < n; ++i) out[i] = state_[i] * s;
                break;
            }
            case AverageMode::Fifo: {
                const std::size_t count = filled_ * group_ + partialCount_;
                const double s = count ? 1.0 / static_cast<double>(count) : 0.0;
                for (std::size_t i = 0; i < n; ++i) out[i] = (state_[i] + partial_[i]) * s;
                break;
            }
        }
    }

    [[nodiscard]] std::size_t frames() const noexcept {
        if (mode_ == AverageMode::Fifo) return std::min(filled_ * group_ + partialCount_, fifoFrames_ + group_ - 1);
        return frames_;
    }
    [[nodiscard]] std::size_t bins() const noexcept { return bins_; }
    [[nodiscard]] AverageMode mode() const noexcept { return mode_; }

private:
    void pushPartial() {
        T* slot = ring_.data() + head_ * bins_;
        if (filled_ == slots_) {
            for (std::size_t i = 0; i < bins_; ++i) state_[i] += partial_[i] - slot[i];
        } else {
            for (std::size_t i = 0; i < bins_; ++i) state_[i] += partial_[i];
            ++filled_;
        }
        std::copy(partial_.begin(), partial_.end(), slot);
        std::fill(partial_.begin(), partial_.end(), T{});
        partialCount_ = 0;
        head_ = (head_ + 1) % slots_;
        // Re-sum periodically so add/subtract rounding errors cannot accumulate.
        if (++pushes_ % (slots_ * 4) == 0) {
            std::fill(state_.begin(), state_.end(), T{});
            for (std::size_t s = 0; s < filled_; ++s) {
                const T* src = ring_.data() + s * bins_;
                for (std::size_t i = 0; i < bins_; ++i) state_[i] += src[i];
            }
        }
    }

    std::size_t bins_ = 0;
    AverageMode mode_ = AverageMode::None;
    double alpha_ = 1.0;
    std::size_t fifoFrames_ = 1, slots_ = 1, group_ = 1;
    std::vector<T> state_, partial_, ring_;
    std::size_t frames_ = 0, partialCount_ = 0, filled_ = 0, head_ = 0, pushes_ = 0;
};

// ------------------------------------------------------------------------------------------------
// Averaging of several responses at one frequency (stored-trace averaging, spatial averaging and
// multi-engine live averaging). Magnitudes are linear ratios, phases in radians, coherence 0..1.
//   Power             |H| = sqrt(mean |H_i|^2)                  phase = arg(sum |H_i|^2 e^{j phi_i})
//   Linear            |H| = mean |H_i|                          phase = arg(sum |H_i| e^{j phi_i})
//   Polar (dB)        |H|dB = mean(20 log10 |H_i|)              phase = arg(sum e^{j phi_i})
//   Complex (vector)  H = mean(H_i)  (phase differences between inputs reduce the magnitude)
//   CoherenceWeighted weights w_i = g_i/(1-g_i) (g = coherence, clamped), the inverse relative variance
//                     of the H1 estimate; applied to the dB magnitudes and to the unit phasors.
// The resulting coherence is the plain mean (or the weighted mean for CoherenceWeighted).
// ------------------------------------------------------------------------------------------------
enum class TraceAverageType { Power, Linear, Polar, Vector, CoherenceWeighted };  // Vector = "complex" average

[[nodiscard]] std::string_view traceAverageName(TraceAverageType t);
[[nodiscard]] std::optional<TraceAverageType> traceAverageFromName(std::string_view s);

struct ResponsePoint {
    double magnitude = 0.0;  // linear
    double phase = 0.0;      // radians
    double coherence = 1.0;  // 0..1
};

[[nodiscard]] ResponsePoint averageResponses(std::span<const ResponsePoint> pts, TraceAverageType type);

}  // namespace aether::dsp
