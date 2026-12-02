// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/window.hpp"
#include "aether/engine/channels.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace aether::engine {

class AudioEngine;

enum class IrMethod {
    DualChannel,    // H1 between a reference and a measurement channel, any excitation (noise, music, sweeps)
    Sweep,          // single channel: AETHER plays one exponential sweep and deconvolves the recording
    PeriodicNoise,  // AETHER plays periodic pseudo-random noise; the generator's internal reference is the reference
};
[[nodiscard]] std::string_view irMethodName(IrMethod m);

struct IrMeasurementConfig {
    IrMethod method = IrMethod::DualChannel;
    ChannelId reference = kNoChannel;     // DualChannel
    ChannelId measurement = kNoChannel;
    std::size_t irLength = 131072;        // samples (power of two, up to 524288)
    int averages = 4;                     // DualChannel: frames (50 % overlap); PeriodicNoise: periods
    double delayMs = 0.0;                 // DualChannel reference delay compensation
    dsp::WindowType window = dsp::WindowType::Hann;
    double preRollMs = 20.0;              // samples kept before t = 0
    // Excitation played by AETHER (Sweep, PeriodicNoise)
    std::string outputDeviceId;
    std::vector<int> outputChannels;
    double levelDbfs = -20.0;
    double sweepStartHz = 20.0;
    double sweepEndHz = 20000.0;
    double sweepSeconds = 5.0;
    double tailSeconds = 2.0;             // recording continues after the sweep for the room decay
    bool pinkPeriodicNoise = true;
};

struct IrMeasurementResult {
    bool ok = false;
    std::string error;
    double sampleRate = 0.0;
    std::vector<double> ir;
    std::size_t zeroIndex = 0;  // index of t = 0 in `ir`
    std::string description;
    bool includesSystemLatency = false;  // single-channel methods: t = 0 is when playback was requested
};

// Runs one measurement on a worker thread. Destruction cancels and joins.
class IrMeasurement {
public:
    IrMeasurement(AudioEngine& engine, IrMeasurementConfig cfg);
    ~IrMeasurement();
    IrMeasurement(const IrMeasurement&) = delete;
    IrMeasurement& operator=(const IrMeasurement&) = delete;

    void start();
    void cancel() noexcept { cancel_.store(true); }
    [[nodiscard]] bool running() const noexcept { return running_.load(); }
    [[nodiscard]] double progress() const noexcept { return progress_.load(); }
    [[nodiscard]] std::string stage() const;
    [[nodiscard]] std::optional<IrMeasurementResult> result() const;

private:
    void run();
    IrMeasurementResult runDualChannel(ChannelId ref, ChannelId meas, std::size_t n, int averages, dsp::WindowType w,
                                       double delayMs, int skipFrames);
    IrMeasurementResult runSweep();
    IrMeasurementResult runPeriodic();
    void setStage(std::string s);

    AudioEngine& engine_;
    IrMeasurementConfig cfg_;
    std::thread thread_;
    std::atomic<bool> cancel_{false}, running_{false};
    std::atomic<double> progress_{0.0};
    mutable std::mutex mutex_;
    std::string stage_;
    std::optional<IrMeasurementResult> result_;
};

}  // namespace aether::engine
