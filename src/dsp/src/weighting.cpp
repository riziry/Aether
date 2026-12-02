// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/weighting.hpp"

#include <algorithm>
#include <cctype>
#include <string>

namespace aether::dsp {

namespace {
constexpr double kF1 = 20.598997;
constexpr double kF2 = 107.65265;
constexpr double kF3 = 737.86223;
constexpr double kF4 = 12194.217;

double rawA(double f) {
    const double f2 = f * f;
    const double num = kF4 * kF4 * f2 * f2;
    const double den = (f2 + kF1 * kF1) * std::sqrt(f2 + kF2 * kF2) * std::sqrt(f2 + kF3 * kF3) * (f2 + kF4 * kF4);
    return num / den;
}
double rawC(double f) {
    const double f2 = f * f;
    return kF4 * kF4 * f2 / ((f2 + kF1 * kF1) * (f2 + kF4 * kF4));
}
}  // namespace

std::string_view weightingName(Weighting w) {
    switch (w) {
        case Weighting::Z: return "Z";
        case Weighting::A: return "A";
        case Weighting::C: return "C";
    }
    return "Z";
}

std::optional<Weighting> weightingFromName(std::string_view name) {
    if (name.empty()) return std::nullopt;
    switch (std::toupper(static_cast<unsigned char>(name.front()))) {
        case 'A': return Weighting::A;
        case 'C': return Weighting::C;
        case 'Z':
        case 'F':  // "flat"
        case 'N':  // "none"
            return Weighting::Z;
        default: return std::nullopt;
    }
}

double weightingDb(Weighting w, double f) {
    if (w == Weighting::Z) return 0.0;
    if (f <= 0.0) return -300.0;
    if (w == Weighting::A) return 20.0 * std::log10(rawA(f) / rawA(1000.0));
    return 20.0 * std::log10(rawC(f) / rawC(1000.0));
}

BiquadCascade makeWeightingFilter(Weighting w, double fs) {
    if (w == Weighting::Z) return BiquadCascade();
    const double k = 2.0 * fs;
    auto zOf = [&](double wp) { return (k - wp) / (k + wp); };  // bilinear image of the pole s = -wp
    auto prewarped = [&](double f) { return 2.0 * fs * std::tan(kPi * f / fs); };
    // f1..f3 lie far below Nyquist: pre-warp each pole at its own frequency. For the f4 low-pass pair the
    // analog pole is scaled so the bilinear magnitude equals the analog one at f_m = 8 kHz; pre-warping at
    // f4 itself would leave ~0.8 dB error at 5-8 kHz for fs = 44.1/48 kHz.
    const double fm = std::min(8000.0, 0.2 * fs);
    const double w4 = prewarped(fm) * (kF4 / fm);
    const double z1 = zOf(prewarped(kF1)), z2 = zOf(prewarped(kF2)), z3 = zOf(prewarped(kF3)), z4 = zOf(w4);
    std::vector<BiquadCoeffs> s;
    // double high-pass at f1: zeros at z = 1
    s.push_back({1.0, -2.0, 1.0, -2.0 * z1, z1 * z1});
    if (w == Weighting::A) {
        // high-pass at f2 and f3
        s.push_back({1.0, -2.0, 1.0, -(z2 + z3), z2 * z3});
    }
    // double low-pass at f4: zeros at z = -1
    s.push_back({1.0, 2.0, 1.0, -2.0 * z4, z4 * z4});
    BiquadCascade c(std::move(s));
    const double g = std::abs(c.response(1000.0, fs));
    return BiquadCascade(c.sections(), 1.0 / g);
}

Curve::Curve(std::vector<std::pair<double, double>> points) { setPoints(std::move(points)); }

void Curve::setPoints(std::vector<std::pair<double, double>> points) {
    std::erase_if(points, [](const auto& p) { return !(p.first > 0.0) || !std::isfinite(p.second); });
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.first == b.first; }),
                 points.end());
    pts_ = std::move(points);
}

double Curve::at(double f) const {
    if (pts_.empty()) return 0.0;
    if (f <= pts_.front().first) return pts_.front().second;
    if (f >= pts_.back().first) return pts_.back().second;
    auto it = std::upper_bound(pts_.begin(), pts_.end(), f, [](double v, const auto& p) { return v < p.first; });
    const auto& b = *it;
    const auto& a = *(it - 1);
    const double t = std::log(f / a.first) / std::log(b.first / a.first);
    return a.second + t * (b.second - a.second);
}

}  // namespace aether::dsp
