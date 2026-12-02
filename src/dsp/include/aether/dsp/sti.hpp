// SPDX-License-Identifier: GPL-3.0-or-later
//
// Speech Transmission Index from an impulse response (indirect method, IEC 60268-16 Ed. 4/5 as reference).
// AETHER implements the published calculation; it is NOT a certified STI meter.
#pragma once

#include "aether/dsp/types.hpp"

#include <array>
#include <span>
#include <string_view>
#include <vector>

namespace aether::dsp {

inline constexpr std::array<double, 7> kStiOctaveCenters = {125, 250, 500, 1000, 2000, 4000, 8000};
inline constexpr std::array<double, 14> kStiModulationFrequencies = {0.63, 0.8, 1.0, 1.25, 1.6, 2.0, 2.5,
                                                                      3.15, 4.0, 5.0, 6.3, 8.0, 10.0, 12.5};
// STIPA: two modulation frequencies per octave band.
inline constexpr std::array<std::array<double, 2>, 7> kStipaModulationFrequencies = {
    {{1.6, 8.0}, {1.0, 5.0}, {0.63, 3.15}, {2.0, 10.0}, {1.25, 6.25}, {0.8, 4.0}, {2.5, 12.5}}};
// Male weighting factors (alpha: band weights, beta: redundancy between adjacent bands).
inline constexpr std::array<double, 7> kStiAlpha = {0.085, 0.127, 0.230, 0.233, 0.309, 0.224, 0.173};
inline constexpr std::array<double, 6> kStiBeta = {0.085, 0.078, 0.065, 0.011, 0.047, 0.095};
// Absolute speech reception threshold per octave band (dB SPL).
inline constexpr std::array<double, 7> kStiReceptionThresholdDb = {46.0, 27.0, 12.0, 6.5, 7.5, 8.0, 12.0};

struct StiConditions {
    // Ambient noise correction: m' = m / (1 + 10^(-SNR/10)) using octave speech and noise levels.
    bool applyNoise = false;
    // Level-dependent auditory masking and absolute reception threshold (requires absolute levels).
    bool applyMaskingAndThreshold = false;
    std::array<double, 7> speechLevelDb{};  // speech octave levels at the listener, dB SPL
    std::array<double, 7> noiseLevelDb{};   // background noise octave levels, dB SPL
};

struct StiResult {
    bool valid = false;
    double sti = 0.0;
    double stipa = 0.0;
    double cis = 0.0;            // Common Intelligibility Scale = 1 + log10(STI)
    double alconsPercent = 0.0;  // Farrel Becker conversion: 170.5405 * exp(-5.419 * STI)
    std::array<double, 7> mti{};
    std::array<double, 7> mtiStipa{};
    std::array<std::array<double, 14>, 7> mtf{};  // after corrections
    bool noiseApplied = false;
    bool maskingApplied = false;
};

// Octave-band energy envelopes e_k(t) = h_k(t)^2 (index = band 125..8k), each starting near the onset and
// truncated at its noise-free length (the noise-floor estimate may already be subtracted). Returns STI and STIPA.
[[nodiscard]] StiResult computeStiFromEnergy(std::span<const std::vector<double>> bandEnergy, double fs,
                                             const StiConditions& cond = {});
// Convenience: octave-band impulse responses instead of energies.
[[nodiscard]] StiResult computeStiFromBandIrs(std::span<const std::vector<double>> bandIrs, double fs,
                                              const StiConditions& cond = {});

// Modulation transfer m(F) = |sum e(t) e^{-j2piFt}| / sum e(t) of an energy envelope.
[[nodiscard]] double modulationTransferEnergy(std::span<const double> energy, double fs, double modulationHz);
// Same, from an impulse response (squared internally).
[[nodiscard]] double modulationTransfer(std::span<const double> ir, double fs, double modulationHz);

// Combines a corrected MTF matrix into STI (and fills mti).
[[nodiscard]] double stiFromModulation(const std::array<std::array<double, 14>, 7>& m, std::array<double, 7>* mti = nullptr);

// Auditory masking intensity factor (dB) produced by an octave band at level L (dB SPL) on the next band.
[[nodiscard]] double auditoryMaskingDb(double levelDb);
// Speech octave spectrum (dB SPL) for a given A-weighted speech level.
[[nodiscard]] std::array<double, 7> speechOctaveLevels(double laSpeechDb);

[[nodiscard]] std::string_view stiQualification(double sti);
[[nodiscard]] inline double cisFromSti(double sti) { return sti > 0.0 ? 1.0 + std::log10(sti) : 0.0; }
[[nodiscard]] inline double alconsFromSti(double sti) { return 170.5405 * std::exp(-5.419 * sti); }

}  // namespace aether::dsp
