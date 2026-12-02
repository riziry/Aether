// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/window.hpp"

#include "aether/dsp/types.hpp"

#include <array>
#include <cctype>
#include <stdexcept>
#include <string>

namespace aether::dsp {

namespace {

std::vector<double> cosineSum(std::span<const double> a, std::size_t n, bool periodic) {
    std::vector<double> w(n);
    if (n == 1) {
        w[0] = 1.0;
        return w;
    }
    const double denom = periodic ? static_cast<double>(n) : static_cast<double>(n - 1);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = kTwoPi * static_cast<double>(i) / denom;
        double v = 0.0;
        double sign = 1.0;
        for (std::size_t k = 0; k < a.size(); ++k) {
            v += sign * a[k] * std::cos(static_cast<double>(k) * x);
            sign = -sign;
        }
        w[i] = v;
    }
    return w;
}

constexpr std::array<WindowType, 10> kAll = {
    WindowType::Rectangular, WindowType::Hann,     WindowType::Hamming, WindowType::Blackman,
    WindowType::BlackmanHarris, WindowType::Nuttall, WindowType::FlatTop, WindowType::Kaiser,
    WindowType::Tukey,       WindowType::Bartlett,
};

}  // namespace

double besselI0(double x) {
    // Power series; converges quickly for the argument range used by windows (|x| < 50).
    double sum = 1.0;
    double term = 1.0;
    const double q = x * x / 4.0;
    for (int k = 1; k < 500; ++k) {
        term *= q / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}

std::vector<double> makeWindow(WindowType type, std::size_t n, double param, bool periodic) {
    if (n == 0) throw std::invalid_argument("window length must be > 0");
    switch (type) {
        case WindowType::Rectangular: return std::vector<double>(n, 1.0);
        case WindowType::Hann: {
            constexpr double a[] = {0.5, 0.5};
            return cosineSum(a, n, periodic);
        }
        case WindowType::Hamming: {
            constexpr double a[] = {0.54, 0.46};
            return cosineSum(a, n, periodic);
        }
        case WindowType::Blackman: {
            constexpr double a[] = {0.42, 0.5, 0.08};
            return cosineSum(a, n, periodic);
        }
        case WindowType::BlackmanHarris: {
            constexpr double a[] = {0.35875, 0.48829, 0.14128, 0.01168};
            return cosineSum(a, n, periodic);
        }
        case WindowType::Nuttall: {
            constexpr double a[] = {0.3635819, 0.4891775, 0.1365995, 0.0106411};
            return cosineSum(a, n, periodic);
        }
        case WindowType::FlatTop: {
            constexpr double a[] = {0.21557895, 0.41663158, 0.277263158, 0.083578947, 0.006947368};
            return cosineSum(a, n, periodic);
        }
        case WindowType::Kaiser: {
            const double beta = param >= 0.0 ? param : 9.0;
            std::vector<double> w(n);
            const double denom = periodic ? static_cast<double>(n) : static_cast<double>(n > 1 ? n - 1 : 1);
            const double i0b = besselI0(beta);
            for (std::size_t i = 0; i < n; ++i) {
                const double r = 2.0 * static_cast<double>(i) / denom - 1.0;
                w[i] = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
            }
            return w;
        }
        case WindowType::Tukey: {
            const double alpha = std::clamp(param >= 0.0 ? param : 0.25, 0.0, 1.0);
            std::vector<double> w(n, 1.0);
            if (alpha <= 0.0 || n == 1) return w;
            const double denom = periodic ? static_cast<double>(n) : static_cast<double>(n - 1);
            const double edge = alpha * denom / 2.0;
            for (std::size_t i = 0; i < n; ++i) {
                const double x = static_cast<double>(i);
                if (x < edge)
                    w[i] = 0.5 * (1.0 - std::cos(kPi * x / edge));
                else if (x > denom - edge)
                    w[i] = 0.5 * (1.0 - std::cos(kPi * (denom - x) / edge));
            }
            return w;
        }
        case WindowType::Bartlett: {
            std::vector<double> w(n);
            const double denom = periodic ? static_cast<double>(n) : static_cast<double>(n > 1 ? n - 1 : 1);
            for (std::size_t i = 0; i < n; ++i) w[i] = 1.0 - std::abs(2.0 * static_cast<double>(i) / denom - 1.0);
            return w;
        }
    }
    throw std::invalid_argument("unknown window type");
}

WindowProperties windowProperties(std::span<const double> w) {
    WindowProperties p;
    if (w.empty()) return p;
    for (double v : w) {
        p.sum += v;
        p.sumSquares += v * v;
    }
    const auto n = static_cast<double>(w.size());
    p.coherentGain = p.sum / n;
    p.powerGain = p.sumSquares / n;
    p.enbwBins = p.sum != 0.0 ? n * p.sumSquares / (p.sum * p.sum) : 0.0;
    return p;
}

std::string_view windowName(WindowType type) {
    switch (type) {
        case WindowType::Rectangular: return "Rectangular";
        case WindowType::Hann: return "Hann";
        case WindowType::Hamming: return "Hamming";
        case WindowType::Blackman: return "Blackman";
        case WindowType::BlackmanHarris: return "Blackman-Harris";
        case WindowType::Nuttall: return "Nuttall";
        case WindowType::FlatTop: return "Flat Top";
        case WindowType::Kaiser: return "Kaiser";
        case WindowType::Tukey: return "Tukey";
        case WindowType::Bartlett: return "Bartlett";
    }
    return "Unknown";
}

std::optional<WindowType> windowFromName(std::string_view name) {
    auto norm = [](std::string_view s) {
        std::string r;
        for (char c : s)
            if (std::isalnum(static_cast<unsigned char>(c))) r.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        return r;
    };
    const std::string key = norm(name);
    for (WindowType t : kAll)
        if (norm(windowName(t)) == key) return t;
    if (key == "hanning") return WindowType::Hann;
    if (key == "rect" || key == "none" || key == "uniform") return WindowType::Rectangular;
    if (key == "triangular") return WindowType::Bartlett;
    return std::nullopt;
}

std::span<const WindowType> allWindowTypes() { return kAll; }

}  // namespace aether::dsp
