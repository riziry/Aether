// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_util.hpp"

#include "aether/dsp/excitation.hpp"
#include "aether/dsp/generator.hpp"
#include "aether/dsp/ir.hpp"
#include "aether/dsp/sti.hpp"

#include <catch_amalgamated.hpp>

using namespace aether;
using Catch::Approx;

namespace {
constexpr double kFs = 48000.0;

// Exponentially decaying Gaussian noise: energy falls 60 dB in rt seconds. Starts after `pre` samples of
// silence, with a unit direct spike, optionally with a constant noise floor (dB re the decay start).
std::vector<double> syntheticIr(double rt, double seconds, std::size_t pre, double noiseDb, std::uint64_t seed) {
    const auto n = static_cast<std::size_t>(seconds * kFs);
    auto carrier = test::whiteNoise(n, seed, 1.0);
    auto noise = test::whiteNoise(n + pre, seed + 1, dsp::dbToAmplitude(noiseDb));
    std::vector<double> h(n + pre, 0.0);
    const double k = 3.0 * std::log(10.0) / rt;  // amplitude decay
    for (std::size_t i = 0; i < n; ++i) h[pre + i] = carrier[i] * std::exp(-k * static_cast<double>(i) / kFs);
    if (noiseDb > -200.0)
        for (std::size_t i = 0; i < h.size(); ++i) h[i] += noise[i];
    return h;
}

double analyticClarity(double rt, double te) {
    const double q = std::exp(-13.815510557964274 * te / rt);
    return 10.0 * std::log10((1.0 - q) / q);
}
}  // namespace

TEST_CASE("Decay parameters of an ideal exponential decay", "[ir]") {
    const double rt = 1.2;
    auto h = syntheticIr(rt, 3.0, 2000, -300.0, 42);
    dsp::IrAnalysisConfig cfg;
    cfg.bandFraction = 1;
    cfg.computeSti = false;
    const auto a = dsp::analyzeImpulseResponse(h, kFs, cfg, 0);
    REQUIRE(a.valid);
    CHECK(a.onsetIndex >= 2000);
    CHECK(a.onsetIndex < 2100);
    const auto& z = a.broadbandZ;
    REQUIRE(z.t30.valid);
    CHECK(z.edt.seconds == Approx(rt).epsilon(0.05));
    CHECK(z.t20.seconds == Approx(rt).epsilon(0.03));
    CHECK(z.t30.seconds == Approx(rt).epsilon(0.03));
    CHECK(z.t30.correlation > 0.995);
    CHECK(z.c80 == Approx(analyticClarity(rt, 0.080)).margin(0.4));
    CHECK(z.c50 == Approx(analyticClarity(rt, 0.050)).margin(0.4));
    CHECK(z.d50 == Approx(1.0 - std::exp(-13.8155 * 0.05 / rt)).margin(0.03));
    CHECK(z.tsMs == Approx(1000.0 * rt / 13.8155).epsilon(0.05));
    for (const auto& b : a.bands) {
        INFO("band " << b.label);
        REQUIRE(b.t30.valid);
        CHECK(b.t30.seconds == Approx(rt).epsilon(b.center < 200.0 ? 0.1 : 0.05));
    }
}

TEST_CASE("Lundeby truncation handles a noise floor", "[ir]") {
    const double rt = 0.8;
    // Noise 50 dB below the start of the decay
    auto h = syntheticIr(rt, 2.5, 500, -50.0, 7);
    const auto a = dsp::analyzeImpulseResponse(h, kFs, {.bandFraction = 0, .computeSti = false}, 0);
    REQUIRE(a.valid);
    const auto& z = a.broadbandZ;
    CHECK(z.inrDb > 40.0);
    CHECK(z.truncationSeconds == Approx(rt * 50.0 / 60.0).epsilon(0.25));
    REQUIRE(z.t20.valid);
    CHECK(z.t20.seconds == Approx(rt).epsilon(0.05));
    CHECK(z.edt.seconds == Approx(rt).epsilon(0.08));
}

TEST_CASE("Schroeder integral and decay fit building blocks", "[ir]") {
    // Pure exponential energy decay: EDC is a straight line of the same slope.
    const double rt = 0.5;
    std::vector<double> e(static_cast<std::size_t>(kFs));
    for (std::size_t i = 0; i < e.size(); ++i) e[i] = std::pow(10.0, -6.0 * static_cast<double>(i) / kFs / rt);
    auto edc = dsp::schroederDb(e, e.size(), 0.0);
    auto fit = dsp::fitDecay(edc, kFs, -5.0, -25.0);
    REQUIRE(fit.valid);
    CHECK(fit.seconds == Approx(rt).epsilon(1e-3));
    CHECK(fit.correlation == Approx(1.0).margin(1e-6));
}

TEST_CASE("STI of an exponential decay matches the analytic MTF", "[sti]") {
    for (double rt : {0.4, 1.0, 2.5}) {
        std::array<std::array<double, 14>, 7> m{};
        for (auto& band : m)
            for (std::size_t f = 0; f < 14; ++f) {
                const double x = dsp::kTwoPi * dsp::kStiModulationFrequencies[f] * rt / 13.8155;
                band[f] = 1.0 / std::sqrt(1.0 + x * x);
            }
        const double expected = dsp::stiFromModulation(m);
        auto h = syntheticIr(rt, std::max(2.0, rt * 2.5), 1000, -300.0, 3);
        dsp::IrAnalysisConfig cfg;
        cfg.bandFraction = 0;
        cfg.computeSti = true;
        const auto a = dsp::analyzeImpulseResponse(h, kFs, cfg, 0);
        REQUIRE(a.sti.valid);
        INFO("RT " << rt);
        CHECK(a.sti.sti == Approx(expected).margin(0.02));
        CHECK(a.sti.stipa == Approx(expected).margin(0.03));
        CHECK(a.sti.cis == Approx(1.0 + std::log10(a.sti.sti)));
    }
}

TEST_CASE("STI noise correction and masking reduce intelligibility", "[sti]") {
    std::vector<std::vector<double>> bands(7);
    for (auto& b : bands) {
        b.assign(4800, 0.0);
        b[0] = 1.0;  // ideal channel: m = 1
    }
    const auto clean = dsp::computeStiFromBandIrs(bands, kFs);
    CHECK(clean.sti == Approx(1.0).margin(1e-6));
    dsp::StiConditions c;
    c.applyNoise = true;
    c.speechLevelDb = dsp::speechOctaveLevels(60.0);
    for (auto& n : c.noiseLevelDb) n = 60.0 - 3.0;
    const auto noisy = dsp::computeStiFromBandIrs(bands, kFs, c);
    CHECK(noisy.sti < clean.sti);
    // m = 1/(1+10^(-SNR/10)) per band; SNR = speech - noise
    std::array<std::array<double, 14>, 7> m{};
    for (std::size_t k = 0; k < 7; ++k)
        for (auto& v : m[k]) v = 1.0 / (1.0 + std::pow(10.0, -(c.speechLevelDb[k] - c.noiseLevelDb[k]) / 10.0));
    CHECK(noisy.sti == Approx(dsp::stiFromModulation(m)).margin(1e-6));
    c.applyMaskingAndThreshold = true;
    const auto masked = dsp::computeStiFromBandIrs(bands, kFs, c);
    CHECK(masked.sti < noisy.sti);
    CHECK(dsp::auditoryMaskingDb(65.0) == Approx(1.8 * 65.0 - 146.9));
    CHECK(dsp::stiQualification(0.62) == "Good");
    CHECK(dsp::alconsFromSti(0.5) == Approx(170.5405 * std::exp(-5.419 * 0.5)));
}

TEST_CASE("Sweep deconvolution recovers a known response", "[excitation]") {
    dsp::SweepSpec sw;
    sw.seconds = 2.0;
    sw.fStart = 20.0;
    sw.fEnd = 20000.0;
    const auto x = dsp::makeSweep(sw, kFs);
    // system: 0.8 * delta[n-240] - 0.3 * delta[n-600]
    std::vector<double> y(x.size() + kFs, 0.0);
    for (std::size_t i = 0; i < x.size(); ++i) {
        y[i + 240] += 0.8 * x[i];
        y[i + 600] -= 0.3 * x[i];
    }
    // Zero-phase band-limiting rings before each arrival at low frequencies: keep 0.5 s of pre-roll.
    const std::size_t pre = 24000;
    const auto h = dsp::deconvolve(y, x, kFs, 72000, {.fLow = 20.0, .fHigh = 20000.0, .preRollSamples = pre});
    REQUIRE(h.size() == 72000);
    const auto pk = std::distance(h.begin(), std::max_element(h.begin(), h.end()));
    CHECK(pk == static_cast<std::ptrdiff_t>(pre + 240));
    // The recovered IR is band-limited to the sweep (20 Hz..20 kHz), so compare frequency responses in band.
    const auto fr = dsp::irFrequencyResponse(h, kFs, pre);
    for (std::size_t i = 0; i < fr.freq.size(); i += 7) {
        const double f = fr.freq[i];
        if (f < 40.0 || f > 18000.0) continue;
        const dsp::Complex ref = 0.8 * std::polar(1.0, -dsp::kTwoPi * f * 240.0 / kFs) -
                                 0.3 * std::polar(1.0, -dsp::kTwoPi * f * 600.0 / kFs);
        INFO("f = " << f);
        CHECK(fr.magnitudeDb[i] == Approx(dsp::amplitudeToDb(std::abs(ref))).margin(0.1));
    }
}

TEST_CASE("Periodic deconvolution with pseudorandom noise", "[excitation]") {
    const std::size_t p = 8192;
    const auto period = dsp::makePeriodicNoise(p, 0.0, 0.0, kFs / 2.0, kFs, 5, 0.1);
    std::vector<double> rec(p * 5, 0.0);
    // circular system response: 1.0 at 10 samples, 0.25 at 50 samples
    for (std::size_t i = 0; i < rec.size(); ++i) {
        rec[i] += 1.0 * period[(i + p - 10) % p];
        rec[i] += 0.25 * period[(i + p - 50) % p];
    }
    std::size_t used = 0;
    const auto h = dsp::periodicDeconvolve(rec, period, 1, &used);
    CHECK(used == 4);
    REQUIRE(h.size() == p);
    CHECK(h[10] == Approx(1.0).margin(0.01));
    CHECK(h[50] == Approx(0.25).margin(0.01));
    CHECK(std::abs(h[30]) < 0.01);
}

TEST_CASE("Energy-time curve and reflections", "[ir]") {
    std::vector<double> h(9600, 0.0);
    h[480] = 1.0;           // direct sound at 10 ms
    h[480 + 240] = 0.5;     // reflection 5 ms later, -6 dB
    h[480 + 960] = -0.25;   // 20 ms later, -12 dB
    auto noise = test::whiteNoise(h.size(), 3, 1e-4);
    for (std::size_t i = 0; i < h.size(); ++i) h[i] += noise[i];
    dsp::IrAnalysisConfig cfg;
    cfg.bandFraction = 0;
    cfg.computeSti = false;
    const auto a = dsp::analyzeImpulseResponse(h, kFs, cfg, 0);
    CHECK(a.peakMs == Approx(10.0).margin(0.03));
    CHECK(a.distanceM == Approx(3.432).margin(0.02));
    REQUIRE(a.reflections.size() >= 2);
    CHECK(a.reflections[0].timeMs == Approx(5.0).margin(0.05));
    CHECK(a.reflections[0].levelDb == Approx(-6.02).margin(0.5));
    CHECK(a.reflections[1].timeMs == Approx(20.0).margin(0.05));
    CHECK(a.reflections[1].levelDb == Approx(-12.04).margin(0.5));
}

TEST_CASE("Frequency-dependent window of a pure delay is flat", "[ir]") {
    std::vector<double> h(48000, 0.0);
    h[1000] = 1.0;
    h[1000 + 4800] = 0.9;  // strong late reflection at 100 ms is excluded at high frequencies
    const auto r = dsp::frequencyDependentWindow(h, kFs, 1000, 6.0, 100.0, 10000.0, 12);
    REQUIRE(r.freq.size() > 50);
    for (std::size_t i = 0; i < r.freq.size(); ++i) {
        if (r.freq[i] < 200.0) continue;
        CHECK(r.magnitudeDb[i] == Approx(0.0).margin(0.05));
        CHECK(r.phaseDeg[i] == Approx(0.0).margin(0.5));
    }
}
