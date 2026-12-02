// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace aether::data {

// SHA-256 (FIPS 180-4). Used for the tamper-evident hash chain of SPL logs.
class Sha256 {
public:
    Sha256();
    void update(const void* data, std::size_t n);
    void update(std::string_view s) { update(s.data(), s.size()); }
    std::array<std::uint8_t, 32> finish();
    [[nodiscard]] static std::string hex(std::string_view s);

private:
    void block(const std::uint8_t* p);
    std::array<std::uint32_t, 8> h_{};
    std::array<std::uint8_t, 64> buf_{};
    std::size_t len_ = 0;
    std::uint64_t total_ = 0;
};

}  // namespace aether::data
