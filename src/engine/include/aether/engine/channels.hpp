// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace aether::engine {

using ChannelId = int;
inline constexpr ChannelId kNoChannel = -1;

// Input calibration: dB SPL = dBFS + offsetDb. A calibration is only "valid" when it was established
// against an acoustic reference (calibrator) or a documented sensitivity; uncalibrated inputs are shown
// in dBFS only. Software calibration is not a certification of the measurement chain.
struct Calibration {
    bool valid = false;
    double offsetDb = 0.0;
    std::string method;            // "calibrator", "sensitivity", "manual"
    double referenceLevelDb = 94.0;
    double referenceFrequencyHz = 1000.0;
    double measuredDbfs = 0.0;     // level read during the calibration
    std::string timestampUtc;      // ISO 8601
    std::string microphone;        // model
    std::string serial;
    double sensitivityMvPerPa = 0.0;
    double inputGainDb = 0.0;      // interface gain setting noted at calibration time
    std::string notes;
};

// Offset from a calibrator reading: the calibrator produces referenceLevelDb, the input reads measuredDbfs.
[[nodiscard]] inline double calibrationOffset(double referenceLevelDb, double measuredDbfs) {
    return referenceLevelDb - measuredDbfs;
}
// Offset from a microphone sensitivity (mV/Pa) and the interface's full-scale input voltage (dBu, RMS of a
// full-scale sine): 94 dB SPL = 1 Pa produces sensitivity mV.
[[nodiscard]] double calibrationOffsetFromSensitivity(double sensitivityMvPerPa, double fullScaleDbu, double gainDb);

struct ChannelInfo {
    ChannelId id = kNoChannel;
    std::string key;         // persistent identity "<deviceId>#<index>"
    std::string deviceId;
    std::string deviceName;
    int index = 0;           // channel index on the device
    std::string name;        // user label (defaults to the device channel name)
    double sampleRate = 0.0;
    bool connected = false;
    bool virtualChannel = false;  // internal generator reference
    Calibration calibration;
};

struct ChannelMeter {
    double peakDbfs = -300.0;   // peak over the last meter interval (sample peak, dBFS re full-scale sine RMS)
    double rmsDbfs = -300.0;    // RMS over the last ~300 ms
    double peakHoldDbfs = -300.0;
    std::uint64_t clipCount = 0;  // samples at or above full scale since reset
    bool clipping = false;        // clipped within the last 2 s
    bool connected = false;
};

// Circular per-channel sample history addressed by absolute sample index. Written and read only by the
// analysis thread (no synchronisation needed there).
class ChannelHistory {
public:
    explicit ChannelHistory(std::size_t capacity = 1u << 20);
    void reset();
    void write(const float* data, std::size_t n, std::size_t stride = 1);
    // Absolute index one past the newest sample.
    [[nodiscard]] std::int64_t end() const noexcept { return end_; }
    [[nodiscard]] std::int64_t begin() const noexcept { return end_ > cap_ ? end_ - cap_ : 0; }
    [[nodiscard]] std::size_t capacity() const noexcept { return static_cast<std::size_t>(cap_); }
    // Copies [start, start + n); returns false if any part is not (or no longer) available.
    bool read(std::int64_t start, std::size_t n, float* out) const;

private:
    std::vector<float> buf_;
    std::int64_t cap_ = 0, mask_ = 0, end_ = 0;
};

}  // namespace aether::engine
