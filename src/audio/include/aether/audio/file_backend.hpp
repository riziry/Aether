// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/audio/audio_file.hpp"
#include "aether/audio/backend.hpp"

#include <functional>
#include <map>
#include <memory>
#include <mutex>

namespace aether::audio {

// Non-hardware devices for offline analysis, automation and automated tests:
//   input  "file:<path>"       plays a WAV/AIFF file as if it were captured (optionally looped)
//   input  "memory:<name>"     plays a registered in-memory signal
//   output "null:"             consumes output at the requested rate and discards it
//   output/input "loopback:<name>"  virtual cable: what is rendered to the output arrives at the input,
//                                   optionally passed through a "system under test" function first.
// With StreamConfig::realtime = false, streams run as fast as possible (the cable applies back-pressure).
class FileBackend final : public AudioBackend {
public:
    using Process = std::function<void(float* interleaved, std::size_t frames, int channels)>;

    FileBackend();
    ~FileBackend() override;

    std::string_view name() const override { return "File"; }
    std::vector<DeviceInfo> enumerate(bool detailed) override;
    bool owns(std::string_view id) const override;
    std::unique_ptr<Stream> createInput(const StreamConfig& cfg, InputSink* sink) override;
    std::unique_ptr<Stream> createOutput(const StreamConfig& cfg, OutputSource* source) override;

    void registerMemorySource(const std::string& name, std::shared_ptr<const AudioData> data);
    // Creates (or replaces) a virtual cable. `process` runs on the output thread for every block.
    void createLoopback(const std::string& name, int channels, double sampleRate, Process process = {});
    // Fault injection for tests: an unplugged cable behaves like a removed USB device. Running streams end with
    // StreamState::DeviceLost, the device disappears from enumeration and new streams cannot be created until it is
    // plugged in again.
    void setLoopbackPlugged(const std::string& name, bool plugged);
    // Fault injection for tests: the cable's real-time clock runs `ppm` parts per million fast (negative = slow)
    // while still reporting its nominal sample rate, like two unsynchronised interfaces. Set before opening streams.
    void setLoopbackClockPpm(const std::string& name, double ppm);

    struct Cable;

private:
    mutable std::mutex mutex_;
    std::map<std::string, std::shared_ptr<const AudioData>> memory_;
    std::map<std::string, std::shared_ptr<Cable>> cables_;
};

}  // namespace aether::audio
