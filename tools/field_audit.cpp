// SPDX-License-Identifier: GPL-3.0-or-later
// Field-audit harness: reproducible simulated scenarios with known answers. Every scenario prints what AETHER
// actually reports. "SIMULATED" = synthetic signals; nothing here is a physical-hardware result.
#include "aether/audio/file_backend.hpp"
#include "aether/audio/ring_buffer.hpp"
#include "aether/dsp/biquad.hpp"
#include "aether/dsp/delay.hpp"
#include "aether/dsp/generator.hpp"
#include "aether/dsp/ir.hpp"
#include "aether/dsp/octave.hpp"
#include "aether/dsp/random.hpp"
#include "aether/dsp/resample.hpp"
#include "aether/dsp/spectrum.hpp"
#include "aether/dsp/spl.hpp"
#include "aether/dsp/transfer.hpp"
#include "aether/engine/audio_engine.hpp"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <format>
#include <mutex>
#include <numeric>
#include <thread>

using namespace aether;
using Clock = std::chrono::steady_clock;
constexpr double kFs = 48000.0;

namespace {

void out(const std::string& s) { std::fputs(s.c_str(), stdout); std::fflush(stdout); }

std::vector<double> pink(std::size_t n, std::uint64_t seed, double dbfs = -20.0) {
    dsp::SignalSpec s;
    s.type = dsp::SignalType::PinkNoise;
    s.levelDbfs = dbfs;
    auto src = dsp::makeSignalSource(s, kFs, seed);
    std::vector<float> f(n);
    src->render(f.data(), n);
    return {f.begin(), f.end()};
}

std::vector<double> noise(std::size_t n, std::uint64_t seed, double rms) {
    dsp::Random r(seed);
    std::vector<double> x(n);
    for (auto& v : x) v = r.gaussian() * rms;
    return x;
}

std::vector<double> delayed(const std::vector<double>& x, std::size_t d, double gain = 1.0) {
    std::vector<double> y(x.size(), 0.0);
    for (std::size_t i = 0; i + d < x.size(); ++i) y[i + d] = gain * x[i];
    return y;
}

std::vector<double> filtered(const std::vector<double>& x, dsp::BiquadCascade f) {
    std::vector<double> y(x.size());
    f.reset();
    f.process(x.data(), y.data(), x.size());
    return y;
}

// RBJ cookbook peaking / shelving biquads
dsp::BiquadCoeffs peaking(double f0, double gainDb, double q) {
    const double A = std::pow(10.0, gainDb / 40.0), w = dsp::kTwoPi * f0 / kFs, alpha = std::sin(w) / (2 * q);
    const double a0 = 1 + alpha / A;
    return {(1 + alpha * A) / a0, -2 * std::cos(w) / a0, (1 - alpha * A) / a0, -2 * std::cos(w) / a0, (1 - alpha / A) / a0};
}
dsp::BiquadCoeffs shelf(double f0, double gainDb, bool high) {
    const double A = std::pow(10.0, gainDb / 40.0), w = dsp::kTwoPi * f0 / kFs, alpha = std::sin(w) / 2 * std::sqrt(2.0);
    const double c = std::cos(w), s2 = 2 * std::sqrt(A) * alpha;
    if (!high) {
        const double a0 = (A + 1) + (A - 1) * c + s2;
        return {A * ((A + 1) - (A - 1) * c + s2) / a0, 2 * A * ((A - 1) - (A + 1) * c) / a0, A * ((A + 1) - (A - 1) * c - s2) / a0,
                -2 * ((A - 1) + (A + 1) * c) / a0, ((A + 1) + (A - 1) * c - s2) / a0};
    }
    const double a0 = (A + 1) - (A - 1) * c + s2;
    return {A * ((A + 1) + (A - 1) * c + s2) / a0, -2 * A * ((A - 1) + (A + 1) * c) / a0, A * ((A + 1) + (A - 1) * c - s2) / a0,
            2 * ((A - 1) - (A + 1) * c) / a0, ((A + 1) - (A - 1) * c - s2) / a0};
}

// Offline TF exactly as the engine computes it (fixed FFT or MTW, Hann, 50 % overlap, given averaging).
dsp::TransferCurves offlineTf(const std::vector<double>& x, const std::vector<double>& y, std::size_t fft, bool mtw,
                              dsp::AverageMode mode, std::size_t frames, double smooth = 0.0, double* cpuMsPerSecond = nullptr) {
    std::vector<float> xf(x.begin(), x.end()), yf(y.begin(), y.end());
    dsp::TransferSpectra s;
    const auto t0 = Clock::now();
    auto run = [&](std::size_t n, std::size_t kLo, std::size_t kHi, std::size_t fifo) {
        dsp::TransferAccumulator acc;
        acc.configure(n, dsp::WindowType::Hann, mode, fifo, 1.0, dsp::TfAveraging::Vector);
        for (std::size_t e = n; e <= yf.size(); e += n / 2) acc.addFrame(xf.data() + e - n, yf.data() + e - n);
        acc.appendSpectra(kLo, kHi, kFs, s);
    };
    if (mtw) {
        const auto w = dsp::designMultiTimeWindows(kFs);
        for (const auto& m : w) run(m.fftSize, m.kLo, m.kHi, std::max<std::size_t>(1, frames * w.front().fftSize / m.fftSize));
    } else {
        run(fft, 1, fft / 2 + 1, frames);
    }
    if (cpuMsPerSecond)
        *cpuMsPerSecond = std::chrono::duration<double, std::milli>(Clock::now() - t0).count() / (static_cast<double>(x.size()) / kFs);
    dsp::TransferCurves c;
    dsp::deriveTransfer(s, {smooth, 0.0, false}, c);
    return c;
}

template <class V>
double at(const dsp::TransferCurves& c, const V& v, double f) {
    auto it = std::lower_bound(c.freq.begin(), c.freq.end(), f);
    if (it == c.freq.end()) --it;
    return static_cast<double>(v[static_cast<std::size_t>(it - c.freq.begin())]);
}

// ------------------------------------------------------------------------------------------------
// Virtual-cable rig through the real engine. ch0 = reference (unless cut), ch1 = gain * delayed(signal) + noise.
// Fractional resampler used to emulate a second, unsynchronised device clock: 64-tap Kaiser-windowed sinc
// (beta 9, cut-off 0.96 x Nyquist) with a 2048-phase table. Flat within 0.01 dB to 20 kHz at 48 kHz.
struct Resampler {
    static constexpr int kHalf = 32, kPhases = 2048;
    std::vector<float> table = std::vector<float>(static_cast<std::size_t>(kPhases + 1) * 2 * kHalf);
    std::vector<float> hist;  // A samples [base, base + hist.size())
    std::int64_t base = 0;
    double pos = kHalf;  // next A position to evaluate
    double step = 1.0;
    explicit Resampler(double ppm) : step(1.0 / (1.0 + ppm * 1e-6)) {
        auto bessel0 = [](double x) {
            double s = 1, t = 1;
            for (int k = 1; k < 30; ++k) {
                t *= (x / (2 * k)) * (x / (2 * k));
                s += t;
            }
            return s;
        };
        const double beta = 9.0, cut = 0.96;
        for (int p = 0; p <= kPhases; ++p) {
            const double frac = static_cast<double>(p) / kPhases;
            for (int j = 0; j < 2 * kHalf; ++j) {
                const double x = static_cast<double>(j - kHalf + 1) - frac;  // tap at A index floor(pos) + j - kHalf + 1
                const double r = x / kHalf;
                const double w = std::abs(r) >= 1.0 ? 0.0 : bessel0(beta * std::sqrt(1.0 - r * r)) / bessel0(beta);
                const double s = x == 0.0 ? 1.0 : std::sin(dsp::kPi * cut * x) / (dsp::kPi * cut * x);
                table[static_cast<std::size_t>(p) * 2 * kHalf + static_cast<std::size_t>(j)] = static_cast<float>(cut * s * w);
            }
        }
    }
};

// Per-block output peaks seen on the cable (written by the output thread only).
struct PeakLog {
    std::vector<float> peak = std::vector<float>(1u << 16, 0.0f);
    std::atomic<std::size_t> n{0};
    float at(std::size_t i) const { return peak[i % peak.size()]; }
};

struct Rig {
    std::unique_ptr<engine::AudioEngine> eng;
    audio::FileBackend* fb = nullptr;
    engine::ChannelId ref = -1, meas = -1;
    int gen = 0;
    std::shared_ptr<std::atomic<bool>> cutRef = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<PeakLog> peaks = std::make_shared<PeakLog>();
    Rig(std::size_t delay, double gain, double noiseDb) {
        auto fbOwned = std::make_unique<audio::FileBackend>();
        fb = fbOwned.get();
        auto line = std::make_shared<std::vector<float>>(delay + 1, 0.0f);
        auto pos = std::make_shared<std::size_t>(0);
        auto rng = std::make_shared<dsp::Random>(99);
        const double nrms = dsp::dbToAmplitude(noiseDb) / std::sqrt(2.0);
        auto cut = cutRef;
        auto pk = peaks;
        fb->createLoopback("rig", 2, kFs, [=](float* b, std::size_t frames, int ch) {
            float blockPeak = 0.0f;
            for (std::size_t i = 0; i < frames; ++i) blockPeak = std::max(blockPeak, std::abs(b[i * 2]));
            pk->peak[pk->n.load() % pk->peak.size()] = blockPeak;
            pk->n.fetch_add(1);
            for (std::size_t i = 0; i < frames; ++i) {
                const float x = b[i * 2];
                (*line)[*pos] = x;
                const float y = (*line)[(*pos + 1) % (delay + 1)];
                *pos = (*pos + 1) % (delay + 1);
                b[i * 2 + 1] = static_cast<float>(gain * y + rng->gaussian() * nrms);
                if (cut->load()) b[i * 2] = 0.0f;
            }
        });
        auto sys = std::make_unique<audio::AudioSystem>();
        sys->addBackend(std::move(fbOwned));
        eng = std::make_unique<engine::AudioEngine>(std::move(sys));
        audio::StreamConfig c;
        c.deviceId = "loopback:rig";
        c.sampleRate = kFs;
        c.bufferFrames = 256;
        std::string err;
        eng->openOutput(c, &err);
        eng->openInput(c, &err);
        ref = *eng->findChannel("loopback:rig#0");
        meas = *eng->findChannel("loopback:rig#1");
        engine::GeneratorSettings gs;
        gs.outputDeviceId = "loopback:rig";
        gs.routes = {{0, 0.0, true}};
        gs.signal.type = dsp::SignalType::PinkNoise;
        gs.signal.levelDbfs = -20.0;
        gs.fadeInMs = 20.0;
        gen = eng->addGenerator(gs);
        eng->enableGenerator(gen, &err);
    }
};

void sleepS(double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); }

struct Stats {
    double mean = 0, maxAbs = 0, min = 1e9;
};
template <class V>
Stats stats(const dsp::TransferCurves& c, const V& v, double f0, double f1, double ref = 0.0) {
    Stats s;
    int n = 0;
    for (std::size_t i = 0; i < c.freq.size(); ++i) {
        if (c.freq[i] < f0 || c.freq[i] > f1) continue;
        const double x = static_cast<double>(v[i]);
        s.mean += x;
        s.maxAbs = std::max(s.maxAbs, std::abs(x - ref));
        s.min = std::min(s.min, x);
        ++n;
    }
    if (n) s.mean /= n;
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string only = argc > 1 ? argv[1] : "";
    auto want = [&](const char* id) { return only.empty() || only == id; };
    out("AETHER field-audit harness (SIMULATED signals; no physical hardware)\n\n");

    if (want("S1")) {  // ---------------------------------------------------------------------------
        out("S1 Direct loopback through the engine (virtual cable, gain 1, no delay, -100 dBFS noise), MTW, FIFO 8\n");
        Rig rig(0, 1.0, -100.0);
        engine::TransferConfig tc;
        tc.reference = rig.ref;
        tc.measurement = rig.meas;
        auto tf = rig.eng->addTransferEngine("S1", tc);
        sleepS(4.0);
        auto r = tf->result();
        if (!r) out("   no result\n");
        else {
            dsp::TransferCurves c;
            c.freq = r->freq;
            std::vector<float> mag(r->magnitudeDb), ph(r->phaseDeg), coh(r->coherence);
            const auto m = stats(c, mag, 30, 16000), p = stats(c, ph, 30, 16000), k = stats(c, coh, 30, 16000);
            out(std::format("   magnitude max|err| {:.3f} dB, phase max|err| {:.2f} deg, coherence min {:.4f} ({} points)\n\n", m.maxAbs,
                            p.maxAbs, k.min, r->freq.size()));
        }
    }

    if (want("S2")) {  // ---------------------------------------------------------------------------
        out("S2 Delay finder: pink noise, known delay + -6 dB reflection at +3 ms + noise -30 dB (default 100 Hz-10 kHz, 1 s search)\n");
        const auto x = pink(static_cast<std::size_t>(kFs * 4), 1);
        for (double ms : {1.0, 5.0, 10.0, 20.0, 50.0, 300.0, 1200.0}) {
            const auto d = static_cast<std::size_t>(ms * kFs / 1000.0);
            auto y = delayed(x, d);
            const auto r = delayed(x, d + 144, 0.5);
            const auto n = noise(x.size(), 5, 0.1 * dsp::dbToAmplitude(-30.0));
            for (std::size_t i = 0; i < y.size(); ++i) y[i] += r[i] + n[i];
            const auto e = dsp::findDelay(std::span<const double>(x), std::span<const double>(y), kFs);
            out(std::format("   true {:7.2f} ms -> found {:8.3f} ms  conf {:.2f}  valid {}\n", ms, e.delaySeconds * 1000, e.confidence, e.valid));
        }
        out("\n");
    }

    if (want("S3")) {  // ---------------------------------------------------------------------------
        out("S3 Known EQ (peak +6 dB 1 kHz Q2, low shelf +4 dB 100 Hz, high shelf -6 dB 8 kHz), offline TF\n");
        dsp::BiquadCascade eq({peaking(1000, 6, 2), shelf(100, 4, false), shelf(8000, -6, true)});
        const auto x = pink(static_cast<std::size_t>(kFs * 8), 2);
        const auto y = filtered(x, eq);
        for (bool mtw : {false, true}) {
            const auto c = offlineTf(x, y, 16384, mtw, dsp::AverageMode::Infinite, 1);
            double me = 0, pe = 0;
            for (std::size_t i = 0; i < c.freq.size(); ++i) {
                if (c.freq[i] < 30 || c.freq[i] > 16000) continue;
                const auto h = eq.response(c.freq[i], kFs);
                me = std::max(me, std::abs(c.magnitudeDb[i] - dsp::amplitudeToDb(std::abs(h))));
                pe = std::max(pe, std::abs(dsp::radToDeg(dsp::wrapPhase(dsp::degToRad(c.phaseDeg[i]) - std::arg(h)))));
            }
            out(std::format("   {}: max magnitude error {:.3f} dB, max phase error {:.2f} deg (30 Hz-16 kHz)\n", mtw ? "MTW      " : "FFT 16K  ", me, pe));
        }
        out("\n");
    }

    if (want("S4")) {  // ---------------------------------------------------------------------------
        out("S4 Low coherence: flat system + uncorrelated noise on the measurement, FFT 8K, FIFO 8 frames\n");
        const auto x = noise(static_cast<std::size_t>(kFs * 6), 3, 0.1);
        for (double snr : {30.0, 10.0, 0.0, -10.0}) {
            auto y = x;
            const auto n = noise(x.size(), 4, 0.1 * dsp::dbToAmplitude(-snr));
            for (std::size_t i = 0; i < y.size(); ++i) y[i] += n[i];
            const auto c = offlineTf(x, y, 8192, false, dsp::AverageMode::Fifo, 8);
            const auto m = stats(c, c.magnitudeDb, 100, 10000), k = stats(c, c.coherence, 100, 10000);
            const double g = dsp::dbToPower(snr) / (1 + dsp::dbToPower(snr));
            out(std::format("   SNR {:5.1f} dB: coherence mean {:.3f} (theory {:.3f}), magnitude mean {:+.2f} dB, max|err| {:.2f} dB\n", snr, k.mean, g, m.mean,
                            m.maxAbs));
        }
        out("\n");
    }

    if (want("S5")) {  // ---------------------------------------------------------------------------
        out("S5 LF resolution: +10 dB Q8 resonance at 40 Hz; peak read at 40 Hz and DSP cost (offline, ms CPU per s of audio)\n");
        dsp::BiquadCascade res({peaking(40, 10, 8)});
        const auto x = pink(static_cast<std::size_t>(kFs * 12), 6);
        const auto y = filtered(x, res);
        for (auto [name, fft, mtw] : {std::tuple{"FFT 4K ", 4096u, false}, std::tuple{"FFT 16K", 16384u, false}, std::tuple{"FFT 64K", 65536u, false},
                                      std::tuple{"MTW    ", 0u, true}}) {
            double cpu = 0;
            const auto c = offlineTf(x, y, fft, mtw, dsp::AverageMode::Infinite, 1, 0.0, &cpu);
            // Highest measured point within 30-50 Hz versus the true response at that same frequency, and versus the
            // true peak (+10 dB at 40 Hz): the first is estimator bias, the second what a user reads off the plot.
            double best = -1e9, bestF = 0;
            for (std::size_t i = 0; i < c.freq.size(); ++i)
                if (c.freq[i] >= 30 && c.freq[i] <= 50 && c.magnitudeDb[i] > best) {
                    best = c.magnitudeDb[i];
                    bestF = c.freq[i];
                }
            const double trueAt = dsp::amplitudeToDb(std::abs(res.response(bestF, kFs)));
            out(std::format("   {}: highest point {:+.2f} dB at {:.2f} Hz (true response there {:+.2f}; true peak +10.00 at 40 Hz), "
                            "estimator bias {:+.2f} dB, CPU {:.1f} ms/s\n",
                            name, best, bestF, trueAt, best - trueAt, cpu));
        }
        out("\n");
    }

    if (want("S6")) {  // ---------------------------------------------------------------------------
        out("S6 Reference interruption through the engine: reference cable cut while the system keeps playing\n");
        for (auto mode : {dsp::AverageMode::Infinite, dsp::AverageMode::Fifo, dsp::AverageMode::Exponential}) {
            Rig rig(48, 0.5, -60.0);
            engine::TransferConfig tc;
            tc.reference = rig.ref;
            tc.measurement = rig.meas;
            tc.multiTimeWindow = false;
            tc.fftSize = 16384;
            tc.averaging = mode;
            tc.averageFrames = 8;
            tc.delayMs = 1.0;
            auto tf = rig.eng->addTransferEngine("S6", tc);
            sleepS(3.0);
            auto before = tf->result();
            const auto seq0 = tf->resultSequence();
            rig.cutRef->store(true);
            sleepS(5.0);
            auto after = tf->result();
            auto med = [](const std::vector<float>& v, const std::vector<double>& f) {
                std::vector<float> s;
                for (std::size_t i = 0; i < f.size(); ++i)
                    if (f[i] > 200 && f[i] < 5000) s.push_back(v[i]);
                std::nth_element(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(s.size() / 2), s.end());
                return s.empty() ? 0.0f : s[s.size() / 2];
            };
            out(std::format("   {:11}: before cut mag {:+.2f} dB coh {:.3f} | 5 s after cut mag {:+.2f} dB coh {:.3f}, results still published: {} "
                            "(ref level {:.1f} dBFS); flags: referenceLost {} measurementLost {} stale {}\n",
                            std::string(dsp::averageModeName(mode)), med(before->magnitudeDb, before->freq), med(before->coherence, before->freq),
                            med(after->magnitudeDb, after->freq), med(after->coherence, after->freq), tf->resultSequence() > seq0 ? "yes" : "no",
                            after->referenceDbfs, after->referenceLost, after->measurementLost, after->stale));
        }
        out("\n");
    }

    if (want("S7")) {  // ---------------------------------------------------------------------------
        out("S7 Subwoofer delay: 4th-order LR low-pass 90 Hz + 20 ms, full-band pink reference, noise -40 dB\n");
        auto lr = dsp::butterworthLowpass(2, 90.0, kFs);
        std::vector<dsp::BiquadCoeffs> secs = lr.sections();
        secs.insert(secs.end(), lr.sections().begin(), lr.sections().end());
        const auto x = pink(static_cast<std::size_t>(kFs * 4), 7);
        auto y = delayed(filtered(x, dsp::BiquadCascade(secs, lr.gain() * lr.gain())), 960);
        const auto n = noise(x.size(), 8, 0.1 * dsp::dbToAmplitude(-40.0));
        for (std::size_t i = 0; i < y.size(); ++i) y[i] += n[i];
        for (auto [lo, hi] : {std::pair{100.0, 10000.0}, std::pair{20.0, 150.0}}) {
            const auto e = dsp::findDelay(std::span<const double>(x), std::span<const double>(y), kFs, {lo, hi, 1.0});
            out(std::format("   band {:5.0f}-{:5.0f} Hz: found {:8.3f} ms conf {:.2f} valid {}\n", lo, hi, e.delaySeconds * 1000, e.confidence, e.valid));
        }
        out("   (the UI exposes no delay-finder band or search-range setting)\n\n");
    }

    if (want("S8")) {  // ---------------------------------------------------------------------------
        out("S8 Unsynchronised clocks: measurement device runs N ppm fast (reference = generator on another device), FFT 16K FIFO 8\n");
        const auto x = pink(static_cast<std::size_t>(kFs * 8), 9);
        for (double ppm : {0.0, 5.0, 20.0, 50.0}) {
            std::vector<float> xf(x.begin(), x.end());
            const auto yr = dsp::resample(xf, kFs, kFs * (1.0 + ppm * 1e-6));
            std::vector<double> y(yr.begin(), yr.end());
            y.resize(x.size(), 0.0);
            const auto c = offlineTf(x, y, 16384, false, dsp::AverageMode::Fifo, 8);
            out(std::format("   {:4.0f} ppm: coherence @100 Hz {:.3f} @1 kHz {:.3f} @5 kHz {:.3f} @10 kHz {:.3f}; |H| @10 kHz {:+.2f} dB\n", ppm,
                            at(c, c.coherence, 100), at(c, c.coherence, 1000), at(c, c.coherence, 5000), at(c, c.coherence, 10000),
                            at(c, c.magnitudeDb, 10000)));
        }
        out("   (no drift compensation; the engine does not warn when reference and measurement are on different devices)\n\n");
    }

    if (want("S9")) {  // ---------------------------------------------------------------------------
        out("S9 Peak level accuracy (LZpeak), full-scale tones with worst-case sampling phase; expected +3.01 dBFS-peak\n");
        // Worst case over 64 sampling phases (a tone whose frequency divides the sample rate repeats the same
        // sample positions, so each phase is one fixed relation between the peaks and the sampling grid).
        for (double f : {1000.0, 4000.0, 8000.0, 12000.0, 16000.0}) {
            double worst = 1e9, best = -1e9;
            for (int ph = 0; ph < 64; ++ph) {
                dsp::SplMeter m;
                dsp::SplConfig cfg;
                cfg.sampleRate = kFs;
                cfg.octaveBands = false;
                m.configure(cfg);
                std::vector<double> s(static_cast<std::size_t>(kFs / 4));
                const double phase = dsp::kTwoPi * f / kFs * (static_cast<double>(ph) / 64.0);  // 0 .. 1 sample
                for (std::size_t i = 0; i < s.size(); ++i) s[i] = std::cos(dsp::kTwoPi * f * static_cast<double>(i) / kFs + phase);
                m.process(s.data(), s.size());
                worst = std::min(worst, m.levels().lzpkMax);
                best = std::max(best, m.levels().lzpkMax);
            }
            out(std::format("   {:6.0f} Hz: LZpk {:+.2f} .. {:+.2f} dB over 64 phases (worst error {:+.2f} dB, max over-read {:+.2f} dB)\n", f, worst, best,
                            worst - 3.0103, best - 3.0103));
        }
        out("\n");
    }

    if (want("S10")) {  // --------------------------------------------------------------------------
        out("S10 IR decay validity vs noise floor (synthetic exponential decay, RT 1.0 s)\n");
        for (double inr : {60.0, 45.0, 35.0, 25.0}) {
            const auto n = static_cast<std::size_t>(kFs * 3);
            auto c = noise(n, 10, 1.0);
            const auto bg = noise(n + 1000, 11, dsp::dbToAmplitude(-inr));
            std::vector<double> h(n + 1000, 0.0);
            for (std::size_t i = 0; i < n; ++i) h[1000 + i] = c[i] * std::exp(-3.0 * std::log(10.0) * static_cast<double>(i) / kFs);
            for (std::size_t i = 0; i < h.size(); ++i) h[i] += bg[i];
            dsp::IrAnalysisConfig cfg;
            cfg.bandFraction = 0;
            cfg.computeSti = false;
            const auto a = dsp::analyzeImpulseResponse(h, kFs, cfg, 0);
            const auto& z = a.broadbandZ;
            auto show = [](const dsp::DecayFit& d, bool ok) {
                return d.valid ? std::format("{:.2f}{}", d.seconds, ok ? "" : " (flagged: below ISO range)") : std::string("invalid");
            };
            out(std::format("   INR {:4.0f} dB -> reported INR {:5.1f}: EDT {} T20 {} T30 {}; RT60 {} from {}{}\n", inr, z.inrDb, show(z.edt, z.edtRangeOk),
                            show(z.t20, z.t20RangeOk), show(z.t30, z.t30RangeOk), std::isfinite(z.rt) ? std::format("{:.2f}", z.rt) : "-", z.rtSource,
                            z.rtRangeOk ? "" : " (flagged)"));
        }
        out("   (ISO 3382-2: evaluation range bottom >= 10 dB above noise -> T20 needs INR >= 35 dB, T30 >= 45 dB)\n\n");
    }

    if (want("S11")) {  // --------------------------------------------------------------------------
        out("S11 Group delay readability: 2 ms delay, SNR 20 dB, FFT 16K FIFO 8, std of group delay 1-2 kHz\n");
        const auto x = noise(static_cast<std::size_t>(kFs * 6), 12, 0.1);
        auto y = delayed(x, 96);
        const auto n = noise(x.size(), 13, 0.01);
        for (std::size_t i = 0; i < y.size(); ++i) y[i] += n[i];
        for (double sm : {0.0, 24.0, 12.0}) {
            const auto c = offlineTf(x, y, 16384, false, dsp::AverageMode::Fifo, 8, sm);
            double s = 0, s2 = 0;
            int k = 0;
            for (std::size_t i = 0; i < c.freq.size(); ++i)
                if (c.freq[i] > 1000 && c.freq[i] < 2000) {
                    s += c.groupDelayMs[i];
                    s2 += c.groupDelayMs[i] * c.groupDelayMs[i];
                    ++k;
                }
            const double mean = s / k;
            out(std::format("   smoothing {:>4}: mean {:.3f} ms, std {:.3f} ms (true 2.000)\n", sm == 0 ? "none" : std::format("1/{:.0f}", sm), mean,
                            std::sqrt(std::max(0.0, s2 / k - mean * mean))));
        }
        // Same system without noise: anything left is deterministic (estimator artefact, not statistics).
        for (double sm : {0.0, 24.0, 12.0, 6.0}) {
            const auto c = offlineTf(x, delayed(x, 96), 16384, false, dsp::AverageMode::Fifo, 8, sm);
            double s = 0, s2 = 0, mx = 0;
            int k = 0;
            for (std::size_t i = 0; i < c.freq.size(); ++i)
                if (c.freq[i] > 1000 && c.freq[i] < 2000) {
                    s += c.groupDelayMs[i];
                    s2 += c.groupDelayMs[i] * c.groupDelayMs[i];
                    mx = std::max(mx, std::abs(c.groupDelayMs[i] - 2.0));
                    ++k;
                }
            const double mean = s / k;
            out(std::format("   noise-free, smoothing {:>4}: mean {:.3f} ms, std {:.3f} ms, max|err| {:.3f} ms\n",
                            sm == 0 ? "none" : std::format("1/{:.0f}", sm), mean, std::sqrt(std::max(0.0, s2 / k - mean * mean)), mx));
        }
        out("   (the group-delay plot uses the display smoothing; default is none)\n\n");
    }

    if (only == "S11b") {  // diagnostic: where does the noise-free group-delay error come from? ------------
        const auto x = noise(static_cast<std::size_t>(kFs * 6), 12, 0.1);
        const auto c = offlineTf(x, delayed(x, 96), 16384, false, dsp::AverageMode::Fifo, 8, 0.0);
        for (double f : {1000.0, 1100.0, 1200.0, 1300.0, 1500.0, 1700.0, 1900.0}) {
            auto it = std::lower_bound(c.freq.begin(), c.freq.end(), f);
            const auto i = static_cast<std::size_t>(it - c.freq.begin());
            const double expPh = dsp::radToDeg(dsp::wrapPhase(-dsp::kTwoPi * c.freq[i] * 0.002));
            out(std::format("   f {:8.2f}: |H| {:+.4f} dB, phase {:8.3f} (exact {:8.3f}), coh {:.6f}, gd {:.4f} ms; neighbours gd {:.4f} {:.4f}\n", c.freq[i],
                            c.magnitudeDb[i], c.phaseDeg[i], expPh, c.coherence[i], c.groupDelayMs[i], c.groupDelayMs[i - 1], c.groupDelayMs[i + 1]));
        }
        // analytic response through the smoother and the group-delay estimator
        dsp::TransferSpectra s;
        for (std::size_t k = 1; k < 8193; ++k) {
            const double f = static_cast<double>(k) * kFs / 16384.0;
            s.freq.push_back(f);
            s.cellLo.push_back(f - kFs / 32768.0);
            s.cellHi.push_back(f + kFs / 32768.0);
            s.gxx.push_back(1.0);
            s.gyy.push_back(1.0);
            s.gxy.push_back(std::polar(1.0, -dsp::kTwoPi * f * 0.002));
        }
        for (double sm : {0.0, 12.0}) {
            dsp::TransferCurves a;
            dsp::deriveTransfer(s, {sm, 0.0, false}, a);
            double mx = 0;
            for (std::size_t i = 0; i < a.freq.size(); ++i)
                if (a.freq[i] > 1000 && a.freq[i] < 2000) mx = std::max(mx, std::abs(a.groupDelayMs[i] - 2.0));
            out(std::format("   analytic 2 ms delay, smoothing {}: max group-delay error 1-2 kHz {:.4f} ms\n", sm, mx));
        }
    }

    if (want("S12")) {  // --------------------------------------------------------------------------
        out("S12 RTA: pink-noise band flatness and tone level accuracy (offline, 30 s, Welch Hann 50 %)\n");
        const auto x = pink(static_cast<std::size_t>(kFs * 30), 14);
        for (int b : {3, 12}) {
            const std::size_t n = 16384;
            dsp::FrameSpectrum spec(n, dsp::WindowType::Hann);
            std::vector<double> p(spec.bins()), acc(spec.bins(), 0.0);
            int frames = 0;
            for (std::size_t s = 0; s + n <= x.size(); s += n / 2, ++frames) {
                spec.power(x.data() + s, p.data());
                for (std::size_t k = 0; k < p.size(); ++k) acc[k] += p[k];
            }
            for (auto& v : acc) v /= frames;
            auto bands = dsp::makeFractionalOctaveBands(b, 50, 16000);
            dsp::BandAggregator agg;
            agg.configureUniform(bands, kFs / n, acc.size());
            std::vector<double> bp(bands.size());
            agg.apply(acc, bp);
            double mn = 1e9, mx = -1e9;
            int under = 0;
            for (std::size_t i = 0; i < bands.size(); ++i) {
                if (agg.underResolved(i)) {
                    ++under;
                    continue;
                }
                mn = std::min(mn, dsp::powerToDb(bp[i]));
                mx = std::max(mx, dsp::powerToDb(bp[i]));
            }
            out(std::format("   1/{:<2} octave 50 Hz-16 kHz: spread {:.2f} dB over resolved bands ({} bands under-resolved at 16K FFT)\n", b, mx - mn, under));
        }
        for (auto w : {dsp::WindowType::Hann, dsp::WindowType::FlatTop}) {
            const std::size_t n = 16384;
            dsp::FrameSpectrum spec(n, w);
            std::vector<double> s(n), p(spec.bins());
            const double f = (1000.0 / (kFs / n) + 0.5 - std::fmod(1000.0 / (kFs / n), 1.0)) * (kFs / n);  // half-bin offset
            for (std::size_t i = 0; i < n; ++i) s[i] = std::sin(dsp::kTwoPi * f * static_cast<double>(i) / kFs);
            spec.power(s.data(), p.data());
            const double pk = *std::max_element(p.begin(), p.end());
            out(std::format("   {:8} line level of a 0 dBFS tone half a bin off-centre: {:+.2f} dBFS\n", std::string(dsp::windowName(w)),
                            dsp::meanSquareToDbfs(pk * spec.sineCorrection())));
        }
        out("\n");
    }

    if (want("S14")) {  // --------------------------------------------------------------------------
        out("S14 DSP load through the engine (virtual cable, real-time, 48 kHz): analysis-thread busy fraction\n");
        for (auto [nr, nt, ns] : {std::tuple{0, 0, 0}, std::tuple{1, 0, 0}, std::tuple{0, 1, 0}, std::tuple{0, 0, 1}, std::tuple{1, 1, 1},
                                  std::tuple{4, 4, 2}, std::tuple{8, 8, 4}, std::tuple{0, 16, 0}}) {
            Rig rig(48, 0.5, -60.0);
            for (int i = 0; i < nr; ++i) {
                engine::SpectrumConfig c;
                c.channel = rig.meas;
                c.fftSize = 32768;
                c.overlap = 0.75;
                rig.eng->addSpectrumEngine("r", c);
            }
            for (int i = 0; i < nt; ++i) {
                engine::TransferConfig c;
                c.reference = rig.ref;
                c.measurement = rig.meas;
                rig.eng->addTransferEngine("t", c);
            }
            for (int i = 0; i < ns; ++i) {
                engine::SplMeterConfig c;
                c.channel = rig.meas;
                rig.eng->addSplEngine("s", c);
            }
            sleepS(4.0);
            const auto st = rig.eng->stats();
            const auto in = rig.eng->inputs().front();
            out(std::format("   {:2} RTA (32K, 75 %) + {:2} TF (MTW) + {} SPL: analysis load {:5.1f} %, input overflows {}\n", nr, nt, ns,
                            st.analysisLoad * 100.0, in.overflows));
        }
        out("\n");
    }
    if (want("S17")) {  // --------------------------------------------------------------------------
        out("S17 Transfer-engine cost breakdown (offline replica of TransferEngine: MTW, FIFO 8, Hann, 50 %, publish at 25 Hz, "
            "live IR at 5 Hz as in the engine since AUD-09)\n");
        const auto x = pink(static_cast<std::size_t>(kFs * 10), 15);
        const auto y = delayed(x, 48, 0.5);
        std::vector<float> xf(x.begin(), x.end()), yf(y.begin(), y.end());
        const auto mtw = dsp::designMultiTimeWindows(kFs);
        struct W {
            dsp::MtwWindow m;
            dsp::TransferAccumulator acc;
            std::size_t hop = 0;
        };
        std::vector<W> ws(mtw.size());
        const double longestHop = static_cast<double>(mtw.front().fftSize) / 2.0;
        for (std::size_t i = 0; i < mtw.size(); ++i) {
            ws[i].m = mtw[i];
            ws[i].hop = mtw[i].fftSize / 2;
            const auto fifo = static_cast<std::size_t>(std::max(1.0, std::round(8.0 * longestHop / static_cast<double>(ws[i].hop))));
            ws[i].acc.configure(mtw[i].fftSize, dsp::WindowType::Hann, dsp::AverageMode::Fifo, fifo, 1.0, dsp::TfAveraging::Vector);
        }
        auto t0 = Clock::now();
        for (auto& w : ws)
            for (std::size_t e = w.m.fftSize; e <= xf.size(); e += w.hop) w.acc.addFrame(xf.data() + e - w.m.fftSize, yf.data() + e - w.m.fftSize);
        const double framesMs = std::chrono::duration<double, std::milli>(Clock::now() - t0).count() / 10.0;
        double specMs = 0, deriveMs = 0, irMs = 0;
        const int pubs = 250;
        for (int p = 0; p < pubs; ++p) {
            auto a = Clock::now();
            dsp::TransferSpectra s;
            for (const auto& w : ws) w.acc.appendSpectra(std::max<std::size_t>(w.m.kLo, 1), w.m.kHi, kFs, s);
            auto b = Clock::now();
            dsp::TransferCurves c;
            dsp::deriveTransfer(s, {0.0, 0.0, false}, c);
            auto d = Clock::now();
            if (p % 5 == 0) {  // the engine refreshes the live IR at most 5 times a second
                dsp::TransferSpectra full;
                ws.front().acc.appendSpectra(0, ws.front().m.fftSize / 2 + 1, kFs, full);
                const auto ir = dsp::impulseFromSpectra(full.gxy, full.gxx, ws.front().m.fftSize, kFs, 0.0, false);
                (void)ir;
            }
            auto e = Clock::now();
            specMs += std::chrono::duration<double, std::milli>(b - a).count();
            deriveMs += std::chrono::duration<double, std::milli>(d - b).count();
            irMs += std::chrono::duration<double, std::milli>(e - d).count();
        }
        const double perS = 25.0 / pubs;
        out(std::format("   frames (FFT + accumulate): {:.1f} ms per s of audio\n   publish x25/s: spectra {:.1f} ms/s, derive {:.1f} ms/s, "
                        "live IR (32K) {:.1f} ms/s\n   total {:.1f} ms/s = {:.1f} % of one core\n\n",
                        framesMs, specMs * perS, deriveMs * perS, irMs * perS, framesMs + (specMs + deriveMs + irMs) * perS,
                        (framesMs + (specMs + deriveMs + irMs) * perS) / 10.0));
    }

    if (only == "S18") {  // soak (only when asked for explicitly) -------------------------------------
        const double minutes = argc > 2 ? std::atof(argv[2]) : 10.0;
        out(std::format("S18 Soak: {:.0f} min, 4 RTA (32K, 75 %) + 4 TF (MTW, FIFO 8, tracking on) + 2 SPL (1 s log intervals) through the virtual cable\n",
                        minutes));
        Rig rig(48, 0.5, -60.0);
        std::vector<std::shared_ptr<engine::TransferEngine>> tfs;
        for (int i = 0; i < 4; ++i) {
            engine::SpectrumConfig c;
            c.channel = rig.meas;
            c.fftSize = 32768;
            c.overlap = 0.75;
            rig.eng->addSpectrumEngine("r", c);
            engine::TransferConfig t;
            t.reference = rig.ref;
            t.measurement = rig.meas;
            t.trackDelay = true;
            t.stopTrackingWhenStable = false;
            tfs.push_back(rig.eng->addTransferEngine("t", t));
        }
        auto recs = std::make_shared<std::atomic<int>>(0);
        for (int i = 0; i < 2; ++i) {
            engine::SplMeterConfig c;
            c.channel = rig.meas;
            c.logIntervalSeconds = 1.0;
            rig.eng->addSplEngine("s", c)->setIntervalHandler([recs](const engine::SplIntervalRecord&) { recs->fetch_add(1); });
        }
        auto memMb = [] {
            PROCESS_MEMORY_COUNTERS pmc{};
            pmc.cb = sizeof(pmc);
            K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc));
            return static_cast<double>(pmc.WorkingSetSize) / 1048576.0;
        };
        // CPU seconds used by this process (all threads); compared with wall time it separates "more work" from
        // "same work on a slower or busier machine" when the analysis-thread load changes.
        auto cpuSeconds = [] {
            FILETIME c, e, k, u;
            GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
            auto s = [](const FILETIME& f) { return static_cast<double>((static_cast<std::uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime) * 1e-7; };
            return s(k) + s(u);
        };
        double cpuPrev = cpuSeconds();
        auto wallPrev = Clock::now();
        const auto start = Clock::now();
        double loadSum = 0, loadMax = 0;
        int samples = 0;
        double mem0 = 0;
        for (int m = 0;; ++m) {
            sleepS(10.0);
            const double el = std::chrono::duration<double>(Clock::now() - start).count();
            const auto st = rig.eng->stats();
            loadSum += st.analysisLoad;
            loadMax = std::max(loadMax, st.analysisLoad);
            ++samples;
            if (m == 0) mem0 = memMb();
            const double cpuNow = cpuSeconds();
            const auto wallNow = Clock::now();
            const double procCpu = (cpuNow - cpuPrev) / std::chrono::duration<double>(wallNow - wallPrev).count();  // cores busy
            cpuPrev = cpuNow;
            wallPrev = wallNow;
            if (static_cast<int>(el) % 60 < 10) {
                out(std::format("   t={:6.0f} s process CPU {:.2f} cores (all threads, last 10 s)\n", el, procCpu));
                const auto r = tfs.front()->result();
                double med = 0;
                if (r) {
                    std::vector<float> v;
                    for (std::size_t i = 0; i < r->freq.size(); ++i)
                        if (r->freq[i] > 200 && r->freq[i] < 5000) v.push_back(r->magnitudeDb[i]);
                    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
                    med = v[v.size() / 2];
                }
                const auto ds = tfs.front()->delayStatus();
                out(std::format("   t={:6.0f} s load {:5.1f} % mem {:6.1f} MB, input overflows {}, output xruns {}, TF median {:+.3f} dB, "
                                "delay {:.3f} ms, SPL records {}\n",
                                el, st.analysisLoad * 100, memMb(), rig.eng->inputs().front().overflows, rig.eng->outputs().front().stream.xruns,
                                med, tfs.front()->delayMs(), recs->load()));
                (void)ds;
            }
            if (el >= minutes * 60.0) break;
        }
        out(std::format("   mean load {:.1f} %, max {:.1f} %, memory {:.1f} -> {:.1f} MB\n\n", loadSum / samples * 100, loadMax * 100, mem0, memMb()));
    }

    if (want("S19")) {  // --------------------------------------------------------------------------
        const double ppm = argc > 2 && only == "S19" ? std::atof(argv[2]) : 20.0;
        out(std::format("S19 Two unsynchronised devices through the engine: generator + reference on virtual device A, measurement on "
                        "device B whose clock runs {:+.0f} ppm (MTW, FIFO 8)\n", ppm));
        for (bool tracking : {false, true}) {
            auto fbOwned = std::make_unique<audio::FileBackend>();
            auto* fb = fbOwned.get();
            auto bridge = std::make_shared<audio::SpscRingBuffer<float>>(1u << 18);
            {
                std::vector<float> z(2400, 0.0f);  // 50 ms prefill: absorbs the rate difference for minutes
                bridge->write(z.data(), z.size());
            }
            fb->createLoopback("A", 2, kFs, [bridge](float* b, std::size_t frames, int) {
                std::vector<float> tmp(frames);
                for (std::size_t i = 0; i < frames; ++i) tmp[i] = b[i * 2];
                bridge->write(tmp.data(), frames);
            });
            // Device B samples the same continuous-time signal with its own clock: B[k] = A(k / (1 + ppm)), i.e. a
            // fractional resampling of A's stream (see Resampler).
            auto rs = std::make_shared<Resampler>(ppm);
            auto rng = std::make_shared<dsp::Random>(7);
            fb->createLoopback("B", 2, kFs, [bridge, rng, rs](float* b, std::size_t frames, int) {
                auto& R = *rs;
                for (std::size_t i = 0; i < frames; ++i) {
                    const auto ip = static_cast<std::int64_t>(std::floor(R.pos));
                    const std::int64_t need = ip + Resampler::kHalf + 1 - R.base;  // samples required in hist
                    while (static_cast<std::int64_t>(R.hist.size()) < need) {
                        float v = 0.0f;
                        if (bridge->read(&v, 1) == 0) break;  // starved (start-up): use what is there
                        R.hist.push_back(v);
                    }
                    double y = 0.0;
                    if (static_cast<std::int64_t>(R.hist.size()) >= need) {
                        const double frac = R.pos - static_cast<double>(ip);
                        const auto ph = static_cast<std::size_t>(std::lround(frac * Resampler::kPhases));
                        const float* h = R.table.data() + ph * 2 * Resampler::kHalf;
                        const std::int64_t first = ip - Resampler::kHalf + 1 - R.base;
                        for (int j = 0; j < 2 * Resampler::kHalf; ++j) y += h[j] * R.hist[static_cast<std::size_t>(first + j)];
                        R.pos += R.step;
                    }
                    b[i * 2] = static_cast<float>(0.5 * y + rng->gaussian() * 1e-4);
                    b[i * 2 + 1] = 0.0f;
                    // drop history that can no longer be needed
                    const std::int64_t keepFrom = static_cast<std::int64_t>(std::floor(R.pos)) - Resampler::kHalf - R.base;
                    if (keepFrom > 4096) {
                        R.hist.erase(R.hist.begin(), R.hist.begin() + keepFrom);
                        R.base += keepFrom;
                    }
                }
            });
            fb->setLoopbackClockPpm("B", ppm);
            auto sys = std::make_unique<audio::AudioSystem>();
            sys->addBackend(std::move(fbOwned));
            engine::AudioEngine eng(std::move(sys));
            std::string err;
            for (const char* dev : {"loopback:A", "loopback:B"}) {
                audio::StreamConfig c;
                c.deviceId = dev;
                c.sampleRate = kFs;
                c.bufferFrames = 256;
                eng.openOutput(c, &err);
                eng.openInput(c, &err);
            }
            engine::GeneratorSettings gs;
            gs.outputDeviceId = "loopback:A";
            gs.routes = {{0, 0.0, true}};
            gs.signal.type = dsp::SignalType::PinkNoise;
            gs.signal.levelDbfs = -20.0;
            const int g = eng.addGenerator(gs);
            eng.enableGenerator(g, &err);
            engine::TransferConfig tc;
            tc.reference = *eng.findChannel("loopback:A#0");
            tc.measurement = *eng.findChannel("loopback:B#0");
            tc.trackDelay = tracking;
            auto tf = eng.addTransferEngine("x", tc);
            sleepS(2.0);
            tf->findDelay();
            out(std::format("   delay tracking {}:\n", tracking ? "ON (default: stops when stable)" : "off (delay found once at t = 2 s)"));
            const auto t0 = Clock::now();
            for (int k = 0; k <= 6; ++k) {
                sleepS(k == 0 ? 3.0 : 10.0);
                const auto r = tf->result();
                if (!r) continue;
                double coh = 0, cohLo = 0;
                int n = 0, nLo = 0;
                std::vector<float> mag;
                for (std::size_t i = 0; i < r->freq.size(); ++i) {
                    if (r->freq[i] > 5000 && r->freq[i] < 10000) {
                        coh += r->coherence[i];
                        mag.push_back(r->magnitudeDb[i]);
                        ++n;
                    }
                    if (r->freq[i] > 100 && r->freq[i] < 500) {
                        cohLo += r->coherence[i];
                        ++nLo;
                    }
                }
                std::nth_element(mag.begin(), mag.begin() + static_cast<std::ptrdiff_t>(mag.size() / 2), mag.end());
                const auto ds = tf->delayStatus();
                out(std::format("     t={:4.0f} s: applied delay {:8.3f} ms (last found {:8.3f} ms), coherence 100-500 Hz {:.3f}, "
                                "5-10 kHz {:.3f}, |H| 5-10 kHz median {:+.2f} dB (true -6.02), frames {}; crossClock {} drift {} {:+.2f} ppm "
                                "(offset {:+.3f} ms)\n",
                                std::chrono::duration<double>(Clock::now() - t0).count() + 2.0, tf->delayMs(),
                                ds.last ? ds.last->delaySeconds * 1000 : 0.0, nLo ? cohLo / nLo : 0.0, n ? coh / n : 0.0, mag[mag.size() / 2], r->frames,
                                r->crossClock, r->driftCompensated ? "compensated" : (r->driftValid ? "estimated" : "pending"), r->driftPpm,
                                r->driftOffsetMs));
            }
        }
        out("\n");
    }

    if (want("S15")) {  // --------------------------------------------------------------------------
        out("S15 Output device lost and reconnected while the generator plays pink noise at -20 dBFS (virtual cable unplugged 3 s)\n");
        Rig rig(48, 0.5, -60.0);
        sleepS(2.0);
        const auto& pk = *rig.peaks;
        auto peakDb = [&](std::size_t from, std::size_t to) {
            float m = 0.0f;
            for (std::size_t i = from; i < to; ++i) m = std::max(m, pk.at(i));
            return dsp::amplitudeToDb(m);
        };
        const std::size_t nBefore = pk.n.load();
        out(std::format("   before: block peak {:+.1f} dBFS, generator enabled {}\n", peakDb(nBefore - 40, nBefore),
                        rig.eng->generatorStatus(rig.gen).enabled));
        rig.fb->setLoopbackPlugged("rig", false);
        sleepS(3.0);
        const std::size_t nOut = pk.n.load();
        out(std::format("   during outage: generator enabled {}, output lost {}, generator message \"{}\"\n", rig.eng->generatorStatus(rig.gen).enabled,
                        rig.eng->outputs().front().lost, rig.eng->generatorStatus(rig.gen).error));
        rig.fb->setLoopbackPlugged("rig", true);
        sleepS(4.0);
        const std::size_t nAfter = pk.n.load();
        if (nAfter <= nOut) out("   after replug: output did not restart\n");
        else {
            const double blockMs = 256.0 / kFs * 1000.0;
            out(std::format("   after replug: output restarted automatically; first block {:+.1f} dBFS, first 20 ms {:+.1f} dBFS, "
                            "steady {:+.1f} dBFS; generator enabled {} (block = {:.1f} ms)\n",
                            peakDb(nOut, nOut + 1), peakDb(nOut, nOut + 4), peakDb(nAfter - 40, nAfter), rig.eng->generatorStatus(rig.gen).enabled,
                            blockMs));
        }
        out("\n");
    }

    if (want("S16")) {  // --------------------------------------------------------------------------
        out("S16 Input device lost for 3 s during SPL logging (1 s intervals) with a running transfer function\n");
        Rig rig(48, 0.5, -60.0);
        engine::SplMeterConfig sc;
        sc.channel = rig.meas;
        sc.logIntervalSeconds = 1.0;
        auto spl = rig.eng->addSplEngine("spl", sc);
        auto recs = std::make_shared<std::vector<engine::SplIntervalRecord>>();
        auto mx = std::make_shared<std::mutex>();
        spl->setIntervalHandler([recs, mx](const engine::SplIntervalRecord& r) {
            std::lock_guard l(*mx);
            recs->push_back(r);
        });
        engine::TransferConfig tc;
        tc.reference = rig.ref;
        tc.measurement = rig.meas;
        tc.delayMs = 1.0;
        auto tf = rig.eng->addTransferEngine("tf", tc);
        sleepS(4.0);
        const double lafBefore = spl->readings()->levels.laf;
        rig.fb->setLoopbackPlugged("rig", false);
        sleepS(1.0);  // loss detected
        const auto tfSeq = tf->resultSequence();
        const auto splSeq = spl->readingsSequence();
        sleepS(2.0);
        const auto tr = tf->result();
        const auto sr = spl->readings();
        out(std::format("   during outage: TF results published {} (last result: stale {}), SPL readings published {} "
                        "with LAF {:.1f} (before {:.1f}); SPL flags: stale {} inputConnected {} age {:.1f} s\n",
                        tf->resultSequence() - tfSeq, tr && tr->stale, spl->readingsSequence() - splSeq, sr->levels.laf, lafBefore, sr->stale,
                        sr->inputConnected, sr->dataAgeSeconds));
        rig.fb->setLoopbackPlugged("rig", true);
        sleepS(5.0);
        const auto tr2 = tf->result();
        const auto sr2 = spl->readings();
        out(std::format("   after replug: TF stale {}, SPL stale {} inputConnected {}\n", tr2 && tr2->stale, sr2->stale, sr2->inputConnected));
        std::lock_guard l(*mx);
        double maxGap = 0.0, maxSeconds = 0.0, prevEnd = -1.0;
        int intervals = 0, partial = 0, gapStarts = 0, gapEnds = 0;
        double gapSeconds = 0.0;
        for (const auto& r : *recs) {
            using K = engine::SplIntervalRecord::Kind;
            if (r.kind == K::GapStart) {
                ++gapStarts;
                prevEnd = -1.0;  // spacing across a declared gap is expected
                continue;
            }
            if (r.kind == K::GapEnd) {
                ++gapEnds;
                gapSeconds += r.gapSeconds;
                continue;
            }
            ++intervals;
            if (r.partial) ++partial;
            if (prevEnd >= 0.0) maxGap = std::max(maxGap, r.endTimeSeconds - prevEnd);
            prevEnd = r.endTimeSeconds;
            maxSeconds = std::max(maxSeconds, r.interval.seconds);
        }
        out(std::format("   log: {} interval records ({} partial), {} gap start / {} gap end records (gap {:.2f} s); largest spacing between "
                        "consecutive records outside declared gaps {:.2f} s, longest interval {:.2f} s of audio\n",
                        intervals, partial, gapStarts, gapEnds, gapSeconds, maxGap, maxSeconds));
        std::string seq;
        for (const auto& r : *recs) {
            using K = engine::SplIntervalRecord::Kind;
            seq += r.kind == K::GapStart ? " [gap" : r.kind == K::GapEnd ? std::format(" {:.2f}s]", r.gapSeconds)
                                                                          : std::format(" {:.2f}{}", r.interval.seconds, r.partial ? "p" : "");
        }
        out("   record sequence (audio seconds per interval, p = partial):" + seq + "\n");
        out("\n");
    }

    out("done\n");
    return 0;
}
