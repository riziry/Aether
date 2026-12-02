// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/sti.hpp"

#include "aether/dsp/generator.hpp"

#include <algorithm>

namespace aether::dsp {

double modulationTransfer(std::span<const double> ir, double fs, double F) {
    std::vector<double> e(ir.size());
    for (std::size_t i = 0; i < ir.size(); ++i) e[i] = ir[i] * ir[i];
    return modulationTransferEnergy(e, fs, F);
}

double modulationTransferEnergy(std::span<const double> energy, double fs, double F) {
    double re = 0.0, im = 0.0, total = 0.0;
    const double w = kTwoPi * F / fs;
    // Recursive phasor to avoid per-sample sin/cos.
    const double cr = std::cos(w), ci = -std::sin(w);
    double pr = 1.0, pi = 0.0;
    for (std::size_t n = 0; n < energy.size(); ++n) {
        const double e = energy[n];
        total += e;
        re += e * pr;
        im += e * pi;
        const double nr = pr * cr - pi * ci;
        pi = pr * ci + pi * cr;
        pr = nr;
        if ((n & 0xFFF) == 0xFFF) {  // renormalise the rotating phasor
            const double mag = std::hypot(pr, pi);
            pr /= mag;
            pi /= mag;
        }
    }
    return total > 0.0 ? std::hypot(re, im) / total : 0.0;
}

double auditoryMaskingDb(double L) {
    if (L < 63.0) return 0.5 * L - 65.0;
    if (L < 67.0) return 1.8 * L - 146.9;
    if (L < 100.0) return 0.5 * L - 59.8;
    return -10.0;
}

std::array<double, 7> speechOctaveLevels(double la) {
    std::array<double, 7> r{};
    for (std::size_t i = 0; i < 7; ++i) r[i] = la + kSpeechSpectrumOctaveDb[i];
    return r;
}

double stiFromModulation(const std::array<std::array<double, 14>, 7>& m, std::array<double, 7>* mtiOut) {
    std::array<double, 7> mti{};
    for (std::size_t k = 0; k < 7; ++k) {
        double sum = 0.0;
        for (double mm : m[k]) {
            const double v = std::clamp(mm, 1e-9, 1.0 - 1e-9);
            const double snr = std::clamp(10.0 * std::log10(v / (1.0 - v)), -15.0, 15.0);
            sum += (snr + 15.0) / 30.0;
        }
        mti[k] = sum / 14.0;
    }
    double sti = 0.0;
    for (std::size_t k = 0; k < 7; ++k) sti += kStiAlpha[k] * mti[k];
    for (std::size_t k = 0; k < 6; ++k) sti -= kStiBeta[k] * std::sqrt(mti[k] * mti[k + 1]);
    if (mtiOut) *mtiOut = mti;
    return std::clamp(sti, 0.0, 1.0);
}

namespace {
double tiFromM(double m) {
    const double v = std::clamp(m, 1e-9, 1.0 - 1e-9);
    const double snr = std::clamp(10.0 * std::log10(v / (1.0 - v)), -15.0, 15.0);
    return (snr + 15.0) / 30.0;
}
}  // namespace

StiResult computeStiFromBandIrs(std::span<const std::vector<double>> irs, double fs, const StiConditions& c) {
    std::vector<std::vector<double>> e(irs.size());
    for (std::size_t k = 0; k < irs.size(); ++k) {
        e[k].resize(irs[k].size());
        for (std::size_t i = 0; i < irs[k].size(); ++i) e[k][i] = irs[k][i] * irs[k][i];
    }
    return computeStiFromEnergy(e, fs, c);
}

StiResult computeStiFromEnergy(std::span<const std::vector<double>> bands, double fs, const StiConditions& c) {
    StiResult r;
    if (bands.size() != 7 || fs <= 0.0) return r;

    // Correction factor per band from noise, masking and threshold: m' = m * Ik / (Ik + Iam + Irt + In).
    std::array<double, 7> corr{};
    corr.fill(1.0);
    if (c.applyNoise || c.applyMaskingAndThreshold) {
        std::array<double, 7> is{}, in{}, itot{};
        for (std::size_t k = 0; k < 7; ++k) {
            is[k] = dbToPower(c.speechLevelDb[k]);
            in[k] = c.applyNoise ? dbToPower(c.noiseLevelDb[k]) : 0.0;
            itot[k] = is[k] + in[k];
        }
        for (std::size_t k = 0; k < 7; ++k) {
            double denom = is[k] + in[k];
            if (c.applyMaskingAndThreshold) {
                if (k > 0) {
                    const double levelPrev = powerToDb(itot[k - 1]);
                    denom += itot[k - 1] * dbToPower(auditoryMaskingDb(levelPrev));
                }
                denom += dbToPower(kStiReceptionThresholdDb[k]);
            }
            corr[k] = denom > 0.0 ? is[k] / denom : 0.0;
        }
        r.noiseApplied = c.applyNoise;
        r.maskingApplied = c.applyMaskingAndThreshold;
    }

    std::array<std::array<double, 2>, 7> stipa{};
    for (std::size_t k = 0; k < 7; ++k) {
        for (std::size_t f = 0; f < 14; ++f)
            r.mtf[k][f] = modulationTransferEnergy(bands[k], fs, kStiModulationFrequencies[f]) * corr[k];
        for (std::size_t f = 0; f < 2; ++f)
            stipa[k][f] = modulationTransferEnergy(bands[k], fs, kStipaModulationFrequencies[k][f]) * corr[k];
    }
    r.sti = stiFromModulation(r.mtf, &r.mti);
    double s = 0.0;
    for (std::size_t k = 0; k < 7; ++k) {
        r.mtiStipa[k] = 0.5 * (tiFromM(stipa[k][0]) + tiFromM(stipa[k][1]));
        s += kStiAlpha[k] * r.mtiStipa[k];
    }
    for (std::size_t k = 0; k < 6; ++k) s -= kStiBeta[k] * std::sqrt(r.mtiStipa[k] * r.mtiStipa[k + 1]);
    r.stipa = std::clamp(s, 0.0, 1.0);
    r.cis = cisFromSti(r.sti);
    r.alconsPercent = alconsFromSti(r.sti);
    r.valid = true;
    return r;
}

std::string_view stiQualification(double sti) {
    if (sti < 0.30) return "Bad";
    if (sti < 0.45) return "Poor";
    if (sti < 0.60) return "Fair";
    if (sti < 0.75) return "Good";
    return "Excellent";
}

}  // namespace aether::dsp
