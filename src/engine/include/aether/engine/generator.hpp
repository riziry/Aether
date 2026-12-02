// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/generator.hpp"
#include "aether/engine/channels.hpp"

#include <string>
#include <vector>

namespace aether::engine {

struct OutputRoute {
    int channel = 0;      // output channel on the device (0-based)
    double trimDb = 0.0;  // per-channel trim
    bool enabled = true;
};

enum class GeneratorMode {
    Mono,       // the same signal on every routed channel
    MultiMono,  // independent (decorrelated) noise per routed channel
    File,       // WAV/AIFF playlist; file channels map to routes in order (mono files feed all routes)
};

struct GeneratorSettings {
    std::string name = "Generator";
    std::string outputDeviceId;
    std::vector<OutputRoute> routes;
    dsp::SignalSpec signal;           // signal.levelDbfs is the generator level
    GeneratorMode mode = GeneratorMode::Mono;
    std::vector<std::string> files;   // File mode playlist, played back to back
    bool loopFiles = true;
    double fadeInMs = 500.0;
    double fadeOutMs = 50.0;
    bool internalReference = true;    // publish the generated signal as a virtual input channel
};

struct GeneratorStatus {
    int id = 0;
    bool enabled = false;
    bool emergencyStopped = false;
    double levelDbfs = -300.0;
    double estimatedPeakDbfs = -300.0;  // level plus the signal's typical crest factor
    bool headroomWarning = false;       // the estimated peak reaches full scale
    std::uint64_t outputClipCount = 0;  // samples clipped on this generator's output device
    bool clipping = false;              // clipped in the last 2 s
    double outputPeakDbfs = -300.0;
    bool finished = false;              // one-shot sweep or file finished
    std::string deviceName;
    bool deviceOpen = false;
    std::vector<int> channels;
    ChannelId referenceChannel = kNoChannel;
    std::string error;
};

// Typical peak-to-RMS ratio used for headroom warnings (dB above the AES17 level).
[[nodiscard]] double typicalCrestDb(dsp::SignalType t);

inline constexpr double kDefaultGeneratorLevelDbfs = -30.0;
inline constexpr double kDefaultSafetyLimitDbfs = -6.0;
inline constexpr double kLargeLevelStepDb = 10.0;

}  // namespace aether::engine
