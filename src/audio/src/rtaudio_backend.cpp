// SPDX-License-Identifier: GPL-3.0-or-later
// RtAudio adapter: DirectSound always, ASIO when built against a user-supplied Steinberg ASIO SDK.
// WASAPI is handled by the native backend (exclusive mode, notifications, timestamps).
#ifdef AETHER_HAVE_RTAUDIO

#include "aether/audio/clock_monitor.hpp"
#include "internal.hpp"

#include <RtAudio.h>

#include <atomic>
#include <format>
#include <mutex>

namespace aether::audio {
namespace {

class RtStream final : public Stream {
public:
    RtStream(RtAudio::Api api, std::string prefix, StreamConfig cfg, Direction dir, InputSink* sink, OutputSource* src)
        : api_(api), prefix_(std::move(prefix)), cfg_(std::move(cfg)), dir_(dir), sink_(sink), src_(src) {
        status_.deviceId = cfg_.deviceId;
        status_.direction = dir;
        status_.format = SampleFormat::Float32;
    }
    ~RtStream() override { stop(); }

    bool start(std::string* error) override {
        if (audio_ && audio_->isStreamRunning()) return true;
        lastError_.clear();
        audio_ = std::make_unique<RtAudio>(api_, [this](RtAudioErrorType type, const std::string& text) {
            if (type == RTAUDIO_WARNING) return;
            std::lock_guard lock(mutex_);
            lastError_ = text;
            if (type == RTAUDIO_DEVICE_DISCONNECT) status_.state = StreamState::DeviceLost;
        });
        audio_->showWarnings(false);
        const std::string wanted = cfg_.deviceId.substr(prefix_.size());
        unsigned int id = 0;
        RtAudio::DeviceInfo info;
        bool found = false;
        for (unsigned int d : audio_->getDeviceIds()) {
            info = audio_->getDeviceInfo(d);
            if (info.name == wanted) {
                id = d;
                found = true;
                break;
            }
        }
        if (!found) return fail(error, "device not found: " + wanted);
        const unsigned int avail = dir_ == Direction::Input ? info.inputChannels : info.outputChannels;
        channels_ = static_cast<int>(cfg_.channels > 0 ? std::min<unsigned>(static_cast<unsigned>(cfg_.channels), avail) : avail);
        if (channels_ <= 0) return fail(error, "device has no channels in this direction");
        RtAudio::StreamParameters p;
        p.deviceId = id;
        p.nChannels = static_cast<unsigned int>(channels_);
        unsigned int frames = cfg_.bufferFrames > 0 ? static_cast<unsigned int>(cfg_.bufferFrames) : 512;
        const unsigned int rate = cfg_.sampleRate > 0 ? static_cast<unsigned int>(cfg_.sampleRate)
                                                      : (info.preferredSampleRate ? info.preferredSampleRate : 48000);
        RtAudio::StreamOptions opt;
        opt.flags = RTAUDIO_SCHEDULE_REALTIME | RTAUDIO_MINIMIZE_LATENCY;
        opt.streamName = "AETHER";
        const auto rc = audio_->openStream(dir_ == Direction::Output ? &p : nullptr, dir_ == Direction::Input ? &p : nullptr,
                                           RTAUDIO_FLOAT32, rate, &frames, &RtStream::callback, this, &opt);
        if (rc != RTAUDIO_NO_ERROR) return fail(error, lastErrorOr("could not open the stream"));
        silence_.assign(static_cast<std::size_t>(frames) * static_cast<std::size_t>(channels_), 0.0f);
        clock_.reset(rate);
        {
            std::lock_guard lock(mutex_);
            status_.deviceName = info.name;
            status_.sampleRate = audio_->getStreamSampleRate();
            status_.channels = channels_;
            status_.bufferFrames = static_cast<int>(frames);
            status_.latencyMs = 1000.0 * (static_cast<double>(audio_->getStreamLatency()) + frames) / status_.sampleRate;
        }
        if (audio_->startStream() != RTAUDIO_NO_ERROR) return fail(error, lastErrorOr("could not start the stream"));
        std::lock_guard lock(mutex_);
        status_.state = StreamState::Running;
        return true;
    }

    void stop() override {
        if (!audio_) return;
        if (audio_->isStreamRunning()) audio_->stopStream();
        if (audio_->isStreamOpen()) audio_->closeStream();
        audio_.reset();
        std::lock_guard lock(mutex_);
        if (status_.state == StreamState::Running) status_.state = StreamState::Stopped;
    }

    StreamStatus status() const override {
        std::lock_guard lock(mutex_);
        StreamStatus s = status_;
        s.frames = frames_.load();
        s.callbacks = callbacks_.load();
        s.xruns = xruns_.load();
        s.measuredRate = clock_.rate();
        s.clockPpm = clock_.ppm();
        if (!lastError_.empty() && s.error.empty()) s.error = lastError_;
        return s;
    }

private:
    static int callback(void* out, void* in, unsigned int n, double, RtAudioStreamStatus st, void* user) {
        auto* self = static_cast<RtStream*>(user);
        if (st & (RTAUDIO_INPUT_OVERFLOW | RTAUDIO_OUTPUT_UNDERFLOW)) ++self->xruns_;
        StreamTiming t;
        t.framePosition = self->pos_;
        t.qpc100ns = systemTime100ns();
        t.discontinuity = st != 0;
        self->clock_.update(t.framePosition, t.qpc100ns);
        if (self->dir_ == Direction::Input && in)
            self->sink_->onInput(static_cast<const float*>(in), n, self->channels_, t);
        else if (self->dir_ == Direction::Output && out)
            self->src_->onOutput(static_cast<float*>(out), n, self->channels_, t);
        self->pos_ += n;
        self->frames_ += n;
        ++self->callbacks_;
        return 0;
    }

    bool fail(std::string* error, const std::string& msg) {
        {
            std::lock_guard lock(mutex_);
            status_.state = StreamState::Error;
            status_.error = msg;
        }
        if (audio_ && audio_->isStreamOpen()) audio_->closeStream();
        audio_.reset();
        if (error) *error = msg;
        return false;
    }
    std::string lastErrorOr(const char* fallback) {
        std::lock_guard lock(mutex_);
        return lastError_.empty() ? fallback : lastError_;
    }

    RtAudio::Api api_;
    std::string prefix_;
    StreamConfig cfg_;
    Direction dir_;
    InputSink* sink_;
    OutputSource* src_;
    std::unique_ptr<RtAudio> audio_;
    int channels_ = 0;
    std::int64_t pos_ = 0;
    std::vector<float> silence_;
    mutable std::mutex mutex_;
    StreamStatus status_;
    std::string lastError_;
    std::atomic<std::uint64_t> frames_{0}, callbacks_{0}, xruns_{0};
    ClockMonitor clock_;
};

class RtAudioBackend final : public AudioBackend {
public:
    RtAudioBackend(RtAudio::Api api, std::string name, std::string prefix)
        : api_(api), name_(std::move(name)), prefix_(std::move(prefix)) {}

    std::string_view name() const override { return name_; }
    bool owns(std::string_view id) const override { return id.starts_with(prefix_); }

    std::vector<DeviceInfo> enumerate(bool) override {
        std::vector<DeviceInfo> out;
        RtAudio a(api_);
        a.showWarnings(false);
        for (unsigned int id : a.getDeviceIds()) {
            const auto info = a.getDeviceInfo(id);
            DeviceInfo d;
            d.id = prefix_ + info.name;
            d.name = info.name;
            d.backend = name_;
            d.isInput = info.inputChannels > 0;
            d.isOutput = info.outputChannels > 0;
            d.inputChannels = static_cast<int>(info.inputChannels);
            d.outputChannels = static_cast<int>(info.outputChannels);
            d.defaultSampleRate = info.preferredSampleRate;
            for (unsigned int r : info.sampleRates) d.sampleRates.push_back(r);
            d.formats = {SampleFormat::Float32};
            d.isDefault = info.isDefaultInput || info.isDefaultOutput;
            d.bufferSizes = {128, 256, 512, 1024, 2048};
            const int ch = std::max(d.inputChannels, d.outputChannels);
            for (int c = 0; c < ch; ++c) d.channelNames.push_back(std::format("Ch {}", c + 1));
            out.push_back(std::move(d));
        }
        return out;
    }

    std::unique_ptr<Stream> createInput(const StreamConfig& cfg, InputSink* sink) override {
        return std::make_unique<RtStream>(api_, prefix_, cfg, Direction::Input, sink, nullptr);
    }
    std::unique_ptr<Stream> createOutput(const StreamConfig& cfg, OutputSource* src) override {
        return std::make_unique<RtStream>(api_, prefix_, cfg, Direction::Output, nullptr, src);
    }

private:
    RtAudio::Api api_;
    std::string name_, prefix_;
};

}  // namespace

std::vector<std::unique_ptr<AudioBackend>> createRtAudioBackends() {
    std::vector<std::unique_ptr<AudioBackend>> r;
    std::vector<RtAudio::Api> apis;
    RtAudio::getCompiledApi(apis);
    for (auto api : apis) {
        if (api == RtAudio::WINDOWS_DS) r.push_back(std::make_unique<RtAudioBackend>(api, "DirectSound (RtAudio)", "rtaudio-ds:"));
        if (api == RtAudio::WINDOWS_ASIO) r.push_back(std::make_unique<RtAudioBackend>(api, "ASIO (RtAudio)", "rtaudio-asio:"));
    }
    return r;
}

}  // namespace aether::audio

#endif  // AETHER_HAVE_RTAUDIO
