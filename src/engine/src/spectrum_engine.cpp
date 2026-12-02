// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/octave.hpp"
#include "aether/engine/engines.hpp"

#include <algorithm>
#include <cmath>

namespace aether::engine {

std::string_view engineKindName(EngineKind k) {
    switch (k) {
        case EngineKind::Spectrum: return "Spectrum";
        case EngineKind::Transfer: return "Transfer function";
        case EngineKind::Spl: return "SPL";
        case EngineKind::LiveAverage: return "Live average";
    }
    return "Engine";
}

MeasurementEngine::MeasurementEngine(EngineKind kind, int id, std::string name) : kind_(kind), id_(id), name_(std::move(name)) {}

std::string MeasurementEngine::name() const {
    std::lock_guard lock(nameMutex_);
    return name_;
}

void MeasurementEngine::setName(std::string n) {
    std::lock_guard lock(nameMutex_);
    name_ = std::move(n);
}

namespace {
std::int64_t alignDown(std::int64_t v, std::size_t step) {
    const auto s = static_cast<std::int64_t>(step);
    return v >= 0 ? (v / s) * s : -(((-v) + s - 1) / s) * s;
}
}  // namespace

// ------------------------------------------------------------------------------------------------
SpectrumEngine::SpectrumEngine(int id, std::string name, SpectrumConfig cfg)
    : MeasurementEngine(EngineKind::Spectrum, id, std::move(name)), pending_(std::move(cfg)) {}

SpectrumConfig SpectrumEngine::config() const {
    std::lock_guard lock(cfgMutex_);
    return pending_;
}

void SpectrumEngine::setConfig(const SpectrumConfig& cfg) {
    std::lock_guard lock(cfgMutex_);
    pending_ = cfg;
    dirty_ = true;
}

void SpectrumEngine::rebuild(double fs) {
    fs_ = fs;
    const std::size_t n = std::clamp<std::size_t>(dsp::nextPowerOfTwo(cfg_.fftSize), 128, 131072);
    cfg_.fftSize = n;
    spec_ = std::make_unique<dsp::FrameSpectrum>(n, cfg_.window);
    const std::size_t nb = n / 2 + 1;
    hop_ = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(static_cast<double>(n) * (1.0 - std::clamp(cfg_.overlap, 0.0, 0.875)))));
    // A new spectrum at least every 40 ms (25/s) whatever the FFT size. With the overlap alone a 16K FFT at 50 %
    // updates every 171 ms and a 128K FFT every 1.4 s, which reads as lag. Extra frames only add overlap: the
    // window length (frequency resolution) is unchanged, and time constants below are in seconds.
    hop_ = std::min(hop_, std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(fs * kMaxHopSeconds))));
    const double hopSec = static_cast<double>(hop_) / fs;
    std::size_t fifo = cfg_.averageFrames;
    if (cfg_.averaging == dsp::AverageMode::Fifo && cfg_.fifoByTime)
        fifo = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(cfg_.averageSeconds / hopSec)));
    avg_.configure(nb, cfg_.averaging, fifo, dsp::exponentialAlpha(hopSec, cfg_.averageSeconds));
    frame_.assign(nb, 0.0);
    avgOut_.assign(nb, 0.0);
    harmSpec_.reset();
    harmFrame_.clear();
    harmOut_.clear();
    if (cfg_.harmonicAnalysis && cfg_.window != dsp::WindowType::BlackmanHarris) {
        harmSpec_ = std::make_unique<dsp::FrameSpectrum>(n, dsp::WindowType::BlackmanHarris);
        harmAvg_.configure(nb, cfg_.averaging, fifo, dsp::exponentialAlpha(hopSec, cfg_.averageSeconds));
        harmFrame_.assign(nb, 0.0);
        harmOut_.assign(nb, 0.0);
    }
    samples_.assign(n, 0.0f);
    peak_.clear();
    weight_.assign(nb, 1.0);
    weightA_.assign(nb, 0.0);
    weightC_.assign(nb, 0.0);
    const double df = fs / static_cast<double>(n);
    for (std::size_t k = 0; k < nb; ++k) {
        const double f = static_cast<double>(k) * df;
        double db = dsp::weightingDb(cfg_.weighting, f);
        if (cfg_.useCustomWeighting && !cfg_.customWeighting.empty()) db += cfg_.customWeighting.at(std::max(f, 1.0));
        weight_[k] = k == 0 ? 0.0 : dsp::dbToPower(db);
        if (k > 0) {  // broadband LA/LC are computed on every publish: keep the weightings ready
            weightA_[k] = dsp::dbToPower(dsp::weightingDb(dsp::Weighting::A, f));
            weightC_[k] = dsp::dbToPower(dsp::weightingDb(dsp::Weighting::C, f));
        }
    }
    bands_.clear();
    if (cfg_.bandFraction > 0) {
        bands_ = dsp::makeFractionalOctaveBands(cfg_.bandFraction, 10.0, fs / 2.0);
        std::erase_if(bands_, [&](const dsp::Band& b) { return b.upper > fs / 2.0; });
        agg_.configureUniform(bands_, df, nb);
    }
    // spectrograph column layout (log frequency)
    colBins_.clear();
    const double fMin = std::max(cfg_.spectrographMinHz, df);
    const double fMax = fs / 2.0;
    const std::size_t cols = std::clamp<std::size_t>(cfg_.spectrographColumns, 64, 4096);
    for (std::size_t j = 0; j < cols; ++j) {
        const double lo = fMin * std::pow(fMax / fMin, static_cast<double>(j) / static_cast<double>(cols));
        const double hi = fMin * std::pow(fMax / fMin, static_cast<double>(j + 1) / static_cast<double>(cols));
        auto kLo = static_cast<std::size_t>(std::ceil(lo / df));
        auto kHi = static_cast<std::size_t>(std::floor(hi / df));
        if (kHi < kLo) kLo = kHi = static_cast<std::size_t>(std::lround(std::sqrt(lo * hi) / df));
        colBins_.emplace_back(std::clamp<std::size_t>(kLo, 1, nb - 1), std::clamp<std::size_t>(kHi, 1, nb - 1));
    }
    {
        std::lock_guard lock(sgMutex_);
        sgRows_.clear();
        sgFMin_ = fMin;
        sgFMax_ = fMax;
        sgRowSeconds_ = std::max(hopSec, 0.02);
    }
    nextEnd_ = -1;
    lastFrameTime_ = -1.0;
}

void SpectrumEngine::process(const ProcessContext& ctx) {
    bool rebuildNeeded = false;
    {
        std::lock_guard lock(cfgMutex_);
        if (dirty_) {
            cfg_ = pending_;
            dirty_ = false;
            rebuildNeeded = true;
        }
    }
    const double fs = ctx.sampleRate();
    if (fs <= 0.0) return;
    if (rebuildNeeded || fs != fs_ || !spec_) rebuild(fs);
    if (takeReset()) {
        avg_.reset();
        if (harmSpec_) harmAvg_.reset();
        peak_.clear();
    }
    if (clearPeak_.exchange(false)) peak_.clear();
    if (!active()) return;
    const ChannelHistory* h = ctx.history(cfg_.channel);
    if (!h) return;
    const std::size_t n = spec_->size();
    const std::int64_t end = h->end();
    if (nextEnd_ < 0 || end - nextEnd_ > static_cast<std::int64_t>(h->capacity() / 2) || nextEnd_ - end > static_cast<std::int64_t>(n))
        nextEnd_ = alignDown(end, hop_);  // (re)start, or skip ahead after a stall
    const ChannelInfo* info = ctx.info(cfg_.channel);
    const double offset = (info && info->calibration.valid) ? info->calibration.offsetDb : 0.0;
    int done = 0;
    while (nextEnd_ <= end && done < 256) {
        const std::int64_t start = nextEnd_ - static_cast<std::int64_t>(n);
        nextEnd_ += static_cast<std::int64_t>(hop_);
        if (!h->read(start, n, samples_.data())) continue;
        spec_->power(samples_.data(), frame_.data());
        avg_.add(frame_);
        if (harmSpec_) {
            harmSpec_->power(samples_.data(), harmFrame_.data());
            harmAvg_.add(harmFrame_);
        }
        ++done;
        // spectrograph row from the unaveraged frame (time resolution), at most one row per 20 ms
        const double t = static_cast<double>(start + static_cast<std::int64_t>(n)) / fs;
        if (cfg_.spectrograph && (lastFrameTime_ < 0.0 || t - lastFrameTime_ >= 0.02 - 1e-9)) {
            lastFrameTime_ = t;
            std::vector<float> row(colBins_.size());
            const double corr = spec_->sineCorrection();
            for (std::size_t j = 0; j < colBins_.size(); ++j) {
                double m = 0.0;
                for (std::size_t k = colBins_[j].first; k <= colBins_[j].second; ++k) m = std::max(m, frame_[k] * weight_[k]);
                row[j] = static_cast<float>(dsp::meanSquareToDbfs(m * corr) + offset);
            }
            std::lock_guard lock(sgMutex_);
            sgRows_.push_back(std::move(row));
            ++sgCount_;
            sgCalibrated_ = info && info->calibration.valid;
            while (sgRows_.size() > std::max<std::size_t>(cfg_.spectrographHistory, 16)) sgRows_.pop_front();
        }
    }
    // At most 30 spectra a second. A frame that arrives too soon after the last publish is kept pending and goes
    // out on a later pass (the analysis thread runs every few ms) instead of waiting for the next frame.
    if (done > 0) unpublished_ = true;
    const double now = ctx.timeSeconds();
    if (unpublished_ && (lastPublish_ < 0.0 || now - lastPublish_ >= 1.0 / 30.0)) {
        lastPublish_ = now;
        unpublished_ = false;
        publish(ctx);
    }
}

void SpectrumEngine::publish(const ProcessContext& ctx) {
    const ChannelInfo* info = ctx.info(cfg_.channel);
    auto r = std::make_shared<SpectrumResult>();
    r->sampleRate = fs_;
    r->fftSize = spec_->size();
    r->channel = cfg_.channel;
    r->calibrated = info && info->calibration.valid;
    r->offsetDb = r->calibrated ? info->calibration.offsetDb : 0.0;
    r->frames = avg_.frames();
    avg_.average(avgOut_);
    const std::size_t nb = avgOut_.size();
    const double df = fs_ / static_cast<double>(spec_->size());
    const double corr = spec_->sineCorrection();
    r->freq.resize(nb - 1);
    r->lineDb.resize(nb - 1);
    std::vector<double> weighted(nb, 0.0);
    double sz = 0.0, sa = 0.0, sc = 0.0, sw = 0.0;
    for (std::size_t k = 1; k < nb; ++k) {
        const double f = static_cast<double>(k) * df;
        const double p = avgOut_[k];
        weighted[k] = p * weight_[k];
        sz += p;
        sa += p * weightA_[k];
        sc += p * weightC_[k];
        sw += weighted[k];
        r->freq[k - 1] = f;
        r->lineDb[k - 1] = static_cast<float>(dsp::meanSquareToDbfs(weighted[k] * corr) + r->offsetDb);
    }
    r->levelZ = dsp::meanSquareToDbfs(sz) + r->offsetDb;
    r->levelA = dsp::meanSquareToDbfs(sa) + r->offsetDb;
    r->levelC = dsp::meanSquareToDbfs(sc) + r->offsetDb;
    r->levelWeighted = dsp::meanSquareToDbfs(sw) + r->offsetDb;
    if (cfg_.peakHold) {
        const double now = ctx.timeSeconds();
        if (peak_.size() != r->lineDb.size()) {
            peak_.assign(r->lineDb.begin(), r->lineDb.end());
        } else {
            const double decay = cfg_.peakDecayDbPerSecond > 0.0 ? cfg_.peakDecayDbPerSecond * (now - lastPeakUpdate_) : 0.0;
            for (std::size_t i = 0; i < peak_.size(); ++i) peak_[i] = std::max<double>(r->lineDb[i], peak_[i] - decay);
        }
        lastPeakUpdate_ = now;
        r->peakDb.assign(peak_.begin(), peak_.end());
    }
    if (!bands_.empty()) {
        std::vector<double> bp(bands_.size());
        agg_.apply(weighted, bp);
        for (std::size_t b = 0; b < bands_.size(); ++b) {
            r->bandCenters.push_back(bands_[b].nominal);
            r->bandLabels.push_back(dsp::frequencyLabel(bands_[b].nominal));
            r->bandDb.push_back(static_cast<float>(dsp::meanSquareToDbfs(bp[b]) + r->offsetDb));
            r->bandUnderResolved.push_back(agg_.underResolved(b) ? 1 : 0);
        }
    }
    if (cfg_.harmonicAnalysis) {
        if (harmSpec_) {
            harmAvg_.average(harmOut_);
            r->harmonics = dsp::analyzeHarmonics(harmOut_, fs_, dsp::WindowType::BlackmanHarris, cfg_.fundamentalHz);
        } else {
            r->harmonics = dsp::analyzeHarmonics(avgOut_, fs_, cfg_.window, cfg_.fundamentalHz);
        }
    }
    slot_.publish(std::move(r));
}

SpectrographBlock SpectrumEngine::spectrograph(std::uint64_t afterRow, std::size_t maxRows) const {
    std::lock_guard lock(sgMutex_);
    SpectrographBlock b;
    b.fMin = sgFMin_;
    b.fMax = sgFMax_;
    b.rowSeconds = sgRowSeconds_;
    b.calibrated = sgCalibrated_;
    b.columns = sgRows_.empty() ? 0 : sgRows_.front().size();
    const std::uint64_t oldest = sgCount_ - sgRows_.size();
    std::uint64_t first = std::max(afterRow, oldest);
    if (sgCount_ > first && sgCount_ - first > maxRows) first = sgCount_ - maxRows;
    b.firstRow = first;
    for (std::uint64_t r = first; r < sgCount_; ++r) {
        const auto& row = sgRows_[static_cast<std::size_t>(r - oldest)];
        b.data.insert(b.data.end(), row.begin(), row.end());
    }
    return b;
}

std::uint64_t SpectrumEngine::spectrographRowCount() const {
    std::lock_guard lock(sgMutex_);
    return sgCount_;
}

}  // namespace aether::engine
