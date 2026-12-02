// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aether::audio {

enum class SampleFormat { Unknown, Int16, Int24, Int24In32, Int32, Float32, Float64 };
enum class ShareMode { Shared, Exclusive };
enum class Direction { Input, Output };

[[nodiscard]] std::string_view sampleFormatName(SampleFormat f);
[[nodiscard]] std::optional<SampleFormat> sampleFormatFromName(std::string_view s);
[[nodiscard]] std::string_view shareModeName(ShareMode m);

inline constexpr double kStandardSampleRates[] = {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0};

struct DeviceInfo {
    std::string id;       // unique, backend-prefixed ("wasapi:...", "wasapi-loopback:...", "file:...", "rtaudio-ds:...")
    std::string name;     // friendly name
    std::string backend;  // "WASAPI", "WASAPI loopback", "DirectSound (RtAudio)", "ASIO (RtAudio)", "File"
    bool isInput = false;
    bool isOutput = false;
    int inputChannels = 0;
    int outputChannels = 0;
    std::vector<std::string> channelNames;
    double defaultSampleRate = 0.0;             // shared-mode engine rate (WASAPI mix format)
    SampleFormat defaultFormat = SampleFormat::Unknown;
    std::vector<double> sampleRates;            // rates the device accepts natively
    std::vector<SampleFormat> formats;          // formats the device accepts natively
    bool supportsExclusive = false;
    bool supportsShared = true;
    double defaultPeriodMs = 0.0;
    double minimumPeriodMs = 0.0;
    std::vector<int> bufferSizes;               // suggested buffer sizes in frames
    bool isDefault = false;
    bool detailed = false;                      // exclusive-mode capabilities were probed
};

struct StreamConfig {
    std::string deviceId;
    double sampleRate = 0.0;      // 0 = device default
    int bufferFrames = 0;         // 0 = device default period
    ShareMode mode = ShareMode::Shared;
    SampleFormat preferredFormat = SampleFormat::Float32;  // exclusive mode preference
    int channels = 0;             // 0 = device default channel count
    bool allowResampling = false; // shared mode: let the OS convert to sampleRate (otherwise must match)
    bool realtime = true;         // file backend: pace delivery in real time
    bool loop = false;            // file backend: loop the file
};

// Passed with every buffer on the audio thread.
struct StreamTiming {
    std::int64_t framePosition = 0;  // device frame index of the first frame in the buffer
    std::int64_t qpc100ns = 0;       // system time (QueryPerformanceCounter, 100 ns units) of the first frame, 0 if unknown
    bool discontinuity = false;      // the backend reported a glitch before this buffer
};

enum class StreamState { Stopped, Running, Finished, Error, DeviceLost };
[[nodiscard]] std::string_view streamStateName(StreamState s);

struct StreamStatus {
    StreamState state = StreamState::Stopped;
    std::string error;
    std::string deviceId;
    std::string deviceName;
    Direction direction = Direction::Input;
    ShareMode mode = ShareMode::Shared;
    SampleFormat format = SampleFormat::Unknown;
    double sampleRate = 0.0;
    int channels = 0;
    int bufferFrames = 0;
    double latencyMs = 0.0;       // stream latency reported by the driver plus one buffer
    std::uint64_t frames = 0;     // frames delivered so far
    std::uint64_t callbacks = 0;
    std::uint64_t glitches = 0;   // discontinuities reported by the device / OS
    std::uint64_t xruns = 0;      // buffer underruns (output) or overruns (input)
    double measuredRate = 0.0;    // sample rate measured against the system clock (0 = not yet known)
    double clockPpm = 0.0;        // (measured / nominal - 1) * 1e6
};

struct DeviceEvent {
    enum class Kind { Added, Removed, StateChanged, DefaultChanged, FormatChanged };
    Kind kind = Kind::StateChanged;
    std::string deviceId;
};

}  // namespace aether::audio
