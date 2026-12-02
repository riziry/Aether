// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/engine/channels.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace aether::engine {

double calibrationOffsetFromSensitivity(double sensitivityMvPerPa, double fullScaleDbu, double gainDb) {
    // 1 Pa (94 dB SPL) produces `sensitivity` mV at the capsule; the converter's full scale is fullScaleDbu.
    const double volts = sensitivityMvPerPa / 1000.0 * std::pow(10.0, gainDb / 20.0);
    const double fullScaleVolts = 0.7745966692 * std::pow(10.0, fullScaleDbu / 20.0);
    const double dbfsAt94 = 20.0 * std::log10(std::max(volts, 1e-12) / fullScaleVolts);
    return 94.0 - dbfsAt94;
}

ChannelHistory::ChannelHistory(std::size_t capacity) {
    std::size_t c = 1024;
    while (c < capacity) c <<= 1;
    buf_.assign(c, 0.0f);
    cap_ = static_cast<std::int64_t>(c);
    mask_ = cap_ - 1;
}

void ChannelHistory::reset() {
    std::fill(buf_.begin(), buf_.end(), 0.0f);
    end_ = 0;
}

void ChannelHistory::write(const float* data, std::size_t n, std::size_t stride) {
    for (std::size_t i = 0; i < n; ++i) buf_[static_cast<std::size_t>((end_ + static_cast<std::int64_t>(i)) & mask_)] = data[i * stride];
    end_ += static_cast<std::int64_t>(n);
}

bool ChannelHistory::read(std::int64_t start, std::size_t n, float* out) const {
    const auto len = static_cast<std::int64_t>(n);
    if (start < begin() || start + len > end_ || len > cap_) return false;
    const std::int64_t first = std::min(len, cap_ - (start & mask_));
    std::memcpy(out, buf_.data() + (start & mask_), static_cast<std::size_t>(first) * sizeof(float));
    if (len > first) std::memcpy(out + first, buf_.data(), static_cast<std::size_t>(len - first) * sizeof(float));
    return true;
}

}  // namespace aether::engine
