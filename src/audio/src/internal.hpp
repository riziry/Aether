// SPDX-License-Identifier: GPL-3.0-or-later
// Private helpers shared by the audio backends.
#pragma once

#include "aether/audio/backend.hpp"

#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace aether::audio {

[[nodiscard]] std::int64_t systemTime100ns() noexcept;

void convertToFloat(const void* src, SampleFormat f, float* dst, std::size_t samples) noexcept;
void convertFromFloat(const float* src, SampleFormat f, void* dst, std::size_t samples) noexcept;
[[nodiscard]] std::size_t bytesPerSample(SampleFormat f) noexcept;

#ifdef _WIN32
[[nodiscard]] std::unique_ptr<AudioBackend> createWasapiBackend();
#endif
#ifdef AETHER_HAVE_RTAUDIO
[[nodiscard]] std::vector<std::unique_ptr<AudioBackend>> createRtAudioBackends();
#endif
[[nodiscard]] std::unique_ptr<AudioBackend> createFileBackend();

}  // namespace aether::audio
