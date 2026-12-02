// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/engine/engines.hpp"

#include <algorithm>
#include <cmath>

namespace aether::engine {

namespace {
std::int64_t alignDown(std::int64_t v, std::size_t step) {
    const auto s = static_cast<std::int64_t>(step);
    return v >= 0 ? (v / s) * s : -(((-v) + s - 1) / s) * s;
}

bool structuralChange(const TransferConfig& a, const TransferConfig& b) {
    return a.reference != b.reference || a.measurement != b.measurement || a.multiTimeWindow != b.multiTimeWindow ||
           a.fftSize != b.fftSize || a.window != b.window || a.overlap != b.overlap || a.averaging != b.averaging ||
           a.averageFrames != b.averageFrames || a.averageSeconds != b.averageSeconds || a.averagingType != b.averagingType;
}
}  // namespace

TransferEngine::TransferEngine(int id, std::string name, TransferConfig cfg)
    : MeasurementEngine(EngineKind::Transfer, id, std::move(name)), pending_(std::move(cfg)) {
    delay_.tracking = pending_.trackDelay;
}

TransferConfig TransferEngine::config() const {
    std::lock_guard lock(cfgMutex_);
    return pending_;
}

void TransferEngine::setConfig(const TransferConfig& cfg) {
    {
        std::lock_guard lock(cfgMutex_);
        if (structuralChange(cfg, pending_)) structural_ = true;
        pending_ = cfg;
        dirty_ = true;
    }
    std::lock_guard lock(delayMutex_);
    if (delay_.tracking != cfg.trackDelay) {
        delay_.tracking = cfg.trackDelay;
        if (cfg.trackDelay) delay_.stable = false;
    }
}

void TransferEngine::setDelayMs(double ms) {
    std::lock_guard lock(cfgMutex_);
    pending_.delayMs = ms;
    dirty_ = true;
}

double TransferEngine::delayMs() const {
    std::lock_guard lock(cfgMutex_);
    return pending_.delayMs;
}

void TransferEngine::setTracking(bool on) {
    {
        std::lock_guard lock(cfgMutex_);
        pending_.trackDelay = on;
        dirty_ = true;
    }
    std::lock_guard lock(delayMutex_);
    delay_.tracking = on;
    if (on) delay_.stable = false;
}

DelayStatus TransferEngine::delayStatus() const {
    std::lock_guard lock(delayMutex_);
    return delay_;
}

void TransferEngine::rebuild(double fs) {
    fs_ = fs;
    windows_.clear();
    std::size_t longest = 0;
    if (cfg_.multiTimeWindow) {
        for (const auto& m : dsp::designMultiTimeWindows(fs)) {
            Window w;
            w.fftSize = m.fftSize;
            w.kLo = m.kLo;
            w.kHi = m.kHi;
            windows_.push_back(std::move(w));
        }
    } else {
        Window w;
        w.fftSize = std::clamp<std::size_t>(dsp::nextPowerOfTwo(cfg_.fftSize), 128, 131072);
        w.kLo = 1;
        w.kHi = w.fftSize / 2 + 1;
        windows_.push_back(std::move(w));
    }
    for (auto& w : windows_) longest = std::max(longest, w.fftSize);
    const double overlap = std::clamp(cfg_.overlap, 0.0, 0.875);
    for (auto& w : windows_) {
        w.hop = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(static_cast<double>(w.fftSize) * (1.0 - overlap))));
        // Averaging covers the same time span in every window: averageFrames frames of the longest window.
        const double hopSec = static_cast<double>(w.hop) / fs;
        const double longestHopSec = static_cast<double>(longest) * (1.0 - overlap) / fs;
        const auto fifo = static_cast<std::size_t>(std::max(1.0, std::round(static_cast<double>(cfg_.averageFrames) * longestHopSec / hopSec)));
        w.acc.configure(w.fftSize, cfg_.window, cfg_.averaging, fifo, dsp::exponentialAlpha(hopSec, cfg_.averageSeconds),
                        cfg_.averagingType);
        w.nextEnd = -1;
    }
    ref_.assign(longest, 0.0f);
    meas_.assign(longest, 0.0f);
    refPower_ = measPower_ = 0.0;
}

void TransferEngine::process(const ProcessContext& ctx) {
    const double fs = ctx.sampleRate();
    if (fs <= 0.0) return;
    bool rebuildNeeded = false;
    {
        std::lock_guard lock(cfgMutex_);
        if (dirty_) {
            const auto oldDelay = static_cast<std::int64_t>(std::floor(cfg_.delayMs * fs / 1000.0));
            const auto newDelay = static_cast<std::int64_t>(std::floor(pending_.delayMs * fs / 1000.0));
            rebuildNeeded = structural_ || oldDelay != newDelay;
            structural_ = false;
            cfg_ = pending_;
            dirty_ = false;
        }
    }
    if (rebuildNeeded || fs != fs_ || windows_.empty()) rebuild(fs);
    if (takeReset())
        for (auto& w : windows_) w.acc.reset();

    runDelayFinder(ctx);
    if (!active()) return;

    const ChannelHistory* hr = ctx.history(cfg_.reference);
    const ChannelHistory* hm = ctx.history(cfg_.measurement);
    if (!hr || !hm) return;

    const double delaySamples = cfg_.delayMs * fs / 1000.0;
    const auto d = static_cast<std::int64_t>(std::floor(delaySamples));
    const std::int64_t em = hm->end();
    bool any = false;
    for (std::size_t wi = 0; wi < windows_.size(); ++wi) {
        Window& w = windows_[wi];
        const auto n = static_cast<std::int64_t>(w.fftSize);
        if (w.nextEnd < 0 || em - w.nextEnd > static_cast<std::int64_t>(hm->capacity() / 2) || w.nextEnd - em > n)
            w.nextEnd = alignDown(em, w.hop);
        int frames = 0;
        while (w.nextEnd <= em && frames < 512) {
            const std::int64_t refEnd = ctx.mapIndex(cfg_.measurement, w.nextEnd, cfg_.reference) - d;
            if (refEnd > hr->end()) break;  // reference (other device) not there yet
            const std::int64_t mStart = w.nextEnd - n;
            w.nextEnd += static_cast<std::int64_t>(w.hop);
            if (!hm->read(mStart, w.fftSize, meas_.data()) || !hr->read(refEnd - n, w.fftSize, ref_.data())) continue;
            w.acc.addFrame(ref_.data(), meas_.data());
            ++frames;
            any = true;
            if (wi == 0) {
                double sr = 0.0, sm = 0.0;
                for (std::size_t i = 0; i < w.fftSize; ++i) {
                    sr += static_cast<double>(ref_[i]) * ref_[i];
                    sm += static_cast<double>(meas_[i]) * meas_[i];
                }
                const double a = 0.3;
                refPower_ += a * (sr / static_cast<double>(n) - refPower_);
                measPower_ += a * (sm / static_cast<double>(n) - measPower_);
            }
        }
    }
    const double now = ctx.timeSeconds();
    if (any && (lastPublish_ < 0.0 || now - lastPublish_ >= 1.0 / 25.0)) {
        lastPublish_ = now;
        publish(ctx);
    }
}

void TransferEngine::publish(const ProcessContext&) {
    auto r = std::make_shared<TransferResult>();
    r->sampleRate = fs_;
    r->delayMs = cfg_.delayMs;
    dsp::TransferSpectra& s = r->spectra;
    for (const auto& w : windows_) {
        const std::size_t lo = std::max<std::size_t>(w.kLo, static_cast<std::size_t>(std::ceil(cfg_.minFrequency * static_cast<double>(w.fftSize) / fs_)));
        w.acc.appendSpectra(std::max<std::size_t>(lo, 1), w.kHi, fs_, s);
    }
    r->frames = s.frames;
    const double frac = cfg_.delayMs / 1000.0 - std::floor(cfg_.delayMs * fs_ / 1000.0) / fs_;
    dsp::TransferCurves c;
    dsp::deriveTransfer(s, {cfg_.smoothingFraction, frac, cfg_.invertPolarity}, c);
    r->freq = c.freq;
    r->magnitudeDb.assign(c.magnitudeDb.begin(), c.magnitudeDb.end());
    r->phaseDeg.assign(c.phaseDeg.begin(), c.phaseDeg.end());
    r->coherence.assign(c.coherence.begin(), c.coherence.end());
    r->groupDelayMs.assign(c.groupDelayMs.begin(), c.groupDelayMs.end());
    r->h.reserve(c.h.size());
    for (const auto& v : c.h) r->h.emplace_back(static_cast<float>(v.real()), static_cast<float>(v.imag()));
    // Live impulse response from the longest window
    const Window& lw = *std::max_element(windows_.begin(), windows_.end(), [](const Window& a, const Window& b) { return a.fftSize < b.fftSize; });
    dsp::TransferSpectra full;
    lw.acc.appendSpectra(0, lw.fftSize / 2 + 1, fs_, full);
    const auto ir = dsp::impulseFromSpectra(full.gxy, full.gxx, lw.fftSize, fs_, frac, cfg_.invertPolarity);
    r->ir.assign(ir.begin(), ir.end());
    r->irTimeMs.resize(ir.size());
    const double half = static_cast<double>(lw.fftSize / 2);
    for (std::size_t i = 0; i < ir.size(); ++i) r->irTimeMs[i] = static_cast<float>((static_cast<double>(i) - half) * 1000.0 / fs_);
    r->referenceDbfs = dsp::meanSquareToDbfs(refPower_);
    r->measurementDbfs = dsp::meanSquareToDbfs(measPower_);
    slot_.publish(std::move(r));
}

void TransferEngine::runDelayFinder(const ProcessContext& ctx) {
    // Collect a finished asynchronous estimate.
    if (delayFuture_.valid() && delayFuture_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const dsp::DelayEstimate est = delayFuture_.get();
        bool apply = false;
        bool stillTracking = false;
        {
            std::lock_guard lock(delayMutex_);
            delay_.searching = false;
            delay_.last = est;
            delay_.history.push_back({ctx.timeSeconds(), est});
            if (delay_.history.size() > 200) delay_.history.erase(delay_.history.begin());
            apply = est.valid && est.confidence >= 0.5 && cfg_.applyFoundDelay;
            // Stable when the last `stableCount` confident estimates agree within the tolerance.
            int agree = 0;
            double lo = 1e300, hi = -1e300;
            for (auto it = delay_.history.rbegin(); it != delay_.history.rend() && agree < cfg_.stableCount; ++it) {
                if (!it->estimate.valid || it->estimate.confidence < 0.5) break;
                lo = std::min(lo, it->estimate.delaySeconds);
                hi = std::max(hi, it->estimate.delaySeconds);
                ++agree;
            }
            delay_.stable = agree >= cfg_.stableCount && (hi - lo) * 1000.0 <= cfg_.stableToleranceMs;
            if (delay_.stable && delay_.tracking && cfg_.stopTrackingWhenStable) delay_.tracking = false;
            stillTracking = delay_.tracking;
        }
        std::lock_guard lock(cfgMutex_);
        if (pending_.trackDelay != stillTracking) {
            pending_.trackDelay = stillTracking;
            dirty_ = true;
        }
        if (apply && std::abs(pending_.delayMs - est.delaySeconds * 1000.0) > 1e-6) {
            pending_.delayMs = est.delaySeconds * 1000.0;
            dirty_ = true;
        }
    }
    bool tracking;
    {
        std::lock_guard lock(delayMutex_);
        tracking = delay_.tracking;
    }
    const double now = ctx.timeSeconds();
    const bool requested = findRequested_.exchange(false);
    const bool due = requested || (tracking && (lastTrack_ < 0.0 || now - lastTrack_ >= cfg_.trackIntervalSeconds));
    if (!due || delayFuture_.valid()) {
        if (requested) findRequested_.store(true);  // keep a manual request until it can run
        return;
    }
    const ChannelHistory* hr = ctx.history(cfg_.reference);
    const ChannelHistory* hm = ctx.history(cfg_.measurement);
    if (!hr || !hm || fs_ <= 0.0) {
        if (requested) findRequested_.store(true);
        return;
    }
    const double search = std::max(0.01, cfg_.delaySearchMs / 1000.0);
    const std::int64_t mEnd = hm->end();
    const std::int64_t rEnd = std::min(ctx.mapIndex(cfg_.measurement, mEnd, cfg_.reference), hr->end());
    const std::int64_t mapped = ctx.mapIndex(cfg_.reference, rEnd, cfg_.measurement);  // measurement index aligned with rEnd
    // Use as much aligned history as available (power of two), up to 3x the search range; wait for at least
    // 2^15 samples (~0.7 s at 48 kHz).
    const std::int64_t avail = std::min(mapped - hm->begin(), rEnd - hr->begin());
    std::size_t len = std::min<std::size_t>(dsp::nextPowerOfTwo(static_cast<std::size_t>(std::max(65536.0, 3.0 * search * fs_))),
                                            hm->capacity() / 2);
    while (len > 32768 && static_cast<std::int64_t>(len) > avail) len /= 2;
    std::vector<float> r(len), m(len);
    if (static_cast<std::int64_t>(len) > avail || !hm->read(mapped - static_cast<std::int64_t>(len), len, m.data()) ||
        !hr->read(rEnd - static_cast<std::int64_t>(len), len, r.data())) {
        if (requested) findRequested_.store(true);  // not enough history yet: retry on the next cycle
        return;
    }
    lastTrack_ = now;
    {
        std::lock_guard lock(delayMutex_);
        delay_.searching = true;
    }
    dsp::DelayFinderConfig dc{cfg_.delayFinderLowHz, cfg_.delayFinderHighHz, search};
    const double fs = fs_;
    delayFuture_ = std::async(std::launch::async, [r = std::move(r), m = std::move(m), fs, dc] {
        return dsp::findDelay(std::span<const float>(r), std::span<const float>(m), fs, dc);
    });
}

}  // namespace aether::engine
