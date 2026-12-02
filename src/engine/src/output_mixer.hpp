// SPDX-License-Identifier: GPL-3.0-or-later
// Real-time output mixing for the signal generator. Private to the engine.
#pragma once

#include "aether/audio/ring_buffer.hpp"
#include "aether/dsp/generator.hpp"

#include <array>
#include <atomic>
#include <memory>
#include <vector>

namespace aether::engine {

inline constexpr std::size_t kMixBlock = 4096;

// One generator's signal on one output device. Built on a control thread, then owned by the audio thread
// until it is retired back through the garbage queue (never freed on the audio thread).
struct Voice {
    struct Route {
        int channel = 0;
        int source = 0;
        float trim = 1.0f;
    };
    std::vector<std::unique_ptr<dsp::SignalSource>> sources;
    std::vector<Route> routes;
    std::vector<std::vector<float>> scratch;  // one block per source
    std::vector<float> gains;                 // per-sample gain for the block
    // audio-thread state
    float gain = 0.0f, target = 0.0f, step = 0.0f;
};

// Up to kSlots generator voices on one output device. Every slot also feeds a continuous mono "tap" of its
// post-gain signal (zeros when silent): the internal reference for transfer-function measurements. A tap's
// sample index equals the output device's frame index since the stream started.
class OutputMixer {
public:
    static constexpr int kSlots = 8;

    explicit OutputMixer(std::size_t tapCapacity = 1u << 18);
    ~OutputMixer();
    OutputMixer(const OutputMixer&) = delete;
    OutputMixer& operator=(const OutputMixer&) = delete;

    // Control thread ----------------------------------------------------------------------------
    // Replaces the voice in `slot`; the new voice starts silent and ramps to `gain` over rampSamples.
    bool install(int slot, std::unique_ptr<Voice> v, float gain, std::uint32_t rampSamples);
    bool setTarget(int slot, float gain, std::uint32_t rampSamples);
    bool remove(int slot);
    void emergency() noexcept { emergency_.store(true, std::memory_order_release); }
    void clearEmergency() noexcept { emergency_.store(false, std::memory_order_release); }
    [[nodiscard]] bool emergencyActive() const noexcept { return emergency_.load(std::memory_order_acquire); }
    void collectGarbage();
    [[nodiscard]] bool finished(int slot) const noexcept { return finished_[static_cast<std::size_t>(slot)].load(); }
    [[nodiscard]] std::uint64_t clipCount() const noexcept { return clips_.load(); }
    [[nodiscard]] float takePeak() noexcept { return peak_.exchange(0.0f); }
    [[nodiscard]] audio::SpscRingBuffer<float>& tap(int slot) { return *taps_[static_cast<std::size_t>(slot)]; }

    // Audio thread --------------------------------------------------------------------------------
    void render(float* out, std::size_t frames, int channels) noexcept;

private:
    enum class Op : std::uint8_t { Install, Target, Remove };
    struct Command {
        Op op;
        int slot;
        Voice* voice;
        float gain;
        std::uint32_t ramp;
    };
    void renderBlock(float* out, std::size_t frames, int channels) noexcept;
    void retire(Voice* v) noexcept;

    std::array<Voice*, kSlots> voices_{};
    std::array<std::atomic<bool>, kSlots> finished_{};
    std::array<std::unique_ptr<audio::SpscRingBuffer<float>>, kSlots> taps_;
    std::vector<float> tapBuf_;
    audio::SpscRingBuffer<Command> commands_{256};
    audio::SpscRingBuffer<Voice*> garbage_{256};
    std::atomic<bool> emergency_{false};
    std::atomic<std::uint64_t> clips_{0};
    std::atomic<float> peak_{0.0f};
};

}  // namespace aether::engine
