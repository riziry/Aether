// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/audio/types.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace aether::audio {

struct AudioData {
    double sampleRate = 0.0;
    int channels = 0;
    std::vector<float> samples;  // interleaved
    SampleFormat sourceFormat = SampleFormat::Unknown;

    [[nodiscard]] std::size_t frames() const noexcept {
        return channels > 0 ? samples.size() / static_cast<std::size_t>(channels) : 0;
    }
    [[nodiscard]] std::vector<float> channel(int c) const;
    [[nodiscard]] std::vector<double> channelDouble(int c) const;
};

// Reads WAV (PCM 8/16/24/32-bit, IEEE float 32/64, WAVE_FORMAT_EXTENSIBLE) and AIFF/AIFF-C
// (big-endian PCM, 'sowt' little-endian PCM, 'fl32'/'fl64' float).
[[nodiscard]] std::optional<AudioData> readAudioFile(const std::filesystem::path& path, std::string* error = nullptr);

// Writes a WAV file. Supported formats: Int16, Int24, Int32, Float32 (WAVE_FORMAT_EXTENSIBLE for > 2 channels).
bool writeWavFile(const std::filesystem::path& path, const AudioData& data, SampleFormat format = SampleFormat::Float32,
                  std::string* error = nullptr);

}  // namespace aether::audio
