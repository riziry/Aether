// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/audio/audio_file.hpp"

#include "internal.hpp"

#include <cmath>
#include <cstring>
#include <fstream>

namespace aether::audio {

std::vector<float> AudioData::channel(int c) const {
    std::vector<float> r(frames());
    for (std::size_t i = 0; i < r.size(); ++i) r[i] = samples[i * static_cast<std::size_t>(channels) + static_cast<std::size_t>(c)];
    return r;
}

std::vector<double> AudioData::channelDouble(int c) const {
    std::vector<double> r(frames());
    for (std::size_t i = 0; i < r.size(); ++i) r[i] = samples[i * static_cast<std::size_t>(channels) + static_cast<std::size_t>(c)];
    return r;
}

namespace {

std::uint16_t le16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] | p[1] << 8); }
std::uint32_t le32(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8 | static_cast<std::uint32_t>(p[2]) << 16 |
           static_cast<std::uint32_t>(p[3]) << 24;
}
std::uint16_t be16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] << 8 | p[1]); }
std::uint32_t be32(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0]) << 24 | static_cast<std::uint32_t>(p[1]) << 16 | static_cast<std::uint32_t>(p[2]) << 8 |
           static_cast<std::uint32_t>(p[3]);
}

double extended80(const unsigned char* p) {
    const int expon = ((p[0] & 0x7F) << 8) | p[1];
    std::uint64_t mant = 0;
    for (int i = 0; i < 8; ++i) mant = (mant << 8) | p[2 + i];
    if (expon == 0 && mant == 0) return 0.0;
    const double f = std::ldexp(static_cast<double>(mant), expon - 16383 - 63);
    return (p[0] & 0x80) ? -f : f;
}

bool fail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

// Converts n interleaved samples of the given integer/float layout (endianness handled) to float.
void decode(const unsigned char* src, std::size_t n, int bits, bool isFloat, bool bigEndian, float* dst) {
    const int bytes = bits / 8;
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char* p = src + i * static_cast<std::size_t>(bytes);
        unsigned char tmp[8];
        for (int b = 0; b < bytes; ++b) tmp[b] = bigEndian ? p[bytes - 1 - b] : p[b];  // to little-endian
        if (isFloat) {
            if (bytes == 4) {
                float v;
                std::memcpy(&v, tmp, 4);
                dst[i] = v;
            } else {
                double v;
                std::memcpy(&v, tmp, 8);
                dst[i] = static_cast<float>(v);
            }
            continue;
        }
        switch (bytes) {
            case 1: dst[i] = bigEndian ? static_cast<float>(static_cast<std::int8_t>(tmp[0])) / 128.0f
                                       : (static_cast<float>(tmp[0]) - 128.0f) / 128.0f;  // WAV 8-bit is unsigned
                break;
            case 2: {
                std::int16_t v;
                std::memcpy(&v, tmp, 2);
                dst[i] = static_cast<float>(v) / 32768.0f;
                break;
            }
            case 3: {
                const auto v = static_cast<std::int32_t>(static_cast<std::uint32_t>(tmp[0]) << 8 | static_cast<std::uint32_t>(tmp[1]) << 16 |
                                                         static_cast<std::uint32_t>(tmp[2]) << 24);
                dst[i] = static_cast<float>(static_cast<double>(v) / 2147483648.0);
                break;
            }
            case 4: {
                std::int32_t v;
                std::memcpy(&v, tmp, 4);
                dst[i] = static_cast<float>(static_cast<double>(v) / 2147483648.0);
                break;
            }
            default: dst[i] = 0.0f;
        }
    }
}

SampleFormat formatOf(int bits, bool isFloat) {
    if (isFloat) return bits == 64 ? SampleFormat::Float64 : SampleFormat::Float32;
    switch (bits) {
        case 16: return SampleFormat::Int16;
        case 24: return SampleFormat::Int24;
        case 32: return SampleFormat::Int32;
        default: return SampleFormat::Unknown;
    }
}

std::optional<AudioData> parseWav(const std::vector<unsigned char>& f, std::string* error) {
    std::size_t pos = 12;
    int channels = 0, bits = 0;
    bool isFloat = false, haveFmt = false;
    double rate = 0.0;
    while (pos + 8 <= f.size()) {
        const unsigned char* c = f.data() + pos;
        const std::uint32_t size = le32(c + 4);
        const std::size_t body = pos + 8;
        if (std::memcmp(c, "fmt ", 4) == 0 && body + 16 <= f.size()) {
            const std::uint16_t tag = le16(f.data() + body);
            channels = le16(f.data() + body + 2);
            rate = le32(f.data() + body + 4);
            bits = le16(f.data() + body + 14);
            isFloat = tag == 3;
            if (tag == 0xFFFE && size >= 40 && body + 40 <= f.size()) {
                const std::uint32_t sub = le32(f.data() + body + 24);  // first 4 bytes of SubFormat GUID
                isFloat = sub == 3;
                if (sub != 1 && sub != 3) {
                    fail(error, "unsupported WAVE_FORMAT_EXTENSIBLE sub-format");
                    return std::nullopt;
                }
            } else if (tag != 1 && tag != 3) {
                fail(error, "unsupported WAV encoding (compressed formats are not supported)");
                return std::nullopt;
            }
            haveFmt = true;
        } else if (std::memcmp(c, "data", 4) == 0) {
            if (!haveFmt || channels <= 0 || bits % 8 != 0 || bits < 8 || bits > 64) {
                fail(error, "invalid or missing WAV fmt chunk");
                return std::nullopt;
            }
            std::size_t avail = std::min<std::size_t>(size, f.size() - body);
            const std::size_t frameBytes = static_cast<std::size_t>(channels) * static_cast<std::size_t>(bits / 8);
            const std::size_t frames = avail / frameBytes;
            AudioData d;
            d.sampleRate = rate;
            d.channels = channels;
            d.sourceFormat = formatOf(bits, isFloat);
            d.samples.resize(frames * static_cast<std::size_t>(channels));
            decode(f.data() + body, d.samples.size(), bits, isFloat, false, d.samples.data());
            return d;
        }
        pos = body + size + (size & 1u);
    }
    fail(error, "WAV file has no data chunk");
    return std::nullopt;
}

std::optional<AudioData> parseAiff(const std::vector<unsigned char>& f, bool aifc, std::string* error) {
    std::size_t pos = 12;
    int channels = 0, bits = 0;
    std::uint32_t frames = 0;
    double rate = 0.0;
    bool isFloat = false, littleEndian = false, haveComm = false;
    while (pos + 8 <= f.size()) {
        const unsigned char* c = f.data() + pos;
        const std::uint32_t size = be32(c + 4);
        const std::size_t body = pos + 8;
        if (std::memcmp(c, "COMM", 4) == 0 && body + 18 <= f.size()) {
            channels = be16(f.data() + body);
            frames = be32(f.data() + body + 2);
            bits = be16(f.data() + body + 6);
            rate = extended80(f.data() + body + 8);
            if (aifc && body + 22 <= f.size()) {
                const unsigned char* t = f.data() + body + 18;
                if (std::memcmp(t, "NONE", 4) == 0 || std::memcmp(t, "twos", 4) == 0) {
                } else if (std::memcmp(t, "sowt", 4) == 0) {
                    littleEndian = true;
                } else if (std::memcmp(t, "fl32", 4) == 0 || std::memcmp(t, "FL32", 4) == 0) {
                    isFloat = true;
                    bits = 32;
                } else if (std::memcmp(t, "fl64", 4) == 0 || std::memcmp(t, "FL64", 4) == 0) {
                    isFloat = true;
                    bits = 64;
                } else {
                    fail(error, "unsupported AIFF-C compression type");
                    return std::nullopt;
                }
            }
            haveComm = true;
        } else if (std::memcmp(c, "SSND", 4) == 0) {
            if (!haveComm || channels <= 0 || bits <= 0) {
                fail(error, "AIFF file has no valid COMM chunk");
                return std::nullopt;
            }
            const std::uint32_t offset = be32(f.data() + body);
            const std::size_t start = body + 8 + offset;
            const int bytes = (bits + 7) / 8;
            const std::size_t frameBytes = static_cast<std::size_t>(channels) * static_cast<std::size_t>(bytes);
            const std::size_t avail = start < f.size() ? (f.size() - start) / frameBytes : 0;
            const std::size_t n = std::min<std::size_t>(frames, avail);
            AudioData d;
            d.sampleRate = rate;
            d.channels = channels;
            d.sourceFormat = formatOf(bytes * 8, isFloat);
            d.samples.resize(n * static_cast<std::size_t>(channels));
            decode(f.data() + start, d.samples.size(), bytes * 8, isFloat, !littleEndian, d.samples.data());
            return d;
        }
        pos = body + size + (size & 1u);
    }
    fail(error, "AIFF file has no SSND chunk");
    return std::nullopt;
}

void put16(std::vector<unsigned char>& v, std::uint16_t x) {
    v.push_back(static_cast<unsigned char>(x & 0xFF));
    v.push_back(static_cast<unsigned char>(x >> 8));
}
void put32(std::vector<unsigned char>& v, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<unsigned char>((x >> (8 * i)) & 0xFF));
}

}  // namespace

std::optional<AudioData> readAudioFile(const std::filesystem::path& path, std::string* error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        fail(error, "cannot open " + path.string());
        return std::nullopt;
    }
    std::vector<unsigned char> f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (f.size() < 12) {
        fail(error, "file too short");
        return std::nullopt;
    }
    if (std::memcmp(f.data(), "RIFF", 4) == 0 && std::memcmp(f.data() + 8, "WAVE", 4) == 0) return parseWav(f, error);
    if (std::memcmp(f.data(), "FORM", 4) == 0 && std::memcmp(f.data() + 8, "AIFF", 4) == 0) return parseAiff(f, false, error);
    if (std::memcmp(f.data(), "FORM", 4) == 0 && std::memcmp(f.data() + 8, "AIFC", 4) == 0) return parseAiff(f, true, error);
    if (std::memcmp(f.data(), "RF64", 4) == 0) fail(error, "RF64 (>4 GB WAV) files are not supported");
    else fail(error, "not a WAV or AIFF file");
    return std::nullopt;
}

bool writeWavFile(const std::filesystem::path& path, const AudioData& d, SampleFormat format, std::string* error) {
    if (d.channels <= 0 || d.sampleRate <= 0) return fail(error, "invalid audio data");
    if (format == SampleFormat::Int24In32) format = SampleFormat::Int32;
    if (format == SampleFormat::Unknown || format == SampleFormat::Float64) format = SampleFormat::Float32;
    const std::size_t bps = bytesPerSample(format);
    const bool isFloat = format == SampleFormat::Float32;
    const bool extensible = d.channels > 2 || bps > 2;
    const std::uint64_t dataBytes = d.samples.size() * bps;
    if (dataBytes > 0xFFFFFFF0ull - 80) return fail(error, "audio too long for a WAV file");

    std::vector<unsigned char> h;
    h.insert(h.end(), {'R', 'I', 'F', 'F'});
    put32(h, 0);  // patched below
    h.insert(h.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    put32(h, extensible ? 40 : 16);
    put16(h, extensible ? 0xFFFE : (isFloat ? 3 : 1));
    put16(h, static_cast<std::uint16_t>(d.channels));
    put32(h, static_cast<std::uint32_t>(std::lround(d.sampleRate)));
    put32(h, static_cast<std::uint32_t>(std::lround(d.sampleRate) * d.channels * static_cast<long>(bps)));
    put16(h, static_cast<std::uint16_t>(d.channels * static_cast<int>(bps)));
    put16(h, static_cast<std::uint16_t>(bps * 8));
    if (extensible) {
        put16(h, 22);
        put16(h, static_cast<std::uint16_t>(bps * 8));  // valid bits
        put32(h, 0);                                     // channel mask: unspecified
        put32(h, isFloat ? 3u : 1u);                     // SubFormat GUID {0000000x-0000-0010-8000-00aa00389b71}
        h.insert(h.end(), {0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71});
    }
    h.insert(h.end(), {'d', 'a', 't', 'a'});
    put32(h, static_cast<std::uint32_t>(dataBytes));
    const std::uint32_t riff = static_cast<std::uint32_t>(h.size() - 8 + dataBytes + (dataBytes & 1u));
    for (int i = 0; i < 4; ++i) h[4 + static_cast<std::size_t>(i)] = static_cast<unsigned char>((riff >> (8 * i)) & 0xFF);

    std::vector<unsigned char> body(static_cast<std::size_t>(dataBytes));
    convertFromFloat(d.samples.data(), format, body.data(), d.samples.size());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return fail(error, "cannot write " + path.string());
    out.write(reinterpret_cast<const char*>(h.data()), static_cast<std::streamsize>(h.size()));
    out.write(reinterpret_cast<const char*>(body.data()), static_cast<std::streamsize>(body.size()));
    if (dataBytes & 1u) out.put('\0');
    if (!out) return fail(error, "write failed for " + path.string());
    return true;
}

}  // namespace aether::audio
