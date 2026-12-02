// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/audio/types.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace aether::audio {

// Real-time callbacks. Implementations run on the backend's audio thread: they must not allocate, lock,
// block, or perform I/O. Buffers are interleaved 32-bit float.
class InputSink {
public:
    virtual ~InputSink() = default;
    virtual void onInput(const float* interleaved, std::size_t frames, int channels, const StreamTiming& t) noexcept = 0;
};

class OutputSource {
public:
    virtual ~OutputSource() = default;
    // Must fill frames * channels samples.
    virtual void onOutput(float* interleaved, std::size_t frames, int channels, const StreamTiming& t) noexcept = 0;
};

class Stream {
public:
    virtual ~Stream() = default;
    // Opens the device and starts streaming. Returns false and fills `error` if the device rejects the format.
    virtual bool start(std::string* error) = 0;
    virtual void stop() = 0;
    [[nodiscard]] virtual StreamStatus status() const = 0;
};

class AudioBackend {
public:
    virtual ~AudioBackend() = default;
    [[nodiscard]] virtual std::string_view name() const = 0;
    [[nodiscard]] virtual bool available() const { return true; }
    // detailed = also probe exclusive-mode rates/formats (slower).
    [[nodiscard]] virtual std::vector<DeviceInfo> enumerate(bool detailed) = 0;
    [[nodiscard]] virtual bool owns(std::string_view deviceId) const = 0;
    [[nodiscard]] virtual std::unique_ptr<Stream> createInput(const StreamConfig& cfg, InputSink* sink) = 0;
    [[nodiscard]] virtual std::unique_ptr<Stream> createOutput(const StreamConfig& cfg, OutputSource* source) = 0;
    // Device hot-plug / default / format notifications, delivered on an arbitrary thread.
    virtual void setDeviceEventHandler(std::function<void(const DeviceEvent&)> handler) { (void)handler; }
};

// Holds all backends compiled into this build (WASAPI, RtAudio DirectSound/ASIO, file).
class AudioSystem {
public:
    AudioSystem();
    ~AudioSystem();
    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    void addBackend(std::unique_ptr<AudioBackend> backend);
    [[nodiscard]] std::vector<AudioBackend*> backends() const;
    [[nodiscard]] AudioBackend* backendFor(std::string_view deviceId) const;
    [[nodiscard]] AudioBackend* backend(std::string_view name) const;

    [[nodiscard]] std::vector<DeviceInfo> enumerate(bool detailed = false);
    [[nodiscard]] std::unique_ptr<Stream> createInput(const StreamConfig& cfg, InputSink* sink, std::string* error);
    [[nodiscard]] std::unique_ptr<Stream> createOutput(const StreamConfig& cfg, OutputSource* src, std::string* error);
    void setDeviceEventHandler(std::function<void(const DeviceEvent&)> handler);

private:
    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<AudioBackend>> backends_;
};

// AudioSystem with every backend available on this platform.
[[nodiscard]] std::unique_ptr<AudioSystem> createDefaultAudioSystem();

}  // namespace aether::audio
