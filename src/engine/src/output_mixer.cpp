// SPDX-License-Identifier: GPL-3.0-or-later
#include "output_mixer.hpp"

#include "aether/engine/generator.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace aether::engine {

double typicalCrestDb(dsp::SignalType t) {
    switch (t) {
        case dsp::SignalType::Sine:
        case dsp::SignalType::LinearSweep:
        case dsp::SignalType::LogSweep: return 0.0;   // level is already the sine's peak-referenced dBFS
        case dsp::SignalType::DualSine: return 6.0;   // two equal tones can add up in phase
        default: return 10.0;  // Gaussian/pseudo-random noise: ~4.5 sigma peaks above the AES17 level
    }
}

OutputMixer::OutputMixer(std::size_t tapCapacity) : tapBuf_(kMixBlock, 0.0f) {
    for (auto& t : taps_) t = std::make_unique<audio::SpscRingBuffer<float>>(tapCapacity);
}

OutputMixer::~OutputMixer() {
    // No audio thread may be running at this point (the stream is stopped first).
    Command c;
    while (commands_.read(&c, 1) == 1)
        if (c.op == Op::Install) delete c.voice;
    for (Voice*& v : voices_) {
        delete v;
        v = nullptr;
    }
    collectGarbage();
}

bool OutputMixer::install(int slot, std::unique_ptr<Voice> v, float gain, std::uint32_t ramp) {
    if (slot < 0 || slot >= kSlots) return false;
    Command c{Op::Install, slot, v.get(), gain, ramp};
    if (commands_.write(&c, 1) != 1) return false;
    finished_[static_cast<std::size_t>(slot)].store(false);
    v.release();
    return true;
}

bool OutputMixer::setTarget(int slot, float gain, std::uint32_t ramp) {
    if (slot < 0 || slot >= kSlots) return false;
    Command c{Op::Target, slot, nullptr, gain, ramp};
    return commands_.write(&c, 1) == 1;
}

bool OutputMixer::remove(int slot) {
    if (slot < 0 || slot >= kSlots) return false;
    Command c{Op::Remove, slot, nullptr, 0.0f, 0};
    return commands_.write(&c, 1) == 1;
}

void OutputMixer::collectGarbage() {
    Voice* v = nullptr;
    while (garbage_.read(&v, 1) == 1) delete v;
}

void OutputMixer::retire(Voice* v) noexcept {
    if (!v) return;
    if (garbage_.write(&v, 1) != 1) {
        // Garbage queue full (control thread not collecting): keep the voice alive rather than freeing on
        // the audio thread. This leaks only in a pathological situation.
    }
}

void OutputMixer::render(float* out, std::size_t frames, int channels) noexcept {
    std::size_t done = 0;
    while (done < frames) {
        const std::size_t n = std::min(kMixBlock, frames - done);
        renderBlock(out + done * static_cast<std::size_t>(channels), n, channels);
        done += n;
    }
}

void OutputMixer::renderBlock(float* out, std::size_t frames, int channels) noexcept {
    // Apply queued control commands.
    Command c;
    for (int i = 0; i < 64 && commands_.read(&c, 1) == 1; ++i) {
        const auto s = static_cast<std::size_t>(c.slot);
        auto rampStep = [&](Voice* v) {
            v->target = c.gain;
            v->step = c.ramp == 0 ? 1e9f : std::abs(v->target - v->gain) / static_cast<float>(c.ramp);
        };
        switch (c.op) {
            case Op::Install:
                retire(voices_[s]);
                voices_[s] = c.voice;
                c.voice->gain = 0.0f;
                rampStep(c.voice);
                break;
            case Op::Target:
                if (voices_[s]) rampStep(voices_[s]);
                break;
            case Op::Remove:
                retire(voices_[s]);
                voices_[s] = nullptr;
                break;
        }
    }

    std::memset(out, 0, frames * static_cast<std::size_t>(channels) * sizeof(float));
    const bool stop = emergency_.load(std::memory_order_acquire);
    for (std::size_t s = 0; s < voices_.size(); ++s) {
        Voice* v = voices_[s];
        auto& tap = *taps_[s];
        if (!v) {
            std::fill_n(tapBuf_.begin(), frames, 0.0f);
            tap.write(tapBuf_.data(), frames);  // keep every tap continuous (dropped if nobody drains it)
            continue;
        }
        if (stop && v->target != 0.0f) {
            v->target = 0.0f;
            v->step = std::max(v->gain / 96.0f, 1e-6f);  // ~2 ms fade to silence
        }
        // Per-sample gain ramp
        bool silent = true;
        for (std::size_t i = 0; i < frames; ++i) {
            if (v->gain < v->target)
                v->gain = std::min(v->target, v->gain + v->step);
            else if (v->gain > v->target)
                v->gain = std::max(v->target, v->gain - v->step);
            v->gains[i] = v->gain;
            if (v->gain != 0.0f) silent = false;
        }
        if (silent) {
            std::fill_n(tapBuf_.begin(), frames, 0.0f);
            tap.write(tapBuf_.data(), frames);
            continue;
        }
        bool allFinished = true;
        for (std::size_t k = 0; k < v->sources.size(); ++k) {
            v->sources[k]->render(v->scratch[k].data(), frames);
            if (!v->sources[k]->finished()) allFinished = false;
        }
        if (allFinished && !v->sources.empty()) finished_[s].store(true);
        for (const auto& r : v->routes) {
            if (r.channel < 0 || r.channel >= channels) continue;
            const float* src = v->scratch[static_cast<std::size_t>(r.source)].data();
            for (std::size_t i = 0; i < frames; ++i) out[i * static_cast<std::size_t>(channels) + static_cast<std::size_t>(r.channel)] += src[i] * v->gains[i] * r.trim;
        }
        if (!v->sources.empty()) {
            const float* src = v->scratch[0].data();
            for (std::size_t i = 0; i < frames; ++i) tapBuf_[i] = src[i] * v->gains[i];
        } else {
            std::fill_n(tapBuf_.begin(), frames, 0.0f);
        }
        tap.write(tapBuf_.data(), frames);
    }
    // Clip protection and metering on the final mix.
    float peak = 0.0f;
    std::uint64_t clipped = 0;
    const std::size_t total = frames * static_cast<std::size_t>(channels);
    for (std::size_t i = 0; i < total; ++i) {
        const float a = std::abs(out[i]);
        peak = std::max(peak, a);
        if (a >= 1.0f) {
            ++clipped;
            out[i] = out[i] > 0.0f ? 1.0f : -1.0f;
        }
    }
    if (clipped) clips_.fetch_add(clipped, std::memory_order_relaxed);
    float prev = peak_.load(std::memory_order_relaxed);
    while (peak > prev && !peak_.compare_exchange_weak(prev, peak, std::memory_order_relaxed)) {
    }
}

}  // namespace aether::engine
