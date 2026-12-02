// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <span>
#include <vector>

namespace aether::dsp {

// Offline band-limited sample-rate conversion: Kaiser-windowed sinc (beta 9, 32 zero crossings per side,
// cutoff at 0.97 of the lower Nyquist frequency), evaluated from an interpolated kernel table.
// Not for use on the audio thread.
[[nodiscard]] std::vector<float> resample(std::span<const float> in, double fsIn, double fsOut);

}  // namespace aether::dsp
