// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/biquad.hpp"
#include "aether/dsp/random.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace aether::dsp {

enum class SignalType {
    Sine,
    DualSine,
    WhiteNoise,         // Gaussian, flat spectrum
    PinkNoise,          // Gaussian, -3 dB/octave
    RedNoise,           // Gaussian, -6 dB/octave (Brownian)
    RandomNoise,        // Gaussian with user-defined spectral slope (dB/octave)
    PseudoRandomPink,   // periodic, period 2^k samples, exact pink magnitude spectrum, random phases
    PseudoRandomWhite,  // periodic, flat magnitude spectrum
    BandLimitedPink,    // periodic pink noise band-limited for cinema/system alignment ("SMPTE-style", not ST 2095-1)
    SpeechNoise,        // periodic noise with the IEC 60268-16 male long-term speech spectrum
    LinearSweep,        // swept sine, linear frequency (white spectrum)
    LogSweep,           // swept sine, exponential frequency ("pink sweep", -3 dB/octave energy)
};

[[nodiscard]] std::string_view signalTypeName(SignalType t);
[[nodiscard]] std::optional<SignalType> signalTypeFromName(std::string_view s);
[[nodiscard]] std::span<const SignalType> allSignalTypes();
[[nodiscard]] bool isPeriodicTable(SignalType t);

// Level convention: levelDbfs is the RMS level per AES17 (0 dBFS = RMS of a full-scale sine). Tones and
// sweeps of level L have a peak amplitude of 10^(L/20); noise has an RMS of 10^(L/20)/sqrt(2).
struct SignalSpec {
    SignalType type = SignalType::PinkNoise;
    double levelDbfs = -20.0;
    double frequency = 1000.0;
    double frequency2 = 1250.0;
    double level2Db = 0.0;               // second tone relative to the first
    double slopeDbPerOctave = -3.0;      // RandomNoise only
    bool bandLimit = false;              // extra Butterworth band-limiting (4th order) for random noise
    double highPassHz = 20.0;
    double lowPassHz = 20000.0;
    int periodLog2 = 16;                 // periodic signals: period = 2^periodLog2 samples
    double sweepStartHz = 20.0;
    double sweepEndHz = 20000.0;
    double sweepSeconds = 5.0;
    double sweepSilenceSeconds = 1.0;    // gap appended after each sweep
    bool loop = true;                    // sweeps: repeat
    std::uint64_t seed = 1;
};

// One channel of generated signal. Construction may allocate; render() never allocates or blocks.
class SignalSource {
public:
    virtual ~SignalSource() = default;
    virtual void render(float* out, std::size_t n) noexcept = 0;
    [[nodiscard]] virtual bool finished() const noexcept { return false; }
    virtual void restart() noexcept {}
};

// channelSeed decorrelates noise between channels ("multi-mono"); pass the same seed for identical signals.
[[nodiscard]] std::unique_ptr<SignalSource> makeSignalSource(const SignalSpec& spec, double fs, std::uint64_t channelSeed);

// Plays a precomputed table (already scaled). loop = false stops after one pass (outputs silence).
[[nodiscard]] std::unique_ptr<SignalSource> makeTableSource(std::shared_ptr<const std::vector<float>> table, bool loop,
                                                            double gain = 1.0);

// Constant spectral slope (dB/octave) from about 2*fStart up to 0.47*fs, normalised to 0 dB at 1 kHz.
// Realised as a parallel bank of one-pole sections (poles one octave apart from fStart, plus one pole on the
// negative real axis that corrects the response near Nyquist) whose residues are fitted by weighted least
// squares to the target magnitude at the actual sample rate. Typical error < 0.1 dB.
class SlopeFilter {
public:
    void design(double slopeDbPerOctave, double fStart, double fs);
    void reset() noexcept;
    double process(double x) noexcept {
        double y = d_ * x;
        for (std::size_t i = 0; i < p_.size(); ++i) {
            st_[i] = p_[i] * st_[i] + r_[i] * x;
            y += st_[i];
        }
        return y;
    }
    [[nodiscard]] Complex response(double f, double fs) const;
    [[nodiscard]] bool empty() const noexcept { return p_.empty(); }

private:
    std::vector<double> p_, r_, st_;
    double d_ = 1.0;
};

// Periodic noise table: magnitude spectrum |X(f)| ~ f^(slope/20/log10(2)) inside [fLow, fHigh] (zero outside),
// uniformly random phases, scaled to the requested RMS. Exactly periodic with period n.
[[nodiscard]] std::vector<double> makePeriodicNoise(std::size_t n, double slopeDbPerOctave, double fLow, double fHigh,
                                                    double fs, std::uint64_t seed, double rms);
// Periodic noise with an arbitrary magnitude response in dB (interpolated on log frequency) inside [fLow, fHigh].
[[nodiscard]] std::vector<double> makeShapedPeriodicNoise(std::size_t n, std::span<const std::pair<double, double>> shapeDb,
                                                          double fLow, double fHigh, double fs, std::uint64_t seed,
                                                          double rms);

// IEC 60268-16 male speech spectrum: octave band levels 125 Hz .. 8 kHz relative to the A-weighted level.
inline constexpr std::array<double, 7> kSpeechSpectrumOctaveDb = {2.9, 2.9, -0.8, -6.8, -12.8, -18.8, -24.8};

}  // namespace aether::dsp
