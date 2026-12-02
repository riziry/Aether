// SPDX-License-Identifier: GPL-3.0-or-later
// AETHER - acoustic measurement platform
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>

namespace aether::dsp {

using Real = double;
using Complex = std::complex<double>;

inline constexpr double kPi = std::numbers::pi;
inline constexpr double kTwoPi = 2.0 * std::numbers::pi;

// Lower bound used before taking logarithms of power quantities (-300 dB).
inline constexpr double kMinPower = 1e-30;

// Level convention used throughout AETHER (AES17):
// a full-scale sine wave (peak amplitude 1.0) has a mean square of 0.5 and reads 0 dBFS.
// All RMS levels in dBFS are therefore 10*log10(meanSquare / 0.5).
inline constexpr double kFullScaleSineMeanSquare = 0.5;
inline constexpr double kDbfsRmsOffset = 3.010299956639812;  // 10*log10(2)

[[nodiscard]] inline double powerToDb(double p) noexcept { return 10.0 * std::log10(std::max(p, kMinPower)); }
[[nodiscard]] inline double amplitudeToDb(double a) noexcept { return 20.0 * std::log10(std::max(std::abs(a), 1e-15)); }
[[nodiscard]] inline double dbToPower(double db) noexcept { return std::pow(10.0, db / 10.0); }
[[nodiscard]] inline double dbToAmplitude(double db) noexcept { return std::pow(10.0, db / 20.0); }

// Mean square of a full-scale-referenced signal -> dBFS (AES17 RMS convention).
[[nodiscard]] inline double meanSquareToDbfs(double ms) noexcept { return powerToDb(ms) + kDbfsRmsOffset; }
[[nodiscard]] inline double dbfsToMeanSquare(double dbfs) noexcept { return dbToPower(dbfs - kDbfsRmsOffset); }
// Peak amplitude -> peak level in the same RMS-referenced dB scale (a sine peak sits 3.01 dB above its RMS level).
[[nodiscard]] inline double peakToDbfs(double peak) noexcept { return amplitudeToDb(peak) + kDbfsRmsOffset; }

[[nodiscard]] inline double radToDeg(double r) noexcept { return r * (180.0 / kPi); }
[[nodiscard]] inline double degToRad(double d) noexcept { return d * (kPi / 180.0); }

// Wrap an angle in radians to (-pi, pi].
[[nodiscard]] inline double wrapPhase(double r) noexcept {
    r = std::remainder(r, kTwoPi);
    return r <= -kPi ? r + kTwoPi : r;
}

}  // namespace aether::dsp
