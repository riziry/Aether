// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/audio/backend.hpp"
#include "aether/engine/channels.hpp"
#include "aether/engine/engines.hpp"
#include "aether/engine/generator.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace aether::engine {

struct EngineEvent {
    enum class Kind {
        DeviceAdded,
        DeviceRemoved,
        DeviceLost,
        DeviceRecovered,
        DefaultDeviceChanged,
        DeviceFormatChanged,
        StreamError,
        InputOverflow,
        EmergencyStop,
        Info,
    };
    Kind kind = Kind::Info;
    std::string deviceId;
    std::string message;
};
[[nodiscard]] std::string_view engineEventName(EngineEvent::Kind k);

struct DeviceSessionStatus {
    audio::StreamStatus stream;
    audio::StreamConfig config;
    std::uint64_t overflows = 0;  // blocks dropped because the analysis thread fell behind
    bool lost = false;            // waiting for the device to come back
    std::vector<ChannelId> channels;
};

struct EngineStats {
    double analysisLoad = 0.0;  // fraction of wall time spent in the analysis loop
    double sampleRate = 0.0;
    std::size_t engines = 0;
    std::size_t inputs = 0, outputs = 0;
};

// Central object: audio devices, channels, analysis thread, measurement engines and signal generators.
class AudioEngine {
public:
    explicit AudioEngine(std::unique_ptr<audio::AudioSystem> system = nullptr);
    ~AudioEngine();
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    [[nodiscard]] audio::AudioSystem& audioSystem();
    [[nodiscard]] std::vector<audio::DeviceInfo> devices(bool detailed = false);

    // Session sample rate. All streams run at this rate; 0 = adopt the rate of the first opened device.
    [[nodiscard]] double sampleRate() const;
    bool setSampleRate(double fs, std::string* error);

    bool openInput(audio::StreamConfig cfg, std::string* error);
    void closeInput(const std::string& deviceId);
    bool openOutput(audio::StreamConfig cfg, std::string* error);
    void closeOutput(const std::string& deviceId);
    void closeAll();
    [[nodiscard]] std::vector<DeviceSessionStatus> inputs() const;
    [[nodiscard]] std::vector<DeviceSessionStatus> outputs() const;
    [[nodiscard]] bool isOutputOpen(const std::string& deviceId) const;

    // Channels ------------------------------------------------------------------------------------
    [[nodiscard]] std::vector<ChannelInfo> channels() const;
    [[nodiscard]] std::optional<ChannelInfo> channel(ChannelId id) const;
    [[nodiscard]] std::optional<ChannelId> findChannel(const std::string& key) const;
    void setChannelName(ChannelId id, std::string name);
    void setCalibration(ChannelId id, const Calibration& cal);
    // Remembered per channel key and applied whenever that channel (re)appears.
    void setCalibrationForKey(const std::string& key, const Calibration& cal);
    [[nodiscard]] ChannelMeter meter(ChannelId id) const;
    void resetClipIndicators();
    // Copies the newest n samples of a channel.
    bool recentSamples(ChannelId id, std::size_t n, std::vector<float>& out) const;
    // Waits for n *new* samples on every listed channel (same timeline as the first) and returns them.
    bool record(std::span<const ChannelId> ids, std::size_t n, std::vector<std::vector<float>>& out, double timeoutSeconds,
                const std::function<bool()>& cancelled = {});

    // Measurement engines ------------------------------------------------------------------------
    std::shared_ptr<SpectrumEngine> addSpectrumEngine(std::string name, SpectrumConfig cfg);
    std::shared_ptr<TransferEngine> addTransferEngine(std::string name, TransferConfig cfg);
    std::shared_ptr<SplEngine> addSplEngine(std::string name, SplMeterConfig cfg);
    std::shared_ptr<LiveAverageEngine> addLiveAverageEngine(std::string name, LiveAverageConfig cfg);
    void removeEngine(int id);
    [[nodiscard]] std::vector<std::shared_ptr<MeasurementEngine>> engines() const;
    [[nodiscard]] std::shared_ptr<MeasurementEngine> engine(int id) const;

    // Signal generators (always created disabled) ------------------------------------------------
    int addGenerator(const GeneratorSettings& s);
    bool updateGenerator(int id, const GeneratorSettings& s, std::string* error);
    void removeGenerator(int id);
    bool enableGenerator(int id, std::string* error);
    void disableGenerator(int id);
    // Changes > kLargeLevelStepDb while enabled require confirmLargeIncrease = true.
    bool setGeneratorLevel(int id, double dbfs, bool confirmLargeIncrease, std::string* error);
    [[nodiscard]] std::vector<int> generatorIds() const;
    [[nodiscard]] std::optional<GeneratorSettings> generatorSettings(int id) const;
    [[nodiscard]] GeneratorStatus generatorStatus(int id) const;
    // Immediately silences every output (about 2 ms fade) and disables all generators.
    void emergencyStop();
    [[nodiscard]] bool emergencyStopped() const;
    [[nodiscard]] double safetyLimitDbfs() const;
    void setSafetyLimitDbfs(double dbfs);

    void setEventHandler(std::function<void(const EngineEvent&)> handler);
    [[nodiscard]] double timeSeconds() const;
    [[nodiscard]] EngineStats stats() const;

    struct Impl;

private:
    std::unique_ptr<Impl> d_;
};

}  // namespace aether::engine
