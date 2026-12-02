// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/averaging.hpp"

#include <cctype>
#include <string>

namespace aether::dsp {

namespace {
std::string lower(std::string_view s) {
    std::string r;
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c)) && c != '-' && c != '_')
            r.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return r;
}
}  // namespace

std::string_view averageModeName(AverageMode m) {
    switch (m) {
        case AverageMode::None: return "None";
        case AverageMode::Fifo: return "FIFO";
        case AverageMode::Exponential: return "Exponential";
        case AverageMode::Infinite: return "Infinite";
    }
    return "None";
}

std::optional<AverageMode> averageModeFromName(std::string_view s) {
    const std::string k = lower(s);
    if (k == "none" || k == "off") return AverageMode::None;
    if (k == "fifo" || k == "linear" || k == "moving") return AverageMode::Fifo;
    if (k == "exponential" || k == "exp") return AverageMode::Exponential;
    if (k == "infinite" || k == "inf" || k == "cumulative") return AverageMode::Infinite;
    return std::nullopt;
}

std::string_view traceAverageName(TraceAverageType t) {
    switch (t) {
        case TraceAverageType::Power: return "Power";
        case TraceAverageType::Linear: return "Linear";
        case TraceAverageType::Polar: return "Polar (dB)";
        case TraceAverageType::Vector: return "Complex";
        case TraceAverageType::CoherenceWeighted: return "Coherence-weighted";
    }
    return "Power";
}

std::optional<TraceAverageType> traceAverageFromName(std::string_view s) {
    const std::string k = lower(s);
    if (k == "power" || k == "rms") return TraceAverageType::Power;
    if (k == "linear" || k == "magnitude") return TraceAverageType::Linear;
    if (k == "polar" || k == "db" || k == "polar(db)") return TraceAverageType::Polar;
    if (k == "complex" || k == "vector") return TraceAverageType::Vector;
    if (k == "coherenceweighted" || k == "coherence") return TraceAverageType::CoherenceWeighted;
    return std::nullopt;
}

ResponsePoint averageResponses(std::span<const ResponsePoint> pts, TraceAverageType type) {
    ResponsePoint r;
    if (pts.empty()) return r;
    const double n = static_cast<double>(pts.size());
    double cohSum = 0.0;
    for (const auto& p : pts) cohSum += p.coherence;
    r.coherence = cohSum / n;

    switch (type) {
        case TraceAverageType::Power: {
            double ps = 0.0;
            Complex ph{};
            for (const auto& p : pts) {
                const double pw = p.magnitude * p.magnitude;
                ps += pw;
                ph += std::polar(pw, p.phase);
            }
            r.magnitude = std::sqrt(ps / n);
            r.phase = std::arg(ph);
            break;
        }
        case TraceAverageType::Linear: {
            double ms = 0.0;
            Complex ph{};
            for (const auto& p : pts) {
                ms += p.magnitude;
                ph += std::polar(p.magnitude, p.phase);
            }
            r.magnitude = ms / n;
            r.phase = std::arg(ph);
            break;
        }
        case TraceAverageType::Polar: {
            double db = 0.0;
            Complex ph{};
            for (const auto& p : pts) {
                db += amplitudeToDb(p.magnitude);
                ph += std::polar(1.0, p.phase);
            }
            r.magnitude = dbToAmplitude(db / n);
            r.phase = std::arg(ph);
            break;
        }
        case TraceAverageType::Vector: {
            Complex h{};
            for (const auto& p : pts) h += std::polar(p.magnitude, p.phase);
            h /= n;
            r.magnitude = std::abs(h);
            r.phase = std::arg(h);
            break;
        }
        case TraceAverageType::CoherenceWeighted: {
            double wsum = 0.0, db = 0.0, coh = 0.0;
            Complex ph{};
            for (const auto& p : pts) {
                const double g = std::clamp(p.coherence, 1e-4, 1.0 - 1e-4);
                const double w = g / (1.0 - g);
                wsum += w;
                db += w * amplitudeToDb(p.magnitude);
                coh += w * p.coherence;
                ph += std::polar(w, p.phase);
            }
            r.magnitude = dbToAmplitude(db / wsum);
            r.phase = std::arg(ph);
            r.coherence = coh / wsum;
            break;
        }
    }
    return r;
}

}  // namespace aether::dsp
