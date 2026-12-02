// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/engine/engines.hpp"

#include <algorithm>
#include <cmath>

namespace aether::engine {

SplEngine::SplEngine(int id, std::string name, SplMeterConfig cfg)
    : MeasurementEngine(EngineKind::Spl, id, std::move(name)), pending_(std::move(cfg)) {}

SplMeterConfig SplEngine::config() const {
    std::lock_guard lock(cfgMutex_);
    return pending_;
}

void SplEngine::setConfig(const SplMeterConfig& cfg) {
    std::lock_guard lock(cfgMutex_);
    pending_ = cfg;
    dirty_ = true;
}

void SplEngine::setIntervalHandler(std::function<void(const SplIntervalRecord&)> h) {
    std::lock_guard lock(cfgMutex_);
    handler_ = std::move(h);
}

void SplEngine::process(const ProcessContext& ctx) {
    const double fs = ctx.sampleRate();
    if (fs <= 0.0) return;
    const ChannelInfo* info = nullptr;
    bool reconfigure = false;
    std::function<void(const SplIntervalRecord&)> handler;
    {
        std::lock_guard lock(cfgMutex_);
        if (dirty_) {
            cfg_ = pending_;
            dirty_ = false;
            reconfigure = true;
        }
        handler = handler_;
    }
    info = ctx.info(cfg_.channel);
    // Calibrated levels only with a valid calibration; location compensation only applies to calibrated SPL.
    const bool cal = info && info->calibration.valid;
    const double offset = cal ? info->calibration.offsetDb + cfg_.compensationDb : 0.0;
    if (cal != calibrated_ || offset != appliedOffset_ || fs != fs_) reconfigure = true;
    if (takeReset()) reconfigure = true;
    if (reconfigure) {
        fs_ = fs;
        calibrated_ = cal;
        appliedOffset_ = offset;
        dsp::SplConfig c;
        c.sampleRate = fs;
        c.calibrationOffsetDb = offset;
        c.leqWindowSeconds = cfg_.leqWindowSeconds;
        c.octaveBands = cfg_.octaveBands;
        meter_.configure(c);
        next_ = -1;
        intervalStart_ = ctx.timeSeconds();
        samplesInInterval_ = 0;
        buf_.assign(8192, 0.0f);
    }
    if (!active()) return;
    const ChannelHistory* h = ctx.history(cfg_.channel);
    if (!h) return;
    const double now = ctx.timeSeconds();
    const std::int64_t end = h->end();
    if (next_ < 0 || end - next_ > static_cast<std::int64_t>(h->capacity() / 2)) next_ = end;
    const auto intervalSamples = static_cast<std::int64_t>(std::llround(std::max(0.0, cfg_.logIntervalSeconds) * fs));
    auto makeRecord = [&](SplIntervalRecord::Kind kind, double t) {
        SplIntervalRecord rec;
        rec.kind = kind;
        rec.engineId = id();
        rec.channel = cfg_.channel;
        rec.endTimeSeconds = t;
        rec.calibrated = calibrated_;
        rec.compensationDb = calibrated_ ? cfg_.compensationDb : 0.0;
        return rec;
    };
    if (next_ < end) {
        if (inGap_) {
            // Audio is back after a gap: record it; the next interval starts fresh with the new audio.
            inGap_ = false;
            auto rec = makeRecord(SplIntervalRecord::Kind::GapEnd, now);
            rec.gapSeconds = now - gapStart_;
            if (handler) handler(rec);
        }
        lastSampleTime_ = now;
    } else if (lastSampleTime_ >= 0.0 && !inGap_ && now - lastSampleTime_ > 1.0) {
        // No audio for a second (device lost or stalled): close the running interval as partial and mark the
        // start of the gap, so a log never folds missing time into an interval.
        inGap_ = true;
        gapStart_ = lastSampleTime_;
        if (intervalSamples > 0 && samplesInInterval_ > 0) {
            auto rec = makeRecord(SplIntervalRecord::Kind::Interval, lastSampleTime_);
            rec.partial = true;
            rec.interval = meter_.takeInterval();
            rec.octaveCenters = meter_.levels().octaveCenters;
            samplesInInterval_ = 0;
            if (handler) handler(rec);
        }
        if (handler) handler(makeRecord(SplIntervalRecord::Kind::GapStart, lastSampleTime_));
    }
    while (next_ < end) {
        std::int64_t n = std::min<std::int64_t>(end - next_, static_cast<std::int64_t>(buf_.size()));
        if (intervalSamples > 0) n = std::min(n, intervalSamples - samplesInInterval_);
        if (!h->read(next_, static_cast<std::size_t>(n), buf_.data())) {
            next_ = end;
            break;
        }
        meter_.process(buf_.data(), static_cast<std::size_t>(n));
        next_ += n;
        samplesInInterval_ += n;
        if (intervalSamples > 0 && samplesInInterval_ >= intervalSamples) {
            auto rec = makeRecord(SplIntervalRecord::Kind::Interval, now);
            rec.interval = meter_.takeInterval();
            rec.octaveCenters = meter_.levels().octaveCenters;
            samplesInInterval_ = 0;
            if (handler) handler(rec);
        }
    }
    if (lastPublish_ < 0.0 || now - lastPublish_ >= 0.05) {
        lastPublish_ = now;
        auto r = std::make_shared<SplReadings>();
        r->channel = cfg_.channel;
        r->calibrated = calibrated_;
        r->calibrationOffsetDb = calibrated_ ? info->calibration.offsetDb : 0.0;
        r->compensationDb = calibrated_ ? cfg_.compensationDb : 0.0;
        r->levels = meter_.levels();
        r->dataAgeSeconds = lastSampleTime_ < 0.0 ? 0.0 : now - lastSampleTime_;
        r->stale = lastSampleTime_ < 0.0 || r->dataAgeSeconds > 0.5;
        r->inputConnected = info ? info->connected : false;
        slot_.publish(std::move(r));
    }
}

// ------------------------------------------------------------------------------------------------
LiveAverageEngine::LiveAverageEngine(int id, std::string name, LiveAverageConfig cfg)
    : MeasurementEngine(EngineKind::LiveAverage, id, std::move(name)), cfg_(std::move(cfg)) {}

void LiveAverageEngine::setConfig(LiveAverageConfig cfg) {
    std::lock_guard lock(mutex_);
    cfg_ = std::move(cfg);
    seen_.clear();
}

LiveAverageConfig LiveAverageEngine::config() const {
    std::lock_guard lock(mutex_);
    return cfg_;
}

void LiveAverageEngine::process(const ProcessContext&) {
    if (!active()) return;
    std::vector<std::shared_ptr<const TransferResult>> inputs;
    dsp::TraceAverageType type;
    bool changed = false;
    {
        std::lock_guard lock(mutex_);
        type = cfg_.type;
        if (seen_.size() != cfg_.sources.size()) {
            seen_.assign(cfg_.sources.size(), 0);
            changed = true;
        }
        for (std::size_t i = 0; i < cfg_.sources.size(); ++i) {
            const auto& src = cfg_.sources[i];
            if (!src) continue;
            const auto seq = src->resultSequence();
            if (seq != seen_[i]) {
                seen_[i] = seq;
                changed = true;
            }
            if (auto r = src->result()) inputs.push_back(std::move(r));
        }
    }
    if (!changed || inputs.empty()) return;
    slot_.publish(std::make_shared<TransferResult>(averageTransferResults(inputs, type)));
}

TransferResult averageTransferResults(const std::vector<std::shared_ptr<const TransferResult>>& in, dsp::TraceAverageType type) {
    TransferResult out;
    if (in.empty() || !in.front()) return out;
    const auto& ref = *in.front();
    out.sampleRate = ref.sampleRate;
    out.freq = ref.freq;
    out.delayMs = ref.delayMs;
    // An average is only as live as its inputs.
    out.publishedSeconds = ref.publishedSeconds;
    out.lastFrameSeconds = ref.lastFrameSeconds;
    for (const auto& r : in) {
        if (!r) continue;
        out.referenceLost = out.referenceLost || r->referenceLost;
        out.measurementLost = out.measurementLost || r->measurementLost;
        out.stale = out.stale || r->stale;
        out.crossClock = out.crossClock || r->crossClock;
        out.lastFrameSeconds = std::min(out.lastFrameSeconds, r->lastFrameSeconds);
        out.publishedSeconds = std::max(out.publishedSeconds, r->publishedSeconds);
    }
    const std::size_t n = ref.freq.size();
    out.magnitudeDb.resize(n);
    out.phaseDeg.resize(n);
    out.coherence.resize(n);
    std::vector<dsp::Complex> avg(n);
    std::vector<dsp::ResponsePoint> pts;
    // Value of input `r` at frequency f: exact grid match or log-frequency interpolation.
    auto sample = [](const TransferResult& r, double f, std::size_t hint) -> dsp::ResponsePoint {
        dsp::ResponsePoint p;
        if (r.freq.empty() || r.h.empty()) return p;
        std::size_t i = hint < r.freq.size() && r.freq[hint] == f ? hint
                                                                   : static_cast<std::size_t>(std::lower_bound(r.freq.begin(), r.freq.end(), f) - r.freq.begin());
        dsp::Complex h;
        double coh;
        if (i < r.freq.size() && r.freq[i] == f) {
            h = {r.h[i].real(), r.h[i].imag()};
            coh = r.coherence[i];
        } else if (i == 0 || i >= r.freq.size()) {
            const std::size_t j = i == 0 ? 0 : r.freq.size() - 1;
            h = {r.h[j].real(), r.h[j].imag()};
            coh = r.coherence[j];
        } else {
            const double t = std::log(f / r.freq[i - 1]) / std::log(r.freq[i] / r.freq[i - 1]);
            const dsp::Complex a(r.h[i - 1].real(), r.h[i - 1].imag()), b(r.h[i].real(), r.h[i].imag());
            h = a + (b - a) * t;
            coh = r.coherence[i - 1] + (r.coherence[i] - r.coherence[i - 1]) * t;
        }
        p.magnitude = std::abs(h);
        p.phase = std::arg(h);
        p.coherence = coh;
        return p;
    };
    for (std::size_t i = 0; i < n; ++i) {
        pts.clear();
        for (const auto& r : in)
            if (r) pts.push_back(sample(*r, ref.freq[i], i));
        const auto a = dsp::averageResponses(pts, type);
        avg[i] = std::polar(a.magnitude, a.phase);
        out.magnitudeDb[i] = static_cast<float>(dsp::amplitudeToDb(a.magnitude));
        out.phaseDeg[i] = static_cast<float>(dsp::radToDeg(a.phase));
        out.coherence[i] = static_cast<float>(a.coherence);
    }
    const auto gd = dsp::groupDelay(out.freq, avg);
    out.groupDelayMs.resize(n);
    out.h.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        out.groupDelayMs[i] = static_cast<float>(gd[i] * 1000.0);
        out.h[i] = {static_cast<float>(avg[i].real()), static_cast<float>(avg[i].imag())};
    }
    std::size_t frames = 0;
    for (const auto& r : in)
        if (r) frames = frames == 0 ? r->frames : std::min(frames, r->frames);
    out.frames = frames;
    return out;
}

}  // namespace aether::engine
