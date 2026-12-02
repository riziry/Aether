// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/spl.hpp"

#include "aether/dsp/octave.hpp"
#include "aether/dsp/weighting.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace aether::dsp {

void SplMeter::configure(const SplConfig& cfg) {
    if (cfg.sampleRate <= 0.0) throw std::invalid_argument("SplMeter: invalid sample rate");
    cfg_ = cfg;
    cfg_.leqWindowSeconds = std::clamp(cfg.leqWindowSeconds, 1, 86400);
    const double fs = cfg.sampleRate;
    fa_ = makeWeightingFilter(Weighting::A, fs);
    fc_ = makeWeightingFilter(Weighting::C, fs);
    oct_.clear();
    octCenters_.clear();
    if (cfg.octaveBands) {
        for (const Band& b : makeFractionalOctaveBands(1, 31.0, 16500.0)) {
            if (b.upper >= 0.48 * fs) continue;
            oct_.push_back(butterworthBandpass(3, b.lower, b.upper, fs));
            octCenters_.push_back(b.nominal);
        }
    }
    alphaF_ = 1.0 - std::exp(-1.0 / (0.125 * fs));
    alphaS_ = 1.0 - std::exp(-1.0 / (1.0 * fs));
    samplesPerSecond_ = static_cast<std::size_t>(std::llround(fs));
    lnInterval_ = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(cfg.lnIntervalSeconds * fs)));
    stride_ = 3 + oct_.size();
    ringSeconds_ = static_cast<std::size_t>(cfg_.leqWindowSeconds);
    ring_.assign(ringSeconds_ * stride_, 0.0);
    winSum_.assign(stride_, 0.0);
    secOct_.assign(oct_.size(), 0.0);
    ivOct_.assign(oct_.size(), 0.0);
    hist_.assign(kHistBins, 0);
    reset();
}

void SplMeter::reset() {
    fa_.reset();
    fc_.reset();
    for (auto& o : oct_) o.reset();
    primed_ = false;
    af_ = as_ = cf_ = cs_ = zf_ = zs_ = 0.0;
    secCount_ = 0;
    secA_ = secC_ = secZ_ = 0.0;
    std::fill(secOct_.begin(), secOct_.end(), 0.0);
    pkA_ = pkC_ = pkZ_ = prevPkA_ = prevPkC_ = prevPkZ_ = 0.0;
    tpA_.reset();
    tpC_.reset();
    tpZ_.reset();
    std::fill(ring_.begin(), ring_.end(), 0.0);
    std::fill(winSum_.begin(), winSum_.end(), 0.0);
    ringHead_ = ringFilled_ = 0;
    totA_ = totC_ = totZ_ = 0.0;
    totSamples_ = 0;
    lafMax_ = lasMax_ = 0.0;
    lafMin_ = lasMin_ = 1e300;
    pkMaxA_ = pkMaxC_ = pkMaxZ_ = 0.0;
    oshaDose_ = nioshDose_ = 0.0;
    std::fill(hist_.begin(), hist_.end(), 0);
    histCount_ = 0;
    lnCounter_ = 0;
    ivA_ = ivC_ = ivZ_ = 0.0;
    std::fill(ivOct_.begin(), ivOct_.end(), 0.0);
    ivSamples_ = 0;
    ivLafMax_ = ivLasMax_ = 0.0;
    ivLafMin_ = 1e300;
    ivPkA_ = ivPkC_ = ivPkZ_ = 0.0;
}

double SplMeter::levelFromMeanSquare(double ms) const { return meanSquareToDbfs(ms) + cfg_.calibrationOffsetDb; }
double SplMeter::levelFromPeak(double pk) const { return peakToDbfs(pk) + cfg_.calibrationOffsetDb; }

template <class T>
void SplMeter::prime(const T* x, std::size_t n) {
    // Start the exponential averagers from the weighted mean square of the first ~100 ms instead of zero,
    // so the meter does not ramp up from -inf for several time constants after a reset.
    const std::size_t m = std::min(n, samplesPerSecond_ / 10);
    if (m == 0) return;
    BiquadCascade fa = fa_, fc = fc_;
    double sa = 0.0, sc = 0.0, sz = 0.0;
    for (std::size_t i = 0; i < m; ++i) {
        const double z = static_cast<double>(x[i]);
        const double a = fa.process(z), c = fc.process(z);
        sa += a * a;
        sc += c * c;
        sz += z * z;
    }
    const double inv = 1.0 / static_cast<double>(m);
    af_ = as_ = sa * inv;
    cf_ = cs_ = sc * inv;
    zf_ = zs_ = sz * inv;
    primed_ = true;
}

void SplMeter::process(const float* x, std::size_t n) {
    if (!primed_) prime(x, n);
    for (std::size_t i = 0; i < n; ++i) sample(static_cast<double>(x[i]));
}
void SplMeter::process(const double* x, std::size_t n) {
    if (!primed_) prime(x, n);
    for (std::size_t i = 0; i < n; ++i) sample(x[i]);
}

void SplMeter::sample(double z) {
    const double a = fa_.process(z);
    const double c = fc_.process(z);
    const double a2 = a * a, c2 = c * c, z2 = z * z;
    af_ += alphaF_ * (a2 - af_);
    as_ += alphaS_ * (a2 - as_);
    cf_ += alphaF_ * (c2 - cf_);
    cs_ += alphaS_ * (c2 - cs_);
    zf_ += alphaF_ * (z2 - zf_);
    zs_ += alphaS_ * (z2 - zs_);

    secA_ += a2;
    secC_ += c2;
    secZ_ += z2;
    for (std::size_t b = 0; b < oct_.size(); ++b) {
        const double v = oct_[b].process(z);
        secOct_[b] += v * v;
    }
    // Peak sound level is the greatest instantaneous value of the continuous signal: detect inter-sample
    // peaks (4x oversampling), otherwise HF peaks read up to 3 dB low at 12 kHz (48 kHz sampling).
    pkA_ = std::max(pkA_, tpA_.process(a));
    pkC_ = std::max(pkC_, tpC_.process(c));
    pkZ_ = std::max(pkZ_, tpZ_.process(z));

    lafMax_ = std::max(lafMax_, af_);
    lasMax_ = std::max(lasMax_, as_);
    ivLafMax_ = std::max(ivLafMax_, af_);
    ivLasMax_ = std::max(ivLasMax_, as_);
    if (totSamples_ >= samplesPerSecond_ / 2) {  // skip the initial settling for minima
        lafMin_ = std::min(lafMin_, af_);
        lasMin_ = std::min(lasMin_, as_);
        ivLafMin_ = std::min(ivLafMin_, af_);
    }
    if (++lnCounter_ >= lnInterval_) {
        lnCounter_ = 0;
        const double l = levelFromMeanSquare(af_);
        const auto bin = static_cast<std::size_t>(std::clamp((l - kHistMinDb) * 10.0, 0.0, static_cast<double>(kHistBins - 1)));
        ++hist_[bin];
        ++histCount_;
    }
    ++totSamples_;
    if (++secCount_ >= samplesPerSecond_) endOfSecond();
}

void SplMeter::endOfSecond() {
    // sliding window ring
    double* slot = ring_.data() + ringHead_ * stride_;
    const bool full = ringFilled_ == ringSeconds_;
    double vals[64];
    const std::size_t nb = std::min<std::size_t>(oct_.size(), 61);
    vals[0] = secA_;
    vals[1] = secC_;
    vals[2] = secZ_;
    for (std::size_t b = 0; b < nb; ++b) vals[3 + b] = secOct_[b];
    for (std::size_t k = 0; k < 3 + nb; ++k) {
        if (full) winSum_[k] -= slot[k];
        winSum_[k] += vals[k];
        slot[k] = vals[k];
    }
    ringHead_ = (ringHead_ + 1) % ringSeconds_;
    if (!full) ++ringFilled_;
    // Re-sum the window once per revolution to cancel rounding drift.
    if (ringHead_ == 0) {
        std::fill(winSum_.begin(), winSum_.end(), 0.0);
        for (std::size_t s = 0; s < ringFilled_; ++s)
            for (std::size_t k = 0; k < stride_; ++k) winSum_[k] += ring_[s * stride_ + k];
    }

    const double n = static_cast<double>(secCount_);
    totA_ += secA_;
    totC_ += secC_;
    totZ_ += secZ_;
    ivA_ += secA_;
    ivC_ += secC_;
    ivZ_ += secZ_;
    for (std::size_t b = 0; b < oct_.size(); ++b) ivOct_[b] += secOct_[b];
    ivSamples_ += static_cast<long long>(secCount_);
    ivPkA_ = std::max(ivPkA_, pkA_);
    ivPkC_ = std::max(ivPkC_, pkC_);
    ivPkZ_ = std::max(ivPkZ_, pkZ_);
    pkMaxA_ = std::max(pkMaxA_, pkA_);
    pkMaxC_ = std::max(pkMaxC_, pkC_);
    pkMaxZ_ = std::max(pkMaxZ_, pkZ_);

    // Noise dose: OSHA uses the slow A level, NIOSH the A-weighted energy over the second.
    const double seconds = n / cfg_.sampleRate;
    oshaDose_ += oshaDoseIncrement(levelFromMeanSquare(as_), seconds, cfg_.oshaThresholdDb);
    nioshDose_ += nioshDoseIncrement(levelFromMeanSquare(secA_ / n), seconds, cfg_.nioshThresholdDb);

    prevPkA_ = pkA_;
    prevPkC_ = pkC_;
    prevPkZ_ = pkZ_;
    pkA_ = pkC_ = pkZ_ = 0.0;
    secA_ = secC_ = secZ_ = 0.0;
    std::fill(secOct_.begin(), secOct_.end(), 0.0);
    secCount_ = 0;
}

double SplMeter::percentile(double exceeded) const {
    if (histCount_ == 0) return std::numeric_limits<double>::quiet_NaN();
    // Level exceeded `exceeded` percent of the time: walk down from the top.
    const auto target = static_cast<double>(histCount_) * exceeded / 100.0;
    double acc = 0.0;
    for (std::size_t b = kHistBins; b-- > 0;) {
        acc += static_cast<double>(hist_[b]);
        if (acc >= target) return kHistMinDb + (static_cast<double>(b) + 0.5) / 10.0;
    }
    return kHistMinDb;
}

SplLevels SplMeter::levels() const {
    SplLevels r;
    r.laf = levelFromMeanSquare(af_);
    r.las = levelFromMeanSquare(as_);
    r.lcf = levelFromMeanSquare(cf_);
    r.lcs = levelFromMeanSquare(cs_);
    r.lzf = levelFromMeanSquare(zf_);
    r.lzs = levelFromMeanSquare(zs_);
    r.lapk = levelFromPeak(std::max(pkA_, prevPkA_));
    r.lcpk = levelFromPeak(std::max(pkC_, prevPkC_));
    r.lzpk = levelFromPeak(std::max(pkZ_, prevPkZ_));
    r.lafMax = levelFromMeanSquare(lafMax_);
    r.lasMax = levelFromMeanSquare(lasMax_);
    r.lafMin = lafMin_ < 1e299 ? levelFromMeanSquare(lafMin_) : r.laf;
    r.lasMin = lasMin_ < 1e299 ? levelFromMeanSquare(lasMin_) : r.las;
    r.lapkMax = levelFromPeak(std::max(pkMaxA_, pkA_));
    r.lcpkMax = levelFromPeak(std::max(pkMaxC_, pkC_));
    r.lzpkMax = levelFromPeak(std::max(pkMaxZ_, pkZ_));

    // Sliding window: completed seconds in the ring plus the current partial second.
    const double winSamples = static_cast<double>(ringFilled_ * samplesPerSecond_ + secCount_);
    const auto wl = [&](std::size_t k, double partial) {
        return winSamples > 0.0 ? levelFromMeanSquare((winSum_[k] + partial) / winSamples) : -300.0;
    };
    r.laeq = wl(0, secA_);
    r.lceq = wl(1, secC_);
    r.lzeq = wl(2, secZ_);
    r.cMinusA = r.lceq - r.laeq;
    r.octaveCenters = octCenters_;
    r.octaveLeq.resize(oct_.size());
    for (std::size_t b = 0; b < oct_.size(); ++b) r.octaveLeq[b] = wl(3 + b, secOct_[b]);
    r.windowSeconds = winSamples / cfg_.sampleRate;

    const double tot = static_cast<double>(totSamples_);
    r.laeqTotal = tot > 0 ? levelFromMeanSquare((totA_ + secA_) / tot) : -300.0;
    r.lceqTotal = tot > 0 ? levelFromMeanSquare((totC_ + secC_) / tot) : -300.0;
    r.lzeqTotal = tot > 0 ? levelFromMeanSquare((totZ_ + secZ_) / tot) : -300.0;
    r.l10 = percentile(10.0);
    r.l50 = percentile(50.0);
    r.l90 = percentile(90.0);
    r.elapsedSeconds = tot / cfg_.sampleRate;
    r.oshaDosePercent = 100.0 * oshaDose_;
    r.nioshDosePercent = 100.0 * nioshDose_;
    r.oshaTwa = oshaTwa(r.oshaDosePercent);
    r.nioshTwa = nioshTwa(r.nioshDosePercent);
    if (r.elapsedSeconds >= 60.0) {
        r.oshaProjectedPercent = r.oshaDosePercent * 28800.0 / r.elapsedSeconds;
        r.nioshProjectedPercent = r.nioshDosePercent * 28800.0 / r.elapsedSeconds;
    }
    return r;
}

SplInterval SplMeter::takeInterval() {
    SplInterval iv;
    // Include the current partial second.
    const double a = ivA_ + secA_, c = ivC_ + secC_, z = ivZ_ + secZ_;
    const long long samples = ivSamples_ + static_cast<long long>(secCount_);
    iv.seconds = static_cast<double>(samples) / cfg_.sampleRate;
    if (samples > 0) {
        const double n = static_cast<double>(samples);
        iv.laeq = levelFromMeanSquare(a / n);
        iv.lceq = levelFromMeanSquare(c / n);
        iv.lzeq = levelFromMeanSquare(z / n);
        iv.octaveLeq.resize(oct_.size());
        for (std::size_t b = 0; b < oct_.size(); ++b) iv.octaveLeq[b] = levelFromMeanSquare((ivOct_[b] + secOct_[b]) / n);
    }
    iv.lafMax = levelFromMeanSquare(std::max(ivLafMax_, af_));
    iv.lasMax = levelFromMeanSquare(std::max(ivLasMax_, as_));
    iv.lafMin = ivLafMin_ < 1e299 ? levelFromMeanSquare(ivLafMin_) : levelFromMeanSquare(af_);
    iv.lapk = levelFromPeak(std::max(ivPkA_, pkA_));
    iv.lcpk = levelFromPeak(std::max(ivPkC_, pkC_));
    iv.lzpk = levelFromPeak(std::max(ivPkZ_, pkZ_));
    // The partial second stays in the per-second accumulators; only clear the interval part, and remember
    // the partial amount so it is not counted twice.
    ivA_ = -secA_;
    ivC_ = -secC_;
    ivZ_ = -secZ_;
    for (std::size_t b = 0; b < oct_.size(); ++b) ivOct_[b] = -secOct_[b];
    ivSamples_ = -static_cast<long long>(secCount_);
    ivLafMax_ = ivLasMax_ = 0.0;
    ivLafMin_ = 1e300;
    ivPkA_ = ivPkC_ = ivPkZ_ = 0.0;
    return iv;
}

double SplMeter::oshaDoseIncrement(double L, double seconds, double threshold) {
    if (L < threshold) return 0.0;
    const double allowed = 28800.0 / std::pow(2.0, (L - 90.0) / 5.0);
    return seconds / allowed;
}

double SplMeter::nioshDoseIncrement(double L, double seconds, double threshold) {
    if (L < threshold) return 0.0;
    const double allowed = 28800.0 / std::pow(2.0, (L - 85.0) / 3.0);
    return seconds / allowed;
}

double SplMeter::oshaTwa(double dosePercent) {
    return dosePercent > 0.0 ? 16.61 * std::log10(dosePercent / 100.0) + 90.0 : -300.0;
}
double SplMeter::nioshTwa(double dosePercent) {
    return dosePercent > 0.0 ? 10.0 * std::log10(dosePercent / 100.0) + 85.0 : -300.0;
}

}  // namespace aether::dsp
