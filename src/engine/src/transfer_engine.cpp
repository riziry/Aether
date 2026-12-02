// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/engine/engines.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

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
            if (pending_.reference != cfg_.reference || pending_.measurement != cfg_.measurement) {
                driftPoints_.clear();
                driftValid_ = false;
                delaySetIndex_ = -1;
                stableValues_.clear();
            }
            if (pendingAnchor_ >= 0) {
                // A found delay was applied: it is the full delay at its block centre, so drift restarts there.
                delaySetIndex_ = pendingAnchor_;
                driftAnchorIndex_ = pendingAnchor_;
                driftAnchorOffset_ = 0.0;
                pendingAnchor_ = -1;
            }
            structural_ = false;
            cfg_ = pending_;
            dirty_ = false;
        }
    }
    if (rebuildNeeded || fs != fs_ || windows_.empty()) rebuild(fs);
    const bool driftReset = std::exchange(resetForDrift_, false);
    if (takeReset() || driftReset) {
        for (auto& w : windows_) w.acc.reset();
        hasData_ = false;
    }
    crossClock_ = !ctx.sameClock(cfg_.reference, cfg_.measurement);
    if (!crossClock_ && (driftValid_ || !driftPoints_.empty())) {
        driftPoints_.clear();
        driftValid_ = false;
    }

    runDelayFinder(ctx);
    if (!active()) return;

    const ChannelHistory* hr = ctx.history(cfg_.reference);
    const ChannelHistory* hm = ctx.history(cfg_.measurement);
    if (!hr || !hm) return;

    const double now = ctx.timeSeconds();
    const double delaySamples = cfg_.delayMs * fs / 1000.0;
    const auto d = static_cast<std::int64_t>(std::floor(delaySamples));
    const bool gate = cfg_.signalGateDbfs > -299.0;
    // Mean-square threshold for an RMS level in dBFS (AES17: a full-scale sine is 0 dBFS).
    const double gateMs = gate ? std::pow(10.0, (cfg_.signalGateDbfs - 3.0103) / 10.0) : 0.0;
    const bool drift = crossClock_ && cfg_.compensateDrift && driftValid_;
    const std::int64_t em = hm->end();
    bool any = false;
    for (std::size_t wi = 0; wi < windows_.size(); ++wi) {
        Window& w = windows_[wi];
        const auto n = static_cast<std::int64_t>(w.fftSize);
        if (w.nextEnd < 0 || em - w.nextEnd > static_cast<std::int64_t>(hm->capacity() / 2) || w.nextEnd - em > n)
            w.nextEnd = alignDown(em, w.hop);
        int frames = 0;
        while (w.nextEnd <= em && frames < 512) {
            // Drift compensation: extra reference delay accumulated since the drift base (integer + fraction).
            double extra = drift ? driftSamplesAt(w.nextEnd - n / 2) : 0.0;
            const auto extraInt = static_cast<std::int64_t>(std::floor(extra));
            extra -= static_cast<double>(extraInt);
            const std::int64_t refEnd = ctx.mapIndex(cfg_.measurement, w.nextEnd, cfg_.reference) - d - extraInt;
            if (refEnd > hr->end()) break;  // reference (other device) not there yet
            const std::int64_t mStart = w.nextEnd - n;
            w.nextEnd += static_cast<std::int64_t>(w.hop);
            if (!hm->read(mStart, w.fftSize, meas_.data()) || !hr->read(refEnd - n, w.fftSize, ref_.data())) continue;
            ++frames;
            // Levels per quarter frame: a frame is gated if any quarter is below the gate, so frames that
            // straddle a dropout (signal then silence, or the reverse) never reach the average either.
            double sr = 0.0, sm = 0.0, rMin = 1e300, mMin = 1e300;
            const std::size_t q = w.fftSize / 4;
            for (std::size_t part = 0; part < 4; ++part) {
                double a = 0.0, b = 0.0;
                for (std::size_t i = part * q; i < (part + 1) * q; ++i) {
                    a += static_cast<double>(ref_[i]) * ref_[i];
                    b += static_cast<double>(meas_[i]) * meas_[i];
                }
                sr += a;
                sm += b;
                rMin = std::min(rMin, a / static_cast<double>(q));
                mMin = std::min(mMin, b / static_cast<double>(q));
            }
            sr /= static_cast<double>(n);
            sm /= static_cast<double>(n);
            lastFrameSeen_ = now;
            const bool refOk = !gate || rMin >= gateMs;
            const bool measOk = !gate || mMin >= gateMs;
            if (refOk) lastRefOk_ = now;
            if (measOk) lastMeasOk_ = now;
            if (wi == 0) {
                const double a = 0.3;
                refPower_ += a * (sr - refPower_);
                measPower_ += a * (sm - measPower_);
            }
            if (!refOk || !measOk) continue;  // gated: keep the average as it is
            w.acc.addFrame(ref_.data(), meas_.data(), extra);
            any = true;
            hasData_ = true;
            lastAccepted_ = now;
        }
    }
    // Publish at up to 25 Hz while data flows, and twice a second otherwise so that a lost reference or a
    // stalled device shows up in the result flags. Before any frame passed the gate (e.g. generator still off)
    // a curve-less result carries the flags, so the UI can say "waiting for signal" instead of "no data".
    if ((hasData_ || lastFrameSeen_ >= 0.0) && (lastPublish_ < 0.0 || (any && now - lastPublish_ >= 1.0 / 25.0) || now - lastPublish_ >= 0.5)) {
        lastPublish_ = now;
        publish(ctx);
    }
}

double TransferEngine::driftSamplesAt(std::int64_t measIndex) const {
    if (!driftValid_) return 0.0;
    return driftAnchorOffset_ + driftSlope_ * static_cast<double>(measIndex - driftAnchorIndex_);
}

void TransferEngine::updateDrift() {
    // Least-squares line through the recent raw delay estimates: slope = clock drift. Needs at least four
    // estimates over six seconds; one outlier pass (> 0.25 ms from the first fit) for robustness.
    while (driftPoints_.size() > 60) driftPoints_.pop_front();
    if (driftPoints_.size() < 4 || fs_ <= 0.0) return;
    const double span = static_cast<double>(driftPoints_.back().index - driftPoints_.front().index) / fs_;
    if (span < 6.0) return;
    auto fit = [&](bool first, double slope0, double icept0, double& slope, double& icept) {
        const auto x0 = driftPoints_.front().index;
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        int n = 0;
        for (const auto& p : driftPoints_) {
            const double x = static_cast<double>(p.index - x0);
            if (!first && std::abs(p.delaySamples - (icept0 + slope0 * x)) > 0.25e-3 * fs_) continue;
            sx += x;
            sy += p.delaySamples;
            sxx += x * x;
            sxy += x * p.delaySamples;
            ++n;
        }
        const double nn = static_cast<double>(n);
        const double den = nn * sxx - sx * sx;
        if (n < 4 || den <= 0.0) return false;
        slope = (nn * sxy - sx * sy) / den;
        icept = (sy - slope * sx) / nn;
        return true;
    };
    double s1 = 0, i1 = 0, s2 = 0, i2 = 0;
    if (!fit(true, 0, 0, s1, i1) || !fit(false, s1, i1, s2, i2)) return;
    const std::int64_t at = driftPoints_.back().index;
    if (driftValid_) {
        // Keep the accumulated offset continuous while the slope estimate improves.
        driftAnchorOffset_ = driftSamplesAt(at);
        driftAnchorIndex_ = at;
    } else {
        // Drift counts from where the current delay setting was measured (or from now if it never was).
        driftAnchorIndex_ = delaySetIndex_ >= 0 ? delaySetIndex_ : at;
        driftAnchorOffset_ = 0.0;
        resetForDrift_ = true;  // frames averaged so far were smeared by the uncompensated drift
    }
    driftSlope_ = s2;
    driftValid_ = true;
}

void TransferEngine::publish(const ProcessContext& ctx) {
    auto r = std::make_shared<TransferResult>();
    const double now = ctx.timeSeconds();
    r->sampleRate = fs_;
    r->delayMs = cfg_.delayMs;
    auto setFlags = [&] {
        r->referenceDbfs = dsp::meanSquareToDbfs(refPower_);
        r->measurementDbfs = dsp::meanSquareToDbfs(measPower_);
        r->publishedSeconds = now;
        r->lastFrameSeconds = lastAccepted_;
        r->stale = lastFrameSeen_ < 0.0 || now - lastFrameSeen_ > 1.0;
        r->referenceLost = !r->stale && lastFrameSeen_ - lastRefOk_ > 0.3;
        r->measurementLost = !r->stale && lastFrameSeen_ - lastMeasOk_ > 0.3;
        r->crossClock = crossClock_;
    };
    if (!hasData_) {  // nothing has passed the signal gate yet: flags only, no curves
        setFlags();
        slot_.publish(std::move(r));
        return;
    }
    dsp::TransferSpectra& s = r->spectra;
    std::size_t points = 0;
    for (const auto& w : windows_) points += w.kHi > w.kLo ? w.kHi - w.kLo : 0;
    for (auto* v : {&s.freq, &s.cellLo, &s.cellHi, &s.gxx, &s.gyy}) v->reserve(points);
    s.gxy.reserve(points);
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
    // Live impulse response from the longest window: a 32K inverse FFT, so refreshed at most 5 times a second.
    if (irCache_.empty() || lastIr_ < 0.0 || now - lastIr_ >= 0.2) {
        lastIr_ = now;
        const Window& lw = *std::max_element(windows_.begin(), windows_.end(), [](const Window& a, const Window& b) { return a.fftSize < b.fftSize; });
        const std::size_t nb = lw.fftSize / 2 + 1;
        dsp::TransferSpectra full;
        for (auto* v : {&full.freq, &full.cellLo, &full.cellHi, &full.gxx, &full.gyy}) v->reserve(nb);
        full.gxy.reserve(nb);
        lw.acc.appendSpectra(0, nb, fs_, full);
        const auto ir = dsp::impulseFromSpectra(full.gxy, full.gxx, lw.fftSize, fs_, frac, cfg_.invertPolarity);
        irCache_.assign(ir.begin(), ir.end());
        irTimeCache_.resize(ir.size());
        const double half = static_cast<double>(lw.fftSize / 2);
        for (std::size_t i = 0; i < ir.size(); ++i) irTimeCache_[i] = static_cast<float>((static_cast<double>(i) - half) * 1000.0 / fs_);
    }
    r->ir = irCache_;
    r->irTimeMs = irTimeCache_;
    // Signal integrity: a channel counts as lost after 0.3 s below the gate while audio keeps arriving.
    setFlags();
    r->driftValid = crossClock_ && driftValid_;
    r->driftCompensated = r->driftValid && cfg_.compensateDrift;
    // The measurement clock running fast makes the delay grow: ppm = slope * 1e6.
    r->driftPpm = r->driftValid ? driftSlope_ * 1e6 : 0.0;
    if (r->driftCompensated) {
        const auto* hm = ctx.history(cfg_.measurement);
        if (hm) r->driftOffsetMs = driftSamplesAt(hm->end()) * 1000.0 / fs_;
    }
    slot_.publish(std::move(r));
}

void TransferEngine::runDelayFinder(const ProcessContext& ctx) {
    const double now = ctx.timeSeconds();
    // Collect a finished asynchronous estimate.
    if (delayFuture_.valid() && delayFuture_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const dsp::DelayEstimate est = delayFuture_.get();
        const bool confident = est.valid && est.confidence >= 0.5;
        // Cross-clock: every confident estimate is a point on the drift line. A jump of more than 1 ms off the
        // line (a device reconnected and was re-anchored, or the path changed) restarts the estimate.
        if (crossClock_ && confident) {
            if (driftValid_ && !driftPoints_.empty()) {
                const auto& last = driftPoints_.back();
                const double expected = last.delaySamples + driftSlope_ * static_cast<double>(pendingCentre_ - last.index);
                if (std::abs(est.delaySamples - expected) > 1e-3 * fs_) {
                    driftPoints_.clear();
                    driftValid_ = false;
                }
            }
            driftPoints_.push_back({pendingCentre_, est.delaySamples});
            updateDrift();
        }
        // Compare with what is applied: the delay setting plus the drift accumulated at the block centre.
        const double appliedSamples = cfg_.delayMs * fs_ / 1000.0 + (crossClock_ && cfg_.compensateDrift ? driftSamplesAt(pendingCentre_) : 0.0);
        const double residual = est.delaySamples - appliedSamples;
        bool apply = false;
        bool stillTracking = false;
        {
            std::lock_guard lock(delayMutex_);
            delay_.searching = false;
            delay_.last = est;
            delay_.history.push_back({now, est});
            if (delay_.history.size() > 200) delay_.history.erase(delay_.history.begin());
            if (pendingApply_) {
                // Stable when the last `stableCount` confident estimates agree within the tolerance (after drift
                // compensation: their residuals agree).
                if (confident) {
                    stableValues_.push_back(crossClock_ && driftValid_ && cfg_.compensateDrift ? residual : est.delaySamples);
                    while (static_cast<int>(stableValues_.size()) > std::max(1, cfg_.stableCount)) stableValues_.pop_front();
                } else {
                    stableValues_.clear();
                }
                const auto [lo, hi] = stableValues_.empty() ? std::pair{0.0, 0.0}
                                                             : std::pair{*std::min_element(stableValues_.begin(), stableValues_.end()),
                                                                         *std::max_element(stableValues_.begin(), stableValues_.end())};
                delay_.stable = static_cast<int>(stableValues_.size()) >= cfg_.stableCount && (hi - lo) * 1000.0 / fs_ <= cfg_.stableToleranceMs;
                if (delay_.stable && delay_.tracking && cfg_.stopTrackingWhenStable) delay_.tracking = false;
                // A manual request always applies; tracking applies when the residual is meaningful.
                apply = confident && cfg_.applyFoundDelay && (pendingManual_ || std::abs(residual) * 1000.0 / fs_ > cfg_.stableToleranceMs / 2.0);
            }
            stillTracking = delay_.tracking;
        }
        std::lock_guard lock(cfgMutex_);
        if (pending_.trackDelay != stillTracking) {
            pending_.trackDelay = stillTracking;
            dirty_ = true;
        }
        if (apply) {
            pending_.delayMs = est.delaySeconds * 1000.0;
            pendingAnchor_ = pendingCentre_;
            dirty_ = true;
        }
    }
    bool tracking;
    {
        std::lock_guard lock(delayMutex_);
        tracking = delay_.tracking;
    }
    const bool requested = findRequested_.exchange(false);
    const bool trackDue = tracking && (lastTrack_ < 0.0 || now - lastTrack_ >= cfg_.trackIntervalSeconds);
    const bool probeDue = crossClock_ && cfg_.compensateDrift && (lastProbe_ < 0.0 || now - lastProbe_ >= cfg_.driftProbeSeconds);
    if (!(requested || trackDue || probeDue) || delayFuture_.valid()) {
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
    // 2^15 samples (~0.7 s at 48 kHz). Across clocks the block is kept short (the delay moves during it).
    const std::int64_t avail = std::min(mapped - hm->begin(), rEnd - hr->begin());
    // Repeated searches (tracking, drift probes) use a shorter block: the delay is already roughly known and the
    // 2^19-point search per engine per second was the main cost of tracking (field audit round 2, backlog #12).
    const bool shortBlock = crossClock_ || (trackDue && !requested);
    const double span = shortBlock ? std::max(65536.0, 1.25 * search * fs_) : std::max(65536.0, 3.0 * search * fs_);
    std::size_t len = std::min<std::size_t>(dsp::nextPowerOfTwo(static_cast<std::size_t>(span)), hm->capacity() / 2);
    while (len > 32768 && static_cast<std::int64_t>(len) > avail) len /= 2;
    std::vector<float> r(len), m(len);
    if (static_cast<std::int64_t>(len) > avail || !hm->read(mapped - static_cast<std::int64_t>(len), len, m.data()) ||
        !hr->read(rEnd - static_cast<std::int64_t>(len), len, r.data())) {
        if (requested) findRequested_.store(true);  // not enough history yet: retry on the next cycle
        return;
    }
    if (requested || trackDue) lastTrack_ = now;
    if (probeDue || crossClock_) lastProbe_ = now;
    pendingCentre_ = mapped - static_cast<std::int64_t>(len / 2);
    pendingApply_ = requested || trackDue;
    pendingManual_ = requested;
    {
        std::lock_guard lock(delayMutex_);
        delay_.searching = requested || trackDue;
    }
    dsp::DelayFinderConfig dc{cfg_.delayFinderLowHz, cfg_.delayFinderHighHz, search};
    const double fs = fs_;
    delayFuture_ = std::async(std::launch::async, [r = std::move(r), m = std::move(m), fs, dc] {
        return dsp::findDelay(std::span<const float>(r), std::span<const float>(m), fs, dc);
    });
}

}  // namespace aether::engine
