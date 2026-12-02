// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/engine/ir_measurement.hpp"

#include "aether/dsp/excitation.hpp"
#include "aether/dsp/transfer.hpp"
#include "aether/engine/audio_engine.hpp"

#include <chrono>
#include <format>

namespace aether::engine {

std::string_view irMethodName(IrMethod m) {
    switch (m) {
        case IrMethod::DualChannel: return "Dual-channel (H1)";
        case IrMethod::Sweep: return "Single-channel log sweep";
        case IrMethod::PeriodicNoise: return "Periodic pseudo-random noise";
    }
    return "IR";
}

IrMeasurement::IrMeasurement(AudioEngine& engine, IrMeasurementConfig cfg) : engine_(engine), cfg_(std::move(cfg)) {}

IrMeasurement::~IrMeasurement() {
    cancel();
    if (thread_.joinable()) thread_.join();
}

void IrMeasurement::start() {
    if (running_.load()) return;
    if (thread_.joinable()) thread_.join();
    cancel_.store(false);
    running_.store(true);
    progress_.store(0.0);
    {
        std::lock_guard lock(mutex_);
        result_.reset();
    }
    thread_ = std::thread([this] { run(); });
}

std::string IrMeasurement::stage() const {
    std::lock_guard lock(mutex_);
    return stage_;
}

std::optional<IrMeasurementResult> IrMeasurement::result() const {
    std::lock_guard lock(mutex_);
    return result_;
}

void IrMeasurement::setStage(std::string s) {
    std::lock_guard lock(mutex_);
    stage_ = std::move(s);
}

void IrMeasurement::run() {
    IrMeasurementResult r;
    try {
        switch (cfg_.method) {
            case IrMethod::DualChannel:
                r = runDualChannel(cfg_.reference, cfg_.measurement, cfg_.irLength, cfg_.averages, cfg_.window, cfg_.delayMs, 0);
                break;
            case IrMethod::Sweep: r = runSweep(); break;
            case IrMethod::PeriodicNoise: r = runPeriodic(); break;
        }
    } catch (const std::exception& e) {
        r.ok = false;
        r.error = e.what();
    }
    if (cancel_.load() && r.error.empty()) {
        r.ok = false;
        r.error = "cancelled";
    }
    progress_.store(1.0);
    setStage(r.ok ? "done" : "failed");
    {
        std::lock_guard lock(mutex_);
        result_ = std::move(r);
    }
    running_.store(false);
}

IrMeasurementResult IrMeasurement::runDualChannel(ChannelId ref, ChannelId meas, std::size_t n, int averages, dsp::WindowType w,
                                                  double delayMs, int skipFrames) {
    IrMeasurementResult r;
    const double fs = engine_.sampleRate();
    n = std::clamp<std::size_t>(dsp::nextPowerOfTwo(n), 1024, 524288);
    averages = std::max(1, averages);
    const bool periodic = w == dsp::WindowType::Rectangular;
    const std::size_t hop = periodic ? n : n / 2;
    const std::size_t frames = static_cast<std::size_t>(averages + skipFrames);
    const auto d = static_cast<std::size_t>(std::max(0.0, std::floor(delayMs * fs / 1000.0)));
    const std::size_t total = n + hop * (frames - 1) + d;
    if (fs <= 0.0) {
        r.error = "no audio device is running";
        return r;
    }
    setStage(std::format("capturing {:.1f} s", static_cast<double>(total) / fs));
    std::vector<std::vector<float>> rec;
    const ChannelId ids[] = {ref, meas};
    const auto t0 = std::chrono::steady_clock::now();
    const double expected = static_cast<double>(total) / fs;
    const bool ok = engine_.record(ids, total, rec, expected + 5.0, [&] {
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        progress_.store(std::min(0.9, 0.9 * el / expected));
        return cancel_.load();
    });
    if (!ok) {
        r.error = cancel_.load() ? "cancelled" : "capture failed (device stopped or channel unavailable)";
        return r;
    }
    setStage("computing");
    dsp::TransferAccumulator acc;
    acc.configure(n, w, dsp::AverageMode::Infinite, 1, 1.0, dsp::TfAveraging::Vector);
    for (std::size_t f = static_cast<std::size_t>(skipFrames); f < frames; ++f) {
        const std::size_t start = f * hop;
        acc.addFrame(rec[0].data() + start, rec[1].data() + start + d);
    }
    dsp::TransferSpectra s;
    acc.appendSpectra(0, n / 2 + 1, fs, s);
    const double frac = delayMs / 1000.0 - static_cast<double>(d) / fs;
    const auto full = dsp::impulseFromSpectra(s.gxy, s.gxx, n, fs, frac);  // t = 0 at n/2
    const std::size_t pre = std::min(n / 2, static_cast<std::size_t>(cfg_.preRollMs * fs / 1000.0));
    r.ir.assign(full.begin() + static_cast<std::ptrdiff_t>(n / 2 - pre), full.end());
    r.zeroIndex = pre;
    r.sampleRate = fs;
    r.ok = true;
    r.description = std::format("{}; {} samples; {} averages; {}", irMethodName(cfg_.method), n, averages, dsp::windowName(w));
    return r;
}

IrMeasurementResult IrMeasurement::runSweep() {
    IrMeasurementResult r;
    const double fs = engine_.sampleRate();
    if (fs <= 0.0 || !engine_.isOutputOpen(cfg_.outputDeviceId)) {
        r.error = "open the output device for the sweep first";
        return r;
    }
    if (cfg_.outputChannels.empty()) {
        r.error = "select at least one output channel";
        return r;
    }
    GeneratorSettings gs;
    gs.name = "IR sweep";
    gs.outputDeviceId = cfg_.outputDeviceId;
    for (int c : cfg_.outputChannels) gs.routes.push_back({c, 0.0, true});
    gs.signal.type = dsp::SignalType::LogSweep;
    gs.signal.levelDbfs = cfg_.levelDbfs;
    gs.signal.sweepStartHz = cfg_.sweepStartHz;
    gs.signal.sweepEndHz = std::min(cfg_.sweepEndHz, fs / 2.0);
    gs.signal.sweepSeconds = cfg_.sweepSeconds;
    gs.signal.sweepSilenceSeconds = cfg_.tailSeconds;
    gs.signal.loop = false;
    gs.fadeInMs = 0.0;  // the sweep carries its own fades; the voice must start at full level
    gs.internalReference = false;
    const int gen = engine_.addGenerator(gs);
    std::string err;
    const std::size_t total = static_cast<std::size_t>((cfg_.sweepSeconds + cfg_.tailSeconds + 0.5) * fs);
    setStage("playing sweep");
    if (!engine_.enableGenerator(gen, &err)) {
        engine_.removeGenerator(gen);
        r.error = err;
        return r;
    }
    std::vector<std::vector<float>> rec;
    const ChannelId ids[] = {cfg_.measurement};
    const auto t0 = std::chrono::steady_clock::now();
    const double expected = static_cast<double>(total) / fs;
    const bool ok = engine_.record(ids, total, rec, expected + 5.0, [&] {
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        progress_.store(std::min(0.9, 0.9 * el / expected));
        return cancel_.load();
    });
    engine_.disableGenerator(gen);
    engine_.removeGenerator(gen);
    if (!ok) {
        r.error = cancel_.load() ? "cancelled" : "capture failed";
        return r;
    }
    setStage("deconvolving");
    dsp::SweepSpec sw;
    sw.fStart = gs.signal.sweepStartHz;
    sw.fEnd = gs.signal.sweepEndHz;
    sw.seconds = gs.signal.sweepSeconds;
    sw.logarithmic = true;
    sw.amplitude = dsp::dbToAmplitude(cfg_.levelDbfs);
    const auto x = dsp::makeSweep(sw, fs);
    std::vector<double> y(rec[0].begin(), rec[0].end());
    const std::size_t pre = static_cast<std::size_t>(cfg_.preRollMs * fs / 1000.0);
    dsp::DeconvolutionOptions opt;
    opt.fLow = sw.fStart;
    opt.fHigh = sw.fEnd;
    opt.preRollSamples = pre;
    r.ir = dsp::deconvolve(y, x, fs, std::clamp<std::size_t>(cfg_.irLength, 4096, 524288) + pre, opt);
    r.zeroIndex = pre;
    r.sampleRate = fs;
    r.ok = true;
    r.includesSystemLatency = true;
    r.description = std::format("{}; {:.0f}-{:.0f} Hz; {:.1f} s; {:.1f} dBFS", irMethodName(cfg_.method), sw.fStart, sw.fEnd,
                                sw.seconds, cfg_.levelDbfs);
    return r;
}

IrMeasurementResult IrMeasurement::runPeriodic() {
    IrMeasurementResult r;
    const double fs = engine_.sampleRate();
    if (fs <= 0.0 || !engine_.isOutputOpen(cfg_.outputDeviceId)) {
        r.error = "open the output device first";
        return r;
    }
    GeneratorSettings gs;
    gs.name = "IR periodic noise";
    gs.outputDeviceId = cfg_.outputDeviceId;
    for (int c : cfg_.outputChannels) gs.routes.push_back({c, 0.0, true});
    gs.signal.type = cfg_.pinkPeriodicNoise ? dsp::SignalType::PseudoRandomPink : dsp::SignalType::PseudoRandomWhite;
    const std::size_t n = std::clamp<std::size_t>(dsp::nextPowerOfTwo(cfg_.irLength), 4096, 524288);
    int log2 = 0;
    while ((std::size_t{1} << log2) < n) ++log2;
    gs.signal.periodLog2 = log2;
    gs.signal.levelDbfs = cfg_.levelDbfs;
    gs.fadeInMs = 200.0;
    gs.internalReference = true;
    const int gen = engine_.addGenerator(gs);
    std::string err;
    if (!engine_.enableGenerator(gen, &err)) {
        engine_.removeGenerator(gen);
        r.error = err;
        return r;
    }
    const ChannelId ref = engine_.generatorStatus(gen).referenceChannel;
    // Let the fade-in finish and the room reach a steady state before capturing whole periods.
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    r = runDualChannel(ref, cfg_.measurement, n, cfg_.averages, dsp::WindowType::Rectangular, cfg_.delayMs, 1);
    engine_.disableGenerator(gen);
    engine_.removeGenerator(gen);
    if (r.ok) {
        r.includesSystemLatency = true;
        r.description = std::format("{}; period {} samples; {} averages", irMethodName(cfg_.method), n, cfg_.averages);
    }
    return r;
}

}  // namespace aether::engine
