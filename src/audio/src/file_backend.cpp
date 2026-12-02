// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/audio/file_backend.hpp"

#include "aether/audio/clock_monitor.hpp"
#include "aether/audio/ring_buffer.hpp"
#include "internal.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <thread>

namespace aether::audio {

struct FileBackend::Cable {
    std::string name;
    int channels = 2;
    double sampleRate = 48000.0;
    Process process;
    SpscRingBuffer<float> ring{1u << 20};
    std::atomic<bool> unplugged{false};
    std::atomic<double> clockPpm{0.0};
};

namespace {

using Clock = std::chrono::steady_clock;

// Common thread/state handling for the virtual streams.
class VirtualStream : public Stream {
public:
    VirtualStream(StreamConfig cfg, Direction dir, std::string name) : cfg_(std::move(cfg)) {
        status_.deviceId = cfg_.deviceId;
        status_.deviceName = std::move(name);
        status_.direction = dir;
        status_.format = SampleFormat::Float32;
    }
    ~VirtualStream() override { stop(); }

    bool start(std::string* error) override {
        if (thread_.joinable()) return true;
        std::string err;
        if (!prepare(err)) {
            setState(StreamState::Error, err);
            if (error) *error = err;
            return false;
        }
        stopFlag_ = false;
        {
            std::lock_guard lock(mutex_);
            status_.state = StreamState::Running;
            status_.error.clear();
        }
        thread_ = std::thread([this] { run(); });
        return true;
    }

    void stop() override {
        stopFlag_ = true;
        if (thread_.joinable()) thread_.join();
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
        return s;
    }

protected:
    virtual bool prepare(std::string& err) = 0;
    virtual bool block(std::size_t frames, const StreamTiming& t) = 0;  // false = finished
    virtual bool deviceGone() const { return false; }
    virtual double clockPpm() const { return 0.0; }

    void setState(StreamState s, std::string err = {}) {
        std::lock_guard lock(mutex_);
        status_.state = s;
        status_.error = std::move(err);
    }

    void run() {
        const std::size_t frames = static_cast<std::size_t>(status_.bufferFrames);
        const auto period = std::chrono::duration<double>(static_cast<double>(frames) / (status_.sampleRate * (1.0 + clockPpm() * 1e-6)));
        auto next = Clock::now();
        std::int64_t pos = 0;
        clock_.reset(status_.sampleRate);
        while (!stopFlag_) {
            if (cfg_.realtime) {
                next += std::chrono::duration_cast<Clock::duration>(period);
                std::this_thread::sleep_until(next);
            }
            if (deviceGone()) {
                setState(StreamState::DeviceLost, "device removed");
                return;
            }
            StreamTiming t;
            t.framePosition = pos;
            t.qpc100ns = systemTime100ns();
            if (!block(frames, t)) {
                setState(StreamState::Finished);
                return;
            }
            if (cfg_.realtime) clock_.update(pos, t.qpc100ns);
            pos += static_cast<std::int64_t>(frames);
            frames_ += frames;
            ++callbacks_;
        }
    }

    StreamConfig cfg_;
    mutable std::mutex mutex_;
    StreamStatus status_;
    std::atomic<bool> stopFlag_{false};
    std::atomic<std::uint64_t> frames_{0}, callbacks_{0}, xruns_{0};
    ClockMonitor clock_;
    std::thread thread_;
};

class FileInputStream final : public VirtualStream {
public:
    FileInputStream(StreamConfig cfg, InputSink* sink, std::shared_ptr<const AudioData> preset)
        : VirtualStream(std::move(cfg), Direction::Input, ""), sink_(sink), data_(std::move(preset)) {}

private:
    bool prepare(std::string& err) override {
        if (!data_) {
            const std::string path = cfg_.deviceId.substr(5);  // "file:"
            auto d = readAudioFile(path, &err);
            if (!d) return false;
            data_ = std::make_shared<const AudioData>(std::move(*d));
            status_.deviceName = path;
        }
        if (data_->channels <= 0 || data_->frames() == 0) {
            err = "audio data is empty";
            return false;
        }
        status_.sampleRate = data_->sampleRate;
        status_.channels = data_->channels;
        status_.bufferFrames = cfg_.bufferFrames > 0 ? cfg_.bufferFrames : 1024;
        status_.latencyMs = 1000.0 * status_.bufferFrames / status_.sampleRate;
        buf_.assign(static_cast<std::size_t>(status_.bufferFrames * data_->channels), 0.0f);
        return true;
    }

    bool block(std::size_t frames, const StreamTiming& t) override {
        const int ch = data_->channels;
        const std::size_t total = data_->frames();
        for (std::size_t i = 0; i < frames; ++i) {
            if (pos_ >= total) {
                if (!cfg_.loop) {
                    if (i == 0) return false;
                    std::fill(buf_.begin() + static_cast<std::ptrdiff_t>(i * ch), buf_.end(), 0.0f);
                    sink_->onInput(buf_.data(), i, ch, t);
                    return false;
                }
                pos_ = 0;
            }
            std::memcpy(buf_.data() + i * static_cast<std::size_t>(ch), data_->samples.data() + pos_ * static_cast<std::size_t>(ch),
                        sizeof(float) * static_cast<std::size_t>(ch));
            ++pos_;
        }
        sink_->onInput(buf_.data(), frames, ch, t);
        return true;
    }

    InputSink* sink_;
    std::shared_ptr<const AudioData> data_;
    std::vector<float> buf_;
    std::size_t pos_ = 0;
};

class NullOutputStream final : public VirtualStream {
public:
    NullOutputStream(StreamConfig cfg, OutputSource* src) : VirtualStream(std::move(cfg), Direction::Output, "Null output"), src_(src) {}

private:
    bool prepare(std::string&) override {
        status_.sampleRate = cfg_.sampleRate > 0 ? cfg_.sampleRate : 48000.0;
        status_.channels = cfg_.channels > 0 ? cfg_.channels : 2;
        status_.bufferFrames = cfg_.bufferFrames > 0 ? cfg_.bufferFrames : 512;
        status_.latencyMs = 1000.0 * status_.bufferFrames / status_.sampleRate;
        buf_.assign(static_cast<std::size_t>(status_.bufferFrames * status_.channels), 0.0f);
        return true;
    }
    bool block(std::size_t frames, const StreamTiming& t) override {
        src_->onOutput(buf_.data(), frames, status_.channels, t);
        return true;
    }
    OutputSource* src_;
    std::vector<float> buf_;
};

class CableOutputStream final : public VirtualStream {
public:
    CableOutputStream(StreamConfig cfg, OutputSource* src, std::shared_ptr<FileBackend::Cable> cable)
        : VirtualStream(std::move(cfg), Direction::Output, cable->name + " (virtual cable)"), src_(src), cable_(std::move(cable)) {}

private:
    bool prepare(std::string&) override {
        status_.sampleRate = cable_->sampleRate;
        status_.channels = cable_->channels;
        status_.bufferFrames = cfg_.bufferFrames > 0 ? cfg_.bufferFrames : 512;
        status_.latencyMs = 1000.0 * status_.bufferFrames / status_.sampleRate;
        buf_.assign(static_cast<std::size_t>(status_.bufferFrames * status_.channels), 0.0f);
        return true;
    }
    bool block(std::size_t frames, const StreamTiming& t) override {
        const std::size_t n = frames * static_cast<std::size_t>(status_.channels);
        // Back-pressure in non-real-time mode: wait until the cable has room.
        while (!cfg_.realtime && cable_->ring.writable() < n && !stopFlag_) std::this_thread::sleep_for(std::chrono::microseconds(200));
        src_->onOutput(buf_.data(), frames, status_.channels, t);
        if (cable_->process) cable_->process(buf_.data(), frames, status_.channels);
        if (cable_->ring.write(buf_.data(), n) < n) ++xruns_;
        return true;
    }
    bool deviceGone() const override { return cable_->unplugged.load(); }
    double clockPpm() const override { return cable_->clockPpm.load(); }
    OutputSource* src_;
    std::shared_ptr<FileBackend::Cable> cable_;
    std::vector<float> buf_;
};

class CableInputStream final : public VirtualStream {
public:
    CableInputStream(StreamConfig cfg, InputSink* sink, std::shared_ptr<FileBackend::Cable> cable)
        : VirtualStream(std::move(cfg), Direction::Input, cable->name + " (virtual cable)"), sink_(sink), cable_(std::move(cable)) {}

private:
    bool prepare(std::string&) override {
        status_.sampleRate = cable_->sampleRate;
        status_.channels = cable_->channels;
        status_.bufferFrames = cfg_.bufferFrames > 0 ? cfg_.bufferFrames : 512;
        status_.latencyMs = 1000.0 * status_.bufferFrames / status_.sampleRate;
        buf_.assign(static_cast<std::size_t>(status_.bufferFrames * status_.channels), 0.0f);
        return true;
    }
    bool block(std::size_t frames, const StreamTiming& t) override {
        const std::size_t n = frames * static_cast<std::size_t>(status_.channels);
        if (!cfg_.realtime) {
            while (cable_->ring.readable() < n && !stopFlag_) std::this_thread::sleep_for(std::chrono::microseconds(200));
        } else if (!primed_) {
            // Jitter buffer, as in real loopback drivers: the two sides are paced by separate timers that wake in
            // bursts, so start consuming only once four blocks are queued. This keeps the latency constant.
            if (cable_->ring.readable() < 4 * n) {
                std::fill_n(buf_.begin(), n, 0.0f);
                sink_->onInput(buf_.data(), frames, status_.channels, t);
                return true;
            }
            primed_ = true;
        }
        if (cfg_.realtime && cable_->ring.readable() < n) {
            // The output side stalled longer than the jitter buffer: deliver this block late rather than inserting
            // silence, so the sample stream stays continuous. Only a stall beyond 250 ms counts as a dropout.
            const auto deadline = Clock::now() + std::chrono::milliseconds(250);
            while (cable_->ring.readable() < n && !stopFlag_ && Clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        const std::size_t got = cable_->ring.read(buf_.data(), n);
        if (got < n) {
            std::fill(buf_.begin() + static_cast<std::ptrdiff_t>(got), buf_.begin() + static_cast<std::ptrdiff_t>(n), 0.0f);
            if (cfg_.realtime) {
                ++xruns_;
                primed_ = false;  // rebuild the jitter buffer after an underrun
            }
        }
        sink_->onInput(buf_.data(), frames, status_.channels, t);
        return true;
    }
    bool deviceGone() const override { return cable_->unplugged.load(); }
    double clockPpm() const override { return cable_->clockPpm.load(); }
    InputSink* sink_;
    std::shared_ptr<FileBackend::Cable> cable_;
    std::vector<float> buf_;
    bool primed_ = false;
};

}  // namespace

FileBackend::FileBackend() = default;
FileBackend::~FileBackend() = default;

bool FileBackend::owns(std::string_view id) const {
    return id.starts_with("file:") || id.starts_with("memory:") || id.starts_with("null:") || id.starts_with("loopback:");
}

std::vector<DeviceInfo> FileBackend::enumerate(bool) {
    std::vector<DeviceInfo> r;
    DeviceInfo null;
    null.id = "null:";
    null.name = "Null output (discard)";
    null.backend = "File";
    null.isOutput = true;
    null.outputChannels = 8;
    null.defaultSampleRate = 48000.0;
    null.sampleRates.assign(std::begin(kStandardSampleRates), std::end(kStandardSampleRates));
    null.formats = {SampleFormat::Float32};
    null.bufferSizes = {128, 256, 512, 1024, 2048};
    r.push_back(null);
    std::lock_guard lock(mutex_);
    for (const auto& [name, data] : memory_) {
        DeviceInfo d;
        d.id = "memory:" + name;
        d.name = name + " (memory)";
        d.backend = "File";
        d.isInput = true;
        d.inputChannels = data->channels;
        d.defaultSampleRate = data->sampleRate;
        d.sampleRates = {data->sampleRate};
        d.formats = {SampleFormat::Float32};
        r.push_back(d);
    }
    for (const auto& [name, cable] : cables_) {
        if (cable->unplugged.load()) continue;
        DeviceInfo d;
        d.id = "loopback:" + name;
        d.name = name + " (virtual cable)";
        d.backend = "File";
        d.isInput = d.isOutput = true;
        d.inputChannels = d.outputChannels = cable->channels;
        d.defaultSampleRate = cable->sampleRate;
        d.sampleRates = {cable->sampleRate};
        d.formats = {SampleFormat::Float32};
        r.push_back(d);
    }
    return r;
}

void FileBackend::registerMemorySource(const std::string& name, std::shared_ptr<const AudioData> data) {
    std::lock_guard lock(mutex_);
    memory_[name] = std::move(data);
}

void FileBackend::createLoopback(const std::string& name, int channels, double sampleRate, Process process) {
    auto c = std::make_shared<Cable>();
    c->name = name;
    c->channels = channels;
    c->sampleRate = sampleRate;
    c->process = std::move(process);
    std::lock_guard lock(mutex_);
    cables_[name] = std::move(c);
}

void FileBackend::setLoopbackPlugged(const std::string& name, bool plugged) {
    std::lock_guard lock(mutex_);
    if (auto it = cables_.find(name); it != cables_.end()) {
        if (plugged) it->second->ring.skip(it->second->ring.readable());  // a replugged device starts empty
        it->second->unplugged.store(!plugged);
    }
}

void FileBackend::setLoopbackClockPpm(const std::string& name, double ppm) {
    std::lock_guard lock(mutex_);
    if (auto it = cables_.find(name); it != cables_.end()) it->second->clockPpm.store(ppm);
}

std::unique_ptr<Stream> FileBackend::createInput(const StreamConfig& cfg, InputSink* sink) {
    if (cfg.deviceId.starts_with("file:")) return std::make_unique<FileInputStream>(cfg, sink, nullptr);
    std::lock_guard lock(mutex_);
    if (cfg.deviceId.starts_with("memory:")) {
        auto it = memory_.find(cfg.deviceId.substr(7));
        if (it == memory_.end()) return nullptr;
        return std::make_unique<FileInputStream>(cfg, sink, it->second);
    }
    if (cfg.deviceId.starts_with("loopback:")) {
        auto it = cables_.find(cfg.deviceId.substr(9));
        if (it == cables_.end() || it->second->unplugged.load()) return nullptr;
        return std::make_unique<CableInputStream>(cfg, sink, it->second);
    }
    return nullptr;
}

std::unique_ptr<Stream> FileBackend::createOutput(const StreamConfig& cfg, OutputSource* src) {
    if (cfg.deviceId.starts_with("null:")) return std::make_unique<NullOutputStream>(cfg, src);
    std::lock_guard lock(mutex_);
    if (cfg.deviceId.starts_with("loopback:")) {
        auto it = cables_.find(cfg.deviceId.substr(9));
        if (it == cables_.end() || it->second->unplugged.load()) return nullptr;
        return std::make_unique<CableOutputStream>(cfg, src, it->second);
    }
    return nullptr;
}

std::unique_ptr<AudioBackend> createFileBackend() { return std::make_unique<FileBackend>(); }

}  // namespace aether::audio
