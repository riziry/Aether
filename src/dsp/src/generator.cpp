// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/generator.hpp"

#include "aether/dsp/excitation.hpp"
#include "aether/dsp/fft.hpp"
#include "aether/dsp/octave.hpp"
#include "aether/dsp/weighting.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>

namespace aether::dsp {

namespace {

constexpr std::array<SignalType, 12> kAllSignals = {
    SignalType::Sine,         SignalType::DualSine,          SignalType::WhiteNoise,        SignalType::PinkNoise,
    SignalType::RedNoise,     SignalType::RandomNoise,       SignalType::PseudoRandomPink,  SignalType::PseudoRandomWhite,
    SignalType::BandLimitedPink, SignalType::SpeechNoise,    SignalType::LinearSweep,       SignalType::LogSweep,
};

double rmsFromDbfs(double dbfs) { return dbToAmplitude(dbfs) / std::sqrt(2.0); }

class SineSource final : public SignalSource {
public:
    SineSource(double f1, double a1, double f2, double a2, double fs)
        : inc1_(f1 / fs), inc2_(f2 / fs), a1_(a1), a2_(a2) {}
    void render(float* out, std::size_t n) noexcept override {
        for (std::size_t i = 0; i < n; ++i) {
            double v = a1_ * std::sin(kTwoPi * p1_);
            p1_ += inc1_;
            if (p1_ >= 1.0) p1_ -= 1.0;
            if (a2_ != 0.0) {
                v += a2_ * std::sin(kTwoPi * p2_);
                p2_ += inc2_;
                if (p2_ >= 1.0) p2_ -= 1.0;
            }
            out[i] = static_cast<float>(v);
        }
    }
    void restart() noexcept override { p1_ = p2_ = 0.0; }

private:
    double p1_ = 0.0, p2_ = 0.0, inc1_, inc2_, a1_, a2_;
};

class NoiseSource final : public SignalSource {
public:
    NoiseSource(double slope, bool bandLimit, double hp, double lp, double fs, std::uint64_t seed, double rms)
        : rng_(seed), seed_(seed) {
        if (std::abs(slope) > 1e-9) slope_.design(slope, 10.0, fs);
        if (bandLimit) {
            if (hp > 0.0 && hp < 0.45 * fs) hp_ = butterworthHighpass(4, hp, fs);
            if (lp > 0.0 && lp < 0.45 * fs) lp_ = butterworthLowpass(4, lp, fs);
        }
        // Output variance for unit-variance white input = energy of the chain's impulse response.
        double energy = 0.0;
        const auto len = static_cast<std::size_t>(fs * 4.0);
        for (std::size_t i = 0; i < len; ++i) {
            const double v = chain(i == 0 ? 1.0 : 0.0);
            energy += v * v;
        }
        resetFilters();
        scale_ = energy > 0.0 ? rms / std::sqrt(energy) : 0.0;
        // Let the filters settle so the first samples already have the right spectrum.
        for (std::size_t i = 0; i < static_cast<std::size_t>(fs * 0.5); ++i) chain(rng_.gaussian());
    }
    void render(float* out, std::size_t n) noexcept override {
        for (std::size_t i = 0; i < n; ++i) out[i] = static_cast<float>(chain(rng_.gaussian()) * scale_);
    }

private:
    double chain(double x) noexcept {
        if (!slope_.empty()) x = slope_.process(x);
        if (!hp_.empty()) x = hp_.process(x);
        if (!lp_.empty()) x = lp_.process(x);
        return x;
    }
    void resetFilters() noexcept {
        slope_.reset();
        hp_.reset();
        lp_.reset();
    }
    Random rng_;
    std::uint64_t seed_;
    SlopeFilter slope_;
    BiquadCascade hp_, lp_;
    double scale_ = 1.0;
};

class TableSource final : public SignalSource {
public:
    TableSource(std::shared_ptr<const std::vector<float>> t, bool loop, double gain)
        : table_(std::move(t)), loop_(loop), gain_(static_cast<float>(gain)) {}
    void render(float* out, std::size_t n) noexcept override {
        const auto& t = *table_;
        const std::size_t len = t.size();
        for (std::size_t i = 0; i < n; ++i) {
            if (pos_ >= len) {
                if (loop_ && len > 0)
                    pos_ = 0;
                else {
                    out[i] = 0.0f;
                    done_ = true;
                    continue;
                }
            }
            out[i] = t[pos_++] * gain_;
        }
    }
    [[nodiscard]] bool finished() const noexcept override { return done_; }
    void restart() noexcept override {
        pos_ = 0;
        done_ = false;
    }

private:
    std::shared_ptr<const std::vector<float>> table_;
    bool loop_;
    float gain_;
    std::size_t pos_ = 0;
    bool done_ = false;
};

std::shared_ptr<const std::vector<float>> toFloatTable(const std::vector<double>& d) {
    auto t = std::make_shared<std::vector<float>>(d.size());
    for (std::size_t i = 0; i < d.size(); ++i) (*t)[i] = static_cast<float>(d[i]);
    return t;
}

std::string key(std::string_view s) {
    std::string r;
    for (char c : s)
        if (std::isalnum(static_cast<unsigned char>(c))) r.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return r;
}

}  // namespace

std::string_view signalTypeName(SignalType t) {
    switch (t) {
        case SignalType::Sine: return "Sine";
        case SignalType::DualSine: return "Dual sine";
        case SignalType::WhiteNoise: return "White noise";
        case SignalType::PinkNoise: return "Pink noise";
        case SignalType::RedNoise: return "Red noise";
        case SignalType::RandomNoise: return "Random noise (custom slope)";
        case SignalType::PseudoRandomPink: return "Pseudorandom pink";
        case SignalType::PseudoRandomWhite: return "Pseudorandom white";
        case SignalType::BandLimitedPink: return "Band-limited pink (SMPTE-style)";
        case SignalType::SpeechNoise: return "Speech-weighted noise";
        case SignalType::LinearSweep: return "Swept sine (linear)";
        case SignalType::LogSweep: return "Pink sweep (logarithmic)";
    }
    return "Sine";
}

std::optional<SignalType> signalTypeFromName(std::string_view s) {
    const std::string k = key(s);
    for (SignalType t : kAllSignals)
        if (key(signalTypeName(t)) == k) return t;
    if (k == "sine" || k == "tone") return SignalType::Sine;
    if (k == "dualsine") return SignalType::DualSine;
    if (k == "white") return SignalType::WhiteNoise;
    if (k == "pink") return SignalType::PinkNoise;
    if (k == "red" || k == "brown") return SignalType::RedNoise;
    if (k == "random") return SignalType::RandomNoise;
    if (k == "prnpink" || k == "pseudorandom") return SignalType::PseudoRandomPink;
    if (k == "prnwhite") return SignalType::PseudoRandomWhite;
    if (k == "smpte" || k == "bandlimitedpink") return SignalType::BandLimitedPink;
    if (k == "speech") return SignalType::SpeechNoise;
    if (k == "sweep" || k == "linearsweep") return SignalType::LinearSweep;
    if (k == "logsweep" || k == "pinksweep") return SignalType::LogSweep;
    return std::nullopt;
}

std::span<const SignalType> allSignalTypes() { return kAllSignals; }

bool isPeriodicTable(SignalType t) {
    return t == SignalType::PseudoRandomPink || t == SignalType::PseudoRandomWhite || t == SignalType::BandLimitedPink ||
           t == SignalType::SpeechNoise;
}

// ------------------------------------------------------------------------------------------------
namespace {
// Solves the dense system A x = b (n x n, row-major) by Gaussian elimination with partial pivoting.
bool solveDense(std::vector<double>& a, std::vector<double>& b, std::size_t n) {
    for (std::size_t c = 0; c < n; ++c) {
        std::size_t piv = c;
        for (std::size_t r = c + 1; r < n; ++r)
            if (std::abs(a[r * n + c]) > std::abs(a[piv * n + c])) piv = r;
        if (std::abs(a[piv * n + c]) < 1e-300) return false;
        if (piv != c) {
            for (std::size_t k = 0; k < n; ++k) std::swap(a[c * n + k], a[piv * n + k]);
            std::swap(b[c], b[piv]);
        }
        for (std::size_t r = c + 1; r < n; ++r) {
            const double f = a[r * n + c] / a[c * n + c];
            if (f == 0.0) continue;
            for (std::size_t k = c; k < n; ++k) a[r * n + k] -= f * a[c * n + k];
            b[r] -= f * b[c];
        }
    }
    for (std::size_t c = n; c-- > 0;) {
        double s = b[c];
        for (std::size_t k = c + 1; k < n; ++k) s -= a[c * n + k] * b[k];
        b[c] = s / a[c * n + c];
    }
    return true;
}
}  // namespace

void SlopeFilter::design(double slope, double fStart, double fs) {
    p_.clear();
    r_.clear();
    st_.clear();
    d_ = 1.0;
    slope = std::clamp(slope, -6.0, 6.0);
    if (std::abs(slope) < 1e-9) return;

    // One pole per octave, denser (half octave) in the top octaves where the bilinear-free matched poles
    // need more freedom, plus two poles on the negative real axis that shape the response near Nyquist.
    for (double f = fStart; f < 0.5 * fs; f *= (f < fs / 16.0 ? 2.0 : std::sqrt(2.0))) p_.push_back(std::exp(-kTwoPi * f / fs));
    p_.push_back(-0.3);
    p_.push_back(-0.7);
    const std::size_t np = p_.size();
    const std::size_t m = np + 1;  // residues + direct term
    const double alpha = slope / (20.0 * std::log10(2.0));  // magnitude exponent: |H| ~ f^alpha

    constexpr int kGrid = 400;
    const double fLo = 2.0 * fStart, fHi = 0.47 * fs;
    std::vector<double> grid(kGrid), mag(kGrid), phase(kGrid);
    for (int g = 0; g < kGrid; ++g) {
        grid[g] = fLo * std::pow(fHi / fLo, static_cast<double>(g) / (kGrid - 1));
        mag[g] = std::pow(grid[g] / 1000.0, alpha);
        phase[g] = alpha * kPi / 2.0;  // minimum phase of an ideal constant slope
    }
    std::vector<double> sol(m, 0.0);
    std::vector<Complex> basis(m);
    // Complex least squares with the target phase updated from the previous solution, so the final fit
    // constrains the magnitude only.
    for (int iter = 0; iter < 8; ++iter) {
        std::vector<double> ata(m * m, 0.0), atb(m, 0.0);
        for (int g = 0; g < kGrid; ++g) {
            const Complex z1 = std::polar(1.0, -kTwoPi * grid[g] / fs);
            for (std::size_t j = 0; j < np; ++j) basis[j] = 1.0 / (1.0 - p_[j] * z1);
            basis[np] = 1.0;
            const Complex target = std::polar(mag[g], phase[g]);
            const double w = 1.0 / (mag[g] * mag[g]);  // relative error -> uniform error in dB
            for (std::size_t j = 0; j < m; ++j) {
                for (std::size_t k = 0; k < m; ++k) ata[j * m + k] += w * (std::conj(basis[j]) * basis[k]).real();
                atb[j] += w * (std::conj(basis[j]) * target).real();
            }
        }
        if (!solveDense(ata, atb, m)) break;
        sol = atb;
        r_.assign(sol.begin(), sol.begin() + static_cast<std::ptrdiff_t>(np));
        d_ = sol[np];
        for (int g = 0; g < kGrid; ++g) phase[g] = std::arg(response(grid[g], fs));
    }
    const double g1k = std::abs(response(1000.0, fs));
    for (double& r : r_) r /= g1k;
    d_ /= g1k;
    st_.assign(np, 0.0);
}

void SlopeFilter::reset() noexcept { std::fill(st_.begin(), st_.end(), 0.0); }

Complex SlopeFilter::response(double f, double fs) const {
    const Complex z1 = std::polar(1.0, -kTwoPi * f / fs);
    Complex h(d_, 0.0);
    for (std::size_t i = 0; i < p_.size() && i < r_.size(); ++i) h += r_[i] / (1.0 - p_[i] * z1);
    return h;
}

// ------------------------------------------------------------------------------------------------
std::vector<double> makeShapedPeriodicNoise(std::size_t n, std::span<const std::pair<double, double>> shapeDb, double fLow,
                                            double fHigh, double fs, std::uint64_t seed, double rms) {
    if (!isPowerOfTwo(n) || n < 64) throw std::invalid_argument("periodic noise length must be a power of two >= 64");
    Curve curve(std::vector<std::pair<double, double>>(shapeDb.begin(), shapeDb.end()));
    Random rng(seed);
    const std::size_t nb = n / 2 + 1;
    std::vector<Complex> X(nb);
    const double df = fs / static_cast<double>(n);
    for (std::size_t k = 1; k + 1 < nb; ++k) {
        const double f = static_cast<double>(k) * df;
        const double phase = kTwoPi * rng.uniform();
        if (f < fLow || f > fHigh) continue;
        X[k] = std::polar(dbToAmplitude(curve.at(f)), phase);
    }
    std::vector<double> x(n);
    makeRealFft(n)->inverse(X.data(), x.data());
    double ms = 0.0;
    for (double v : x) ms += v * v;
    ms /= static_cast<double>(n);
    const double g = ms > 0.0 ? rms / std::sqrt(ms) : 0.0;
    for (double& v : x) v *= g;
    return x;
}

std::vector<double> makePeriodicNoise(std::size_t n, double slope, double fLow, double fHigh, double fs, std::uint64_t seed,
                                      double rms) {
    // Per-bin power falling by `slope` dB per octave, defined octave by octave across the whole band
    // (Curve holds values flat outside its points).
    std::vector<std::pair<double, double>> shape;
    for (double f = 1.0; f <= 2.0 * fs; f *= 2.0) shape.emplace_back(f, slope * std::log2(f));
    return makeShapedPeriodicNoise(n, shape, fLow, fHigh, fs, seed, rms);
}

// ------------------------------------------------------------------------------------------------
std::unique_ptr<SignalSource> makeTableSource(std::shared_ptr<const std::vector<float>> table, bool loop, double gain) {
    if (!table) throw std::invalid_argument("null table");
    return std::make_unique<TableSource>(std::move(table), loop, gain);
}

std::unique_ptr<SignalSource> makeSignalSource(const SignalSpec& s, double fs, std::uint64_t channelSeed) {
    if (fs <= 0.0) throw std::invalid_argument("invalid sample rate");
    const std::uint64_t seed = s.seed * 0x9E3779B97F4A7C15ull ^ (channelSeed + 0x632BE59BD9B4E019ull);
    const double nyq = fs / 2.0;
    switch (s.type) {
        case SignalType::Sine:
            if (!(s.frequency > 0.0 && s.frequency < nyq)) throw std::invalid_argument("sine frequency out of range");
            return std::make_unique<SineSource>(s.frequency, dbToAmplitude(s.levelDbfs), 0.0, 0.0, fs);
        case SignalType::DualSine:
            if (!(s.frequency > 0.0 && s.frequency < nyq && s.frequency2 > 0.0 && s.frequency2 < nyq))
                throw std::invalid_argument("tone frequency out of range");
            return std::make_unique<SineSource>(s.frequency, dbToAmplitude(s.levelDbfs), s.frequency2,
                                                dbToAmplitude(s.levelDbfs + s.level2Db), fs);
        case SignalType::WhiteNoise:
            return std::make_unique<NoiseSource>(0.0, s.bandLimit, s.highPassHz, s.lowPassHz, fs, seed, rmsFromDbfs(s.levelDbfs));
        case SignalType::PinkNoise:
            return std::make_unique<NoiseSource>(-3.0, s.bandLimit, s.highPassHz, s.lowPassHz, fs, seed, rmsFromDbfs(s.levelDbfs));
        case SignalType::RedNoise:
            return std::make_unique<NoiseSource>(-6.0, s.bandLimit, s.highPassHz, s.lowPassHz, fs, seed, rmsFromDbfs(s.levelDbfs));
        case SignalType::RandomNoise:
            return std::make_unique<NoiseSource>(std::clamp(s.slopeDbPerOctave, -6.0, 6.0), s.bandLimit, s.highPassHz,
                                                 s.lowPassHz, fs, seed, rmsFromDbfs(s.levelDbfs));
        case SignalType::PseudoRandomPink:
        case SignalType::PseudoRandomWhite: {
            const std::size_t n = std::size_t{1} << std::clamp(s.periodLog2, 8, 21);
            const double slope = s.type == SignalType::PseudoRandomPink ? -3.0 : 0.0;
            const double lo = s.bandLimit ? s.highPassHz : 0.0;
            const double hi = s.bandLimit ? s.lowPassHz : nyq;
            return makeTableSource(toFloatTable(makePeriodicNoise(n, slope, lo, hi, fs, seed, rmsFromDbfs(s.levelDbfs))), true);
        }
        case SignalType::BandLimitedPink: {
            const std::size_t n = std::size_t{1} << std::clamp(s.periodLog2, 16, 21);
            const double lo = s.bandLimit ? s.highPassHz : 22.4;
            const double hi = std::min(s.bandLimit ? s.lowPassHz : 22400.0, 0.49 * fs);
            return makeTableSource(toFloatTable(makePeriodicNoise(n, -3.0, lo, hi, fs, seed, rmsFromDbfs(s.levelDbfs))), true);
        }
        case SignalType::SpeechNoise: {
            const std::size_t n = std::size_t{1} << std::clamp(s.periodLog2, 16, 21);
            // Octave band level L_k -> per-bin power density L_k - 10 log10(bandwidth), bandwidth ~ f.
            std::vector<std::pair<double, double>> shape;
            const double centers[] = {125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0};
            for (std::size_t i = 0; i < 7; ++i)
                shape.emplace_back(centers[i], kSpeechSpectrumOctaveDb[i] - 10.0 * std::log10(centers[i]));
            const double lo = 125.0 / std::sqrt(2.0);
            const double hi = std::min(8000.0 * std::sqrt(2.0), 0.49 * fs);
            return makeTableSource(toFloatTable(makeShapedPeriodicNoise(n, shape, lo, hi, fs, seed, rmsFromDbfs(s.levelDbfs))), true);
        }
        case SignalType::LinearSweep:
        case SignalType::LogSweep: {
            SweepSpec sw;
            sw.fStart = std::max(1.0, s.sweepStartHz);
            sw.fEnd = std::min(s.sweepEndHz, nyq);
            sw.seconds = s.sweepSeconds;
            sw.logarithmic = s.type == SignalType::LogSweep;
            sw.amplitude = dbToAmplitude(s.levelDbfs);
            auto x = makeSweep(sw, fs);
            x.resize(x.size() + static_cast<std::size_t>(std::max(0.0, s.sweepSilenceSeconds) * fs), 0.0);
            return makeTableSource(toFloatTable(x), s.loop);
        }
    }
    throw std::invalid_argument("unknown signal type");
}

}  // namespace aether::dsp
