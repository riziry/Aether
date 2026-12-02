// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_util.hpp"

#include "aether/dsp/biquad.hpp"
#include "aether/dsp/weighting.hpp"

#include <catch_amalgamated.hpp>

using namespace aether;
using Catch::Approx;

namespace {
struct Row {
    int x;        // exact frequency 1000 * 10^(x/10)
    double a, c;  // IEC 61672-1 Table 3 (rounded to 0.1 dB)
};
constexpr Row kTable[] = {
    {-20, -70.4, -14.3}, {-15, -39.4, -3.0}, {-12, -26.2, -0.8}, {-9, -16.1, -0.2}, {-6, -8.6, 0.0},
    {-3, -3.2, 0.0},     {0, 0.0, 0.0},      {3, 1.2, -0.2},     {6, 1.0, -0.8},    {9, -1.1, -3.0},
    {10, -2.5, -4.4},    {11, -4.3, -6.2},   {12, -6.6, -8.5},   {13, -9.3, -11.2},
};
}  // namespace

TEST_CASE("Analytic A and C weighting match IEC 61672-1", "[weighting]") {
    for (const Row& r : kTable) {
        const double f = 1000.0 * std::pow(10.0, r.x / 10.0);
        INFO("f = " << f);
        CHECK(dsp::weightingDb(dsp::Weighting::A, f) == Approx(r.a).margin(0.051));
        CHECK(dsp::weightingDb(dsp::Weighting::C, f) == Approx(r.c).margin(0.051));
    }
    CHECK(dsp::weightingDb(dsp::Weighting::Z, 50.0) == 0.0);
}

TEST_CASE("IIR weighting filters track the analytic curves", "[weighting]") {
    for (double fs : {44100.0, 48000.0, 96000.0}) {
        for (auto w : {dsp::Weighting::A, dsp::Weighting::C}) {
            auto filt = dsp::makeWeightingFilter(w, fs);
            for (double f = 10.0; f <= 2000.0; f *= 1.1) {
                const double err = dsp::amplitudeToDb(std::abs(filt.response(f, fs))) - dsp::weightingDb(w, f);
                INFO("fs " << fs << " f " << f);
                CHECK(std::abs(err) < 0.1);
            }
            for (double f = 2000.0; f <= 8000.0; f *= 1.1) {
                const double err = dsp::amplitudeToDb(std::abs(filt.response(f, fs))) - dsp::weightingDb(w, f);
                CHECK(std::abs(err) < 0.3);
            }
            // IEC 61672-1 class 1 acceptance limits at high frequencies
            struct Lim { double f, up, down; };
            for (const Lim& l : {Lim{10000.0, 2.0, -3.0}, Lim{12589.0, 2.0, -5.0}, Lim{15849.0, 2.5, -16.0}}) {
                const double err = dsp::amplitudeToDb(std::abs(filt.response(l.f, fs))) - dsp::weightingDb(w, l.f);
                CHECK(err <= l.up);
                CHECK(err >= l.down);
            }
            CHECK(dsp::amplitudeToDb(std::abs(filt.response(1000.0, fs))) == Approx(0.0).margin(1e-9));
        }
    }
}

TEST_CASE("Butterworth designs", "[biquad]") {
    const double fs = 48000.0;
    auto lp = dsp::butterworthLowpass(4, 1000.0, fs);
    CHECK(dsp::amplitudeToDb(std::abs(lp.response(1000.0, fs))) == Approx(-3.0103).margin(0.01));
    CHECK(dsp::amplitudeToDb(std::abs(lp.response(10.0, fs))) == Approx(0.0).margin(0.01));
    CHECK(dsp::amplitudeToDb(std::abs(lp.response(2000.0, fs))) == Approx(-24.1).margin(0.3));
    auto hp = dsp::butterworthHighpass(3, 100.0, fs);
    CHECK(dsp::amplitudeToDb(std::abs(hp.response(100.0, fs))) == Approx(-3.0103).margin(0.01));
    CHECK(dsp::amplitudeToDb(std::abs(hp.response(10000.0, fs))) == Approx(0.0).margin(0.01));
    auto bp = dsp::butterworthBandpass(3, 707.1, 1414.2, fs);
    CHECK(dsp::amplitudeToDb(std::abs(bp.response(1000.0, fs))) == Approx(0.0).margin(0.01));
    CHECK(dsp::amplitudeToDb(std::abs(bp.response(707.1, fs))) == Approx(-3.0103).margin(0.05));
    CHECK(dsp::amplitudeToDb(std::abs(bp.response(1414.2, fs))) == Approx(-3.0103).margin(0.05));
    CHECK(dsp::amplitudeToDb(std::abs(bp.response(250.0, fs))) < -30.0);
}

TEST_CASE("Curve interpolates on log frequency", "[weighting]") {
    dsp::Curve c({{100.0, 0.0}, {1000.0, -10.0}});
    CHECK(c.at(50.0) == 0.0);
    CHECK(c.at(std::sqrt(100.0 * 1000.0)) == Approx(-5.0));
    CHECK(c.at(5000.0) == -10.0);
}
