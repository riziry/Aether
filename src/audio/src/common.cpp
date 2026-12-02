// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/audio/backend.hpp"
#include "aether/audio/clock_monitor.hpp"
#include "aether/audio/types.hpp"

#include "internal.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif

namespace aether::audio {

std::string_view sampleFormatName(SampleFormat f) {
    switch (f) {
        case SampleFormat::Int16: return "16-bit integer";
        case SampleFormat::Int24: return "24-bit integer";
        case SampleFormat::Int24In32: return "24-bit in 32-bit container";
        case SampleFormat::Int32: return "32-bit integer";
        case SampleFormat::Float32: return "32-bit float";
        case SampleFormat::Float64: return "64-bit float";
        case SampleFormat::Unknown: break;
    }
    return "unknown";
}

std::optional<SampleFormat> sampleFormatFromName(std::string_view s) {
    std::string k;
    for (char c : s)
        if (std::isalnum(static_cast<unsigned char>(c))) k.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (k == "int16" || k == "16" || k == "16bitinteger") return SampleFormat::Int16;
    if (k == "int24" || k == "24" || k == "24bitinteger") return SampleFormat::Int24;
    if (k == "int24in32" || k == "24bitin32bitcontainer") return SampleFormat::Int24In32;
    if (k == "int32" || k == "32" || k == "32bitinteger") return SampleFormat::Int32;
    if (k == "float32" || k == "float" || k == "32bitfloat") return SampleFormat::Float32;
    if (k == "float64" || k == "double" || k == "64bitfloat") return SampleFormat::Float64;
    return std::nullopt;
}

std::string_view shareModeName(ShareMode m) { return m == ShareMode::Exclusive ? "Exclusive" : "Shared"; }

std::string_view streamStateName(StreamState s) {
    switch (s) {
        case StreamState::Stopped: return "Stopped";
        case StreamState::Running: return "Running";
        case StreamState::Finished: return "Finished";
        case StreamState::Error: return "Error";
        case StreamState::DeviceLost: return "Device lost";
    }
    return "Unknown";
}

std::int64_t systemTime100ns() noexcept {
#ifdef _WIN32
    static const std::int64_t freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<std::int64_t>(f.QuadPart);
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    const std::int64_t q = static_cast<std::int64_t>(c.QuadPart);
    return (q / freq) * 10'000'000 + (q % freq) * 10'000'000 / freq;
#else
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() / 100;
#endif
}

// ------------------------------------------------------------------------------------------------
void ClockMonitor::reset(double nominal) noexcept {
    nominal_ = nominal;
    count_ = head_ = 0;
    lastTime_ = 0;
    firstTime_ = 0;
    rate_.store(0.0, std::memory_order_relaxed);
    ppm_.store(0.0, std::memory_order_relaxed);
    span_.store(0.0, std::memory_order_relaxed);
}

void ClockMonitor::update(std::int64_t framePos, std::int64_t t) noexcept {
    if (t <= 0) return;
    if (firstTime_ == 0) firstTime_ = t;
    if (t - firstTime_ < 10'000'000) return;  // 1 s warm-up
    if (count_ > 0 && t - lastTime_ < kInterval) return;
    lastTime_ = t;
    pos_[head_] = framePos;
    time_[head_] = t;
    head_ = (head_ + 1) % kPoints;
    if (count_ < kPoints) ++count_;
    if (count_ < 8) return;
    // Least squares frames = a + rate * seconds, relative to the oldest point for precision.
    const std::size_t oldest = (head_ + kPoints - count_) % kPoints;
    const std::int64_t p0 = pos_[oldest], t0 = time_[oldest];
    double st = 0, sp = 0, stt = 0, stp = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        const std::size_t k = (oldest + i) % kPoints;
        const double ts = static_cast<double>(time_[k] - t0) * 1e-7;
        const double ps = static_cast<double>(pos_[k] - p0);
        st += ts;
        sp += ps;
        stt += ts * ts;
        stp += ts * ps;
    }
    const double n = static_cast<double>(count_);
    const double den = n * stt - st * st;
    if (den <= 0.0) return;
    const double r = (n * stp - st * sp) / den;
    rate_.store(r, std::memory_order_relaxed);
    if (nominal_ > 0.0) ppm_.store((r / nominal_ - 1.0) * 1e6, std::memory_order_relaxed);
    span_.store(static_cast<double>(time_[(head_ + kPoints - 1) % kPoints] - t0) * 1e-7, std::memory_order_relaxed);
}

// ------------------------------------------------------------------------------------------------
AudioSystem::AudioSystem() = default;
AudioSystem::~AudioSystem() = default;

void AudioSystem::addBackend(std::unique_ptr<AudioBackend> b) {
    std::lock_guard lock(mutex_);
    backends_.push_back(std::move(b));
}

std::vector<AudioBackend*> AudioSystem::backends() const {
    std::lock_guard lock(mutex_);
    std::vector<AudioBackend*> r;
    for (const auto& b : backends_) r.push_back(b.get());
    return r;
}

AudioBackend* AudioSystem::backendFor(std::string_view id) const {
    std::lock_guard lock(mutex_);
    for (const auto& b : backends_)
        if (b->owns(id)) return b.get();
    return nullptr;
}

AudioBackend* AudioSystem::backend(std::string_view name) const {
    std::lock_guard lock(mutex_);
    for (const auto& b : backends_)
        if (b->name() == name) return b.get();
    return nullptr;
}

std::vector<DeviceInfo> AudioSystem::enumerate(bool detailed) {
    std::vector<DeviceInfo> all;
    for (AudioBackend* b : backends()) {
        if (!b->available()) continue;
        auto d = b->enumerate(detailed);
        all.insert(all.end(), std::make_move_iterator(d.begin()), std::make_move_iterator(d.end()));
    }
    return all;
}

std::unique_ptr<Stream> AudioSystem::createInput(const StreamConfig& cfg, InputSink* sink, std::string* error) {
    AudioBackend* b = backendFor(cfg.deviceId);
    if (!b) {
        if (error) *error = "No audio backend handles device '" + cfg.deviceId + "'";
        return nullptr;
    }
    return b->createInput(cfg, sink);
}

std::unique_ptr<Stream> AudioSystem::createOutput(const StreamConfig& cfg, OutputSource* src, std::string* error) {
    AudioBackend* b = backendFor(cfg.deviceId);
    if (!b) {
        if (error) *error = "No audio backend handles device '" + cfg.deviceId + "'";
        return nullptr;
    }
    return b->createOutput(cfg, src);
}

void AudioSystem::setDeviceEventHandler(std::function<void(const DeviceEvent&)> handler) {
    for (AudioBackend* b : backends()) b->setDeviceEventHandler(handler);
}

std::unique_ptr<AudioSystem> createDefaultAudioSystem() {
    auto sys = std::make_unique<AudioSystem>();
#ifdef _WIN32
    sys->addBackend(createWasapiBackend());
#endif
#ifdef AETHER_HAVE_RTAUDIO
    for (auto& b : createRtAudioBackends()) sys->addBackend(std::move(b));
#endif
    sys->addBackend(createFileBackend());
    return sys;
}

// ------------------------------------------------------------------------------------------------
void convertToFloat(const void* src, SampleFormat f, float* dst, std::size_t samples) noexcept {
    const auto* b = static_cast<const unsigned char*>(src);
    switch (f) {
        case SampleFormat::Float32: std::memcpy(dst, src, samples * sizeof(float)); break;
        case SampleFormat::Float64:
            for (std::size_t i = 0; i < samples; ++i) {
                double v;
                std::memcpy(&v, b + 8 * i, 8);
                dst[i] = static_cast<float>(v);
            }
            break;
        case SampleFormat::Int16:
            for (std::size_t i = 0; i < samples; ++i) {
                std::int16_t v;
                std::memcpy(&v, b + 2 * i, 2);
                dst[i] = static_cast<float>(v) * (1.0f / 32768.0f);
            }
            break;
        case SampleFormat::Int24:
            for (std::size_t i = 0; i < samples; ++i) {
                const unsigned char* p = b + 3 * i;
                std::int32_t v = static_cast<std::int32_t>(static_cast<std::uint32_t>(p[0]) << 8 |
                                                           static_cast<std::uint32_t>(p[1]) << 16 |
                                                           static_cast<std::uint32_t>(p[2]) << 24);
                dst[i] = static_cast<float>(static_cast<double>(v) * (1.0 / 2147483648.0));
            }
            break;
        case SampleFormat::Int32:
        case SampleFormat::Int24In32:
            for (std::size_t i = 0; i < samples; ++i) {
                std::int32_t v;
                std::memcpy(&v, b + 4 * i, 4);
                dst[i] = static_cast<float>(static_cast<double>(v) * (1.0 / 2147483648.0));
            }
            break;
        case SampleFormat::Unknown: std::fill(dst, dst + samples, 0.0f); break;
    }
}

void convertFromFloat(const float* src, SampleFormat f, void* dst, std::size_t samples) noexcept {
    auto* b = static_cast<unsigned char*>(dst);
    auto clampd = [](float v) { return std::clamp(static_cast<double>(v), -1.0, 1.0); };
    switch (f) {
        case SampleFormat::Float32: std::memcpy(dst, src, samples * sizeof(float)); break;
        case SampleFormat::Float64:
            for (std::size_t i = 0; i < samples; ++i) {
                const double v = src[i];
                std::memcpy(b + 8 * i, &v, 8);
            }
            break;
        case SampleFormat::Int16:
            for (std::size_t i = 0; i < samples; ++i) {
                const auto v = static_cast<std::int16_t>(std::clamp(std::lround(clampd(src[i]) * 32768.0), -32768L, 32767L));
                std::memcpy(b + 2 * i, &v, 2);
            }
            break;
        case SampleFormat::Int24:
            for (std::size_t i = 0; i < samples; ++i) {
                const auto v = static_cast<std::int32_t>(std::clamp(std::llround(clampd(src[i]) * 8388608.0), -8388608LL, 8388607LL));
                unsigned char* p = b + 3 * i;
                p[0] = static_cast<unsigned char>(v & 0xFF);
                p[1] = static_cast<unsigned char>((v >> 8) & 0xFF);
                p[2] = static_cast<unsigned char>((v >> 16) & 0xFF);
            }
            break;
        case SampleFormat::Int32:
        case SampleFormat::Int24In32:
            for (std::size_t i = 0; i < samples; ++i) {
                const auto v = static_cast<std::int32_t>(
                    std::clamp(std::llround(clampd(src[i]) * 2147483648.0), -2147483648LL, 2147483647LL));
                std::memcpy(b + 4 * i, &v, 4);
            }
            break;
        case SampleFormat::Unknown: std::memset(dst, 0, samples); break;
    }
}

std::size_t bytesPerSample(SampleFormat f) noexcept {
    switch (f) {
        case SampleFormat::Int16: return 2;
        case SampleFormat::Int24: return 3;
        case SampleFormat::Int24In32:
        case SampleFormat::Int32:
        case SampleFormat::Float32: return 4;
        case SampleFormat::Float64: return 8;
        case SampleFormat::Unknown: break;
    }
    return 0;
}

}  // namespace aether::audio
