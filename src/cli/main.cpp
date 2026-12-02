// SPDX-License-Identifier: GPL-3.0-or-later
// aether-cli: automation and offline analysis front end for the AETHER libraries.
#include "aether/audio/audio_file.hpp"
#include "aether/data/library.hpp"
#include "aether/data/model.hpp"
#include "aether/dsp/delay.hpp"
#include "aether/dsp/excitation.hpp"
#include "aether/dsp/generator.hpp"
#include "aether/dsp/ir.hpp"
#include "aether/dsp/octave.hpp"
#include "aether/dsp/spectrum.hpp"
#include "aether/dsp/spl.hpp"
#include "aether/dsp/transfer.hpp"
#include "aether/engine/audio_engine.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

using namespace aether;

namespace {

struct Args {
    std::vector<std::string> positional;
    std::map<std::string, std::string> options;
    bool has(const std::string& k) const { return options.contains(k); }
    std::string get(const std::string& k, std::string def = {}) const {
        auto it = options.find(k);
        return it == options.end() ? def : it->second;
    }
    double num(const std::string& k, double def) const { return has(k) ? std::stod(get(k)) : def; }
};

Args parse(int argc, char** argv, int first) {
    Args a;
    for (int i = first; i < argc; ++i) {
        std::string s = argv[i];
        if (s.starts_with("--")) {
            std::string key = s.substr(2), val = "1";
            if (auto eq = key.find('='); eq != std::string::npos) {
                val = key.substr(eq + 1);
                key = key.substr(0, eq);
            } else if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
                val = argv[++i];
            }
            a.options[key] = val;
        } else {
            a.positional.push_back(s);
        }
    }
    return a;
}

void print(const std::string& s) { std::fwrite(s.data(), 1, s.size(), stdout); }
int fail(const std::string& s) {
    std::fprintf(stderr, "error: %s\n", s.c_str());
    return 1;
}

std::optional<audio::AudioData> load(const std::string& path) {
    std::string err;
    auto d = audio::readAudioFile(path, &err);
    if (!d) std::fprintf(stderr, "error: %s\n", err.c_str());
    return d;
}

std::string fmtDb(double v) { return std::isfinite(v) && v > -250 ? std::format("{:7.2f}", v) : "    -  "; }

int usage() {
    print(R"(AETHER command line tool (GPL-3.0-or-later)

Devices
  aether-cli devices [--detailed]                    list audio devices (WASAPI, DirectSound, files)
  aether-cli monitor [--input <id|default>] [--seconds 5] [--exclusive] [--rate 48000]
                                                     live input levels (nothing is recorded or stored)
  aether-cli output-test [--output <id|default>] [--seconds 2] [--exclusive] [--rate 48000] [--buffer N]
                                                     run an output stream with all generators off (silent)
Offline analysis (WAV/AIFF)
  aether-cli rta <file> [--channel 0] [--fft 16384] [--window hann] [--bands 3] [--cal-offset dB] [--csv out]
  aether-cli tf <file> --ref 0 --meas 1 [--mtw] [--fft 16384] [--smooth 6] [--delay-ms 0] [--csv out]
  aether-cli delay <file> --ref 0 --meas 1 [--low 100] [--high 10000]
  aether-cli spl <file> [--channel 0] [--cal-offset dB] [--leq-window 60]
  aether-cli ir <ir-file> [--channel 0] [--bands 1|3] [--zero-index N] [--speech dBA --noise "n125,...,n8k"] [--json out]
  aether-cli deconvolve <recording> --out ir.wav [--start 20] [--end 20000] [--seconds 5] [--level -20] [--length 131072]
Signals
  aether-cli generate <type> --out file.wav [--seconds 10] [--level -20] [--freq 1000] [--rate 48000] [--channels 1]
             types: sine, dualsine, white, pink, red, random, prnpink, prnwhite, smpte, speech, sweep, logsweep
Data
  aether-cli log-verify <library.db> [log-id]        verify SPL log hash chains
)");
    return 0;
}

int cmdDevices(const Args& a) {
    auto sys = audio::createDefaultAudioSystem();
    const auto devs = sys->enumerate(a.has("detailed"));
    for (const auto& d : devs) {
        print(std::format("{}{} [{}]\n  id: {}\n", d.isDefault ? "* " : "  ", d.name, d.backend, d.id));
        print(std::format("  in: {}  out: {}  default rate: {} Hz  format: {}", d.inputChannels, d.outputChannels, d.defaultSampleRate,
                          audio::sampleFormatName(d.defaultFormat)));
        if (d.defaultPeriodMs > 0) print(std::format("  period: {:.2f} ms (min {:.2f} ms)", d.defaultPeriodMs, d.minimumPeriodMs));
        print("\n");
        if (d.detailed) {
            print(std::format("  exclusive mode: {}  rates:", d.supportsExclusive ? "yes" : "no"));
            for (double r : d.sampleRates) print(std::format(" {:g}", r));
            print("  formats:");
            for (auto f : d.formats) print(std::format(" [{}]", audio::sampleFormatName(f)));
            print("\n");
        }
        if (!d.channelNames.empty()) {
            print("  channels:");
            for (const auto& c : d.channelNames) print(" " + c);
            print("\n");
        }
    }
    print(std::format("{} devices\n", devs.size()));
    return 0;
}

int cmdMonitor(const Args& a) {
    engine::AudioEngine eng;
    std::string id = a.get("input", "default");
    if (id == "default") {
        for (const auto& d : eng.devices())
            if (d.isInput && d.isDefault && d.backend == "WASAPI") id = d.id;
        if (id == "default") return fail("no default WASAPI input device");
    }
    audio::StreamConfig cfg;
    cfg.deviceId = id;
    cfg.mode = a.has("exclusive") ? audio::ShareMode::Exclusive : audio::ShareMode::Shared;
    cfg.sampleRate = a.num("rate", 0.0);
    std::string err;
    if (!eng.openInput(cfg, &err)) return fail(err);
    const auto st = eng.inputs().front().stream;
    print(std::format("{}: {} ch, {} Hz, {}, buffer {} frames, latency {:.1f} ms, {} mode\n", st.deviceName, st.channels, st.sampleRate,
                      audio::sampleFormatName(st.format), st.bufferFrames, st.latencyMs, audio::shareModeName(st.mode)));
    const double seconds = a.num("seconds", 5.0);
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < seconds) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        std::string line;
        for (auto c : eng.inputs().front().channels) {
            const auto m = eng.meter(c);
            line += std::format("  ch{} rms {} pk {} dBFS{}", eng.channel(c)->index + 1, fmtDb(m.rmsDbfs), fmtDb(m.peakDbfs), m.clipping ? " CLIP" : "");
        }
        print(line + "\n");
    }
    const auto in = eng.inputs().front();
    print(std::format("frames {}  callbacks {}  glitches {}  overflows {}  measured rate {:.2f} Hz ({:+.1f} ppm)\n", in.stream.frames,
                      in.stream.callbacks, in.stream.glitches, in.overflows, in.stream.measuredRate, in.stream.clockPpm));
    return 0;
}

// Opens an output stream and keeps it running with every generator disabled: pure silence. Verifies the
// render path (format negotiation, buffering, underruns, clock) without making any sound.
int cmdOutputTest(const Args& a) {
    engine::AudioEngine eng;
    std::string id = a.get("output", "default");
    if (id == "default") {
        for (const auto& d : eng.devices())
            if (d.isOutput && d.isDefault && d.backend == "WASAPI") id = d.id;
        if (id == "default") return fail("no default WASAPI output device");
    }
    audio::StreamConfig cfg;
    cfg.deviceId = id;
    cfg.mode = a.has("exclusive") ? audio::ShareMode::Exclusive : audio::ShareMode::Shared;
    cfg.sampleRate = a.num("rate", 0.0);
    cfg.bufferFrames = static_cast<int>(a.num("buffer", 0));
    std::string err;
    if (!eng.openOutput(cfg, &err)) return fail(err);
    std::this_thread::sleep_for(std::chrono::duration<double>(a.num("seconds", 2.0)));
    const auto st = eng.outputs().front().stream;
    print(std::format("{}: {} ch, {} Hz, {}, {} mode, buffer {} frames, latency {:.1f} ms\n", st.deviceName, st.channels, st.sampleRate,
                      audio::sampleFormatName(st.format), audio::shareModeName(st.mode), st.bufferFrames, st.latencyMs));
    print(std::format("state {}  frames {}  callbacks {}  underruns {}  glitches {}  measured rate {:.2f} Hz ({:+.1f} ppm)\n",
                      audio::streamStateName(st.state), st.frames, st.callbacks, st.xruns, st.glitches, st.measuredRate, st.clockPpm));
    return st.state == audio::StreamState::Running ? 0 : 4;
}

int cmdRta(const Args& a) {
    if (a.positional.empty()) return fail("missing file");
    auto d = load(a.positional[0]);
    if (!d) return 1;
    const int ch = static_cast<int>(a.num("channel", 0));
    if (ch >= d->channels) return fail("channel out of range");
    const auto x = d->channel(ch);
    const std::size_t n = dsp::nextPowerOfTwo(static_cast<std::size_t>(a.num("fft", 16384)));
    const auto win = dsp::windowFromName(a.get("window", "hann")).value_or(dsp::WindowType::Hann);
    dsp::FrameSpectrum spec(n, win);
    std::vector<double> p(spec.bins()), acc(spec.bins(), 0.0);
    std::size_t frames = 0;
    for (std::size_t s = 0; s + n <= x.size(); s += n / 2, ++frames) {
        spec.power(x.data() + s, p.data());
        for (std::size_t k = 0; k < p.size(); ++k) acc[k] += p[k];
    }
    if (!frames) return fail("file shorter than one FFT frame");
    for (auto& v : acc) v /= static_cast<double>(frames);
    const double off = a.num("cal-offset", 0.0);
    double total = 0.0;
    for (std::size_t k = 1; k < acc.size(); ++k) total += acc[k];
    print(std::format("{} frames of {} samples ({}), broadband {:.2f} {}\n", frames, n, dsp::windowName(win), dsp::meanSquareToDbfs(total) + off,
                      a.has("cal-offset") ? "dB SPL" : "dBFS"));
    const int b = static_cast<int>(a.num("bands", 3));
    std::ofstream csv;
    if (a.has("csv")) csv.open(a.get("csv"));
    if (b > 0) {
        auto bands = dsp::makeFractionalOctaveBands(b, 20.0, std::min(20000.0, d->sampleRate / 2.2));
        dsp::BandAggregator agg;
        agg.configureUniform(bands, d->sampleRate / static_cast<double>(n), acc.size());
        std::vector<double> bp(bands.size());
        agg.apply(acc, bp);
        if (csv) csv << "band_hz,level_db\n";
        for (std::size_t i = 0; i < bands.size(); ++i) {
            const double l = dsp::meanSquareToDbfs(bp[i]) + off;
            print(std::format("{:>8} Hz {:8.2f}{}\n", dsp::frequencyLabel(bands[i].nominal), l, agg.underResolved(i) ? "  (under-resolved)" : ""));
            if (csv) csv << std::format("{},{:.3f}\n", bands[i].nominal, l);
        }
    } else if (csv) {
        csv << "frequency_hz,level_db\n";
        for (std::size_t k = 1; k < acc.size(); ++k)
            csv << std::format("{:.4f},{:.3f}\n", static_cast<double>(k) * d->sampleRate / static_cast<double>(n),
                               dsp::meanSquareToDbfs(acc[k] * spec.sineCorrection()) + off);
    }
    return 0;
}

int cmdTf(const Args& a) {
    if (a.positional.empty()) return fail("missing file");
    auto d = load(a.positional[0]);
    if (!d) return 1;
    const int r = static_cast<int>(a.num("ref", 0)), m = static_cast<int>(a.num("meas", 1));
    if (r >= d->channels || m >= d->channels) return fail("channel out of range");
    const auto x = d->channel(r), y = d->channel(m);
    const double fs = d->sampleRate;
    const double delayMs = a.num("delay-ms", 0.0);
    const auto dInt = static_cast<std::size_t>(std::max(0.0, std::floor(delayMs * fs / 1000.0)));
    dsp::TransferSpectra s;
    auto feed = [&](std::size_t n, std::size_t kLo, std::size_t kHi) {
        dsp::TransferAccumulator acc;
        acc.configure(n, dsp::WindowType::Hann, dsp::AverageMode::Infinite, 1, 1.0, dsp::TfAveraging::Vector);
        for (std::size_t e = n + dInt; e <= y.size(); e += n / 2) acc.addFrame(x.data() + e - n - dInt, y.data() + e - n);
        acc.appendSpectra(kLo, kHi, fs, s);
    };
    if (a.has("mtw"))
        for (const auto& w : dsp::designMultiTimeWindows(fs)) feed(w.fftSize, w.kLo, w.kHi);
    else {
        const std::size_t n = dsp::nextPowerOfTwo(static_cast<std::size_t>(a.num("fft", 16384)));
        feed(n, 1, n / 2 + 1);
    }
    dsp::TransferCurves c;
    dsp::deriveTransfer(s, {a.num("smooth", 0.0), delayMs / 1000.0 - static_cast<double>(dInt) / fs, false}, c);
    print(std::format("{} points, {} frames (min)\n", c.freq.size(), s.frames));
    std::ofstream csv;
    if (a.has("csv")) {
        csv.open(a.get("csv"));
        csv << "frequency_hz,magnitude_db,phase_deg,coherence,group_delay_ms\n";
    }
    for (std::size_t i = 0; i < c.freq.size(); ++i) {
        if (csv) csv << std::format("{:.4f},{:.4f},{:.3f},{:.4f},{:.4f}\n", c.freq[i], c.magnitudeDb[i], c.phaseDeg[i], c.coherence[i], c.groupDelayMs[i]);
    }
    for (double f : {63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0}) {
        auto it = std::lower_bound(c.freq.begin(), c.freq.end(), f);
        if (it == c.freq.end()) break;
        const auto i = static_cast<std::size_t>(it - c.freq.begin());
        print(std::format("{:>8.1f} Hz  mag {:7.2f} dB  phase {:7.1f} deg  coh {:.3f}\n", c.freq[i], c.magnitudeDb[i], c.phaseDeg[i], c.coherence[i]));
    }
    return 0;
}

int cmdDelay(const Args& a) {
    if (a.positional.empty()) return fail("missing file");
    auto d = load(a.positional[0]);
    if (!d) return 1;
    const int r = static_cast<int>(a.num("ref", 0)), m = static_cast<int>(a.num("meas", 1));
    if (r >= d->channels || m >= d->channels) return fail("channel out of range");
    const auto x = d->channel(r), y = d->channel(m);
    dsp::DelayFinderConfig cfg{a.num("low", 100.0), a.num("high", 10000.0), a.num("max-ms", 1000.0) / 1000.0};
    const auto e = dsp::findDelay(std::span<const float>(x), std::span<const float>(y), d->sampleRate, cfg);
    print(std::format("delay {:.4f} ms ({:.2f} samples)  confidence {:.2f}  peak/noise {:.1f} dB  polarity {}\n", e.delaySeconds * 1000.0,
                      e.delaySamples, e.confidence, e.peakToNoiseDb, e.inverted ? "INVERTED" : "normal"));
    return e.valid ? 0 : 2;
}

int cmdSpl(const Args& a) {
    if (a.positional.empty()) return fail("missing file");
    auto d = load(a.positional[0]);
    if (!d) return 1;
    const int ch = static_cast<int>(a.num("channel", 0));
    if (ch >= d->channels) return fail("channel out of range");
    dsp::SplMeter m;
    dsp::SplConfig c;
    c.sampleRate = d->sampleRate;
    c.calibrationOffsetDb = a.num("cal-offset", 0.0);
    c.leqWindowSeconds = static_cast<int>(a.num("leq-window", 60));
    m.configure(c);
    const auto x = d->channel(ch);
    m.process(x.data(), x.size());
    const auto l = m.levels();
    const char* unit = a.has("cal-offset") ? "dB" : "dBFS";
    print(std::format("duration {:.1f} s  (levels in {}{})\n", l.elapsedSeconds, unit, a.has("cal-offset") ? " SPL" : ", uncalibrated"));
    print(std::format("LAeq {:.1f}  LCeq {:.1f}  LZeq {:.1f}  (C-A {:.1f})\n", l.laeqTotal, l.lceqTotal, l.lzeqTotal, l.lceqTotal - l.laeqTotal));
    print(std::format("LAFmax {:.1f}  LAFmin {:.1f}  LASmax {:.1f}  LCpeak max {:.1f}  LZpeak max {:.1f}\n", l.lafMax, l.lafMin, l.lasMax,
                      l.lcpkMax, l.lzpkMax));
    print(std::format("L10 {:.1f}  L50 {:.1f}  L90 {:.1f}\n", l.l10, l.l50, l.l90));
    if (a.has("cal-offset"))
        print(std::format("OSHA dose {:.2f} % (TWA {:.1f})   NIOSH dose {:.2f} % (TWA {:.1f})\n", l.oshaDosePercent, l.oshaTwa, l.nioshDosePercent,
                          l.nioshTwa));
    print("octave Leq (last window):");
    for (std::size_t b = 0; b < l.octaveCenters.size(); ++b) print(std::format(" {}:{:.1f}", dsp::frequencyLabel(l.octaveCenters[b]), l.octaveLeq[b]));
    print("\n");
    return 0;
}

int cmdIr(const Args& a) {
    if (a.positional.empty()) return fail("missing file");
    auto d = load(a.positional[0]);
    if (!d) return 1;
    const int ch = static_cast<int>(a.num("channel", 0));
    if (ch >= d->channels) return fail("channel out of range");
    const auto ir = d->channelDouble(ch);
    dsp::IrAnalysisConfig cfg;
    cfg.bandFraction = static_cast<int>(a.num("bands", 1));
    cfg.fMin = cfg.bandFraction == 3 ? 50.0 : 63.0;
    cfg.computeSti = true;
    if (a.has("speech")) {
        cfg.sti.applyMaskingAndThreshold = true;
        cfg.sti.speechLevelDb = dsp::speechOctaveLevels(a.num("speech", 60.0));
        if (a.has("noise")) {
            cfg.sti.applyNoise = true;
            std::string s = a.get("noise");
            std::size_t pos = 0;
            for (std::size_t k = 0; k < 7; ++k) {
                const auto e = s.find(',', pos);
                cfg.sti.noiseLevelDb[k] = std::stod(s.substr(pos, e - pos));
                pos = e == std::string::npos ? s.size() : e + 1;
            }
        }
    }
    const auto r = dsp::analyzeImpulseResponse(ir, d->sampleRate, cfg, static_cast<std::size_t>(a.num("zero-index", 0)));
    if (!r.valid) return fail("analysis failed (impulse response too short?)");
    print(std::format("onset {:.2f} ms  peak {:.2f} ms  distance {:.2f} m (c = {:.1f} m/s)\n", r.onsetMs, r.peakMs, r.distanceM, cfg.speedOfSound));
    auto row = [&](const dsp::BandParameters& b) {
        auto v = [](double x, const char* f) { return std::isfinite(x) ? std::vformat(f, std::make_format_args(x)) : std::string("    -"); };
        // '!' marks a decay time below the ISO 3382 dynamic-range requirement
        auto flag = [](const dsp::DecayFit& fit, bool ok) { return fit.valid && !ok ? "!" : " "; };
        print(std::format("{:>6} {}{} {}{} {}{} {} {} {} {} {} {} {}{}\n", b.label, v(b.edt.seconds, "{:6.2f}"), flag(b.edt, b.edtRangeOk),
                          v(b.t20.seconds, "{:6.2f}"), flag(b.t20, b.t20RangeOk), v(b.t30.seconds, "{:6.2f}"), flag(b.t30, b.t30RangeOk),
                          v(b.c50, "{:6.1f}"), v(b.c80, "{:6.1f}"), v(b.d50 * 100.0, "{:6.1f}"), v(b.tsMs, "{:6.0f}"), v(b.inrDb, "{:6.1f}"),
                          v(b.truncationSeconds, "{:6.2f}"), v(b.curvaturePercent, "{:6.1f}"), b.lundebyConverged ? "" : "  *"));
    };
    print("  band     EDT     T20     T30    C50    C80   D50%   Ts ms  INR dB trunc s curv%\n");
    row(r.broadbandZ);
    row(r.broadbandA);
    for (const auto& b : r.bands) row(b);
    print("  ! = below the ISO 3382 dynamic-range requirement (INR >= 20/35/45 dB for EDT/T20/T30)   * = Lundeby did not converge\n");
    if (r.sti.valid)
        print(std::format("STI {:.3f} ({})  STIPA {:.3f}  CIS {:.3f}  ALcons {:.1f} %{}\n", r.sti.sti, dsp::stiQualification(r.sti.sti), r.sti.stipa,
                          r.sti.cis, r.sti.alconsPercent, r.sti.maskingApplied ? "  [masking+threshold]" : "  [no level corrections]"));
    if (!r.reflections.empty()) {
        print("reflections (re direct sound):\n");
        for (const auto& f : r.reflections) print(std::format("  +{:7.2f} ms  {:6.1f} dB  path +{:.2f} m\n", f.timeMs, f.levelDb, f.pathDifferenceM));
    }
    if (a.has("json")) {
        nlohmann::json j;
        j["onsetMs"] = r.onsetMs;
        j["peakMs"] = r.peakMs;
        j["distanceM"] = r.distanceM;
        auto band = [](const dsp::BandParameters& b) {
            return nlohmann::json{{"label", b.label},        {"edt", b.edt.seconds},          {"t20", b.t20.seconds},
                                  {"t30", b.t30.seconds},     {"c50", b.c50},                  {"c80", b.c80},
                                  {"d50", b.d50},             {"tsMs", b.tsMs},                {"inrDb", b.inrDb},
                                  {"edtRangeOk", b.edtRangeOk}, {"t20RangeOk", b.t20RangeOk}, {"t30RangeOk", b.t30RangeOk},
                                  {"rt", b.rt},               {"rtSource", b.rtSource},        {"rtRangeOk", b.rtRangeOk}};
        };
        j["bands"] = nlohmann::json::array();
        j["bands"].push_back(band(r.broadbandZ));
        j["bands"].push_back(band(r.broadbandA));
        for (const auto& b : r.bands) j["bands"].push_back(band(b));
        j["sti"] = {{"sti", r.sti.sti}, {"stipa", r.sti.stipa}, {"cis", r.sti.cis}, {"alcons", r.sti.alconsPercent}};
        std::ofstream(a.get("json")) << j.dump(1);
    }
    return 0;
}

int cmdDeconvolve(const Args& a) {
    if (a.positional.empty() || !a.has("out")) return fail("usage: deconvolve <recording> --out ir.wav");
    auto d = load(a.positional[0]);
    if (!d) return 1;
    dsp::SweepSpec sw;
    sw.fStart = a.num("start", 20.0);
    sw.fEnd = std::min(a.num("end", 20000.0), d->sampleRate / 2.0);
    sw.seconds = a.num("seconds", 5.0);
    sw.amplitude = dsp::dbToAmplitude(a.num("level", -20.0));
    const auto x = dsp::makeSweep(sw, d->sampleRate);
    const auto y = d->channelDouble(static_cast<int>(a.num("channel", 0)));
    const auto h = dsp::deconvolve(y, x, d->sampleRate, static_cast<std::size_t>(a.num("length", 131072)), {sw.fStart, sw.fEnd});
    audio::AudioData out;
    out.sampleRate = d->sampleRate;
    out.channels = 1;
    out.samples.assign(h.begin(), h.end());
    std::string err;
    if (!audio::writeWavFile(a.get("out"), out, audio::SampleFormat::Float32, &err)) return fail(err);
    print(std::format("wrote {} samples to {}\n", h.size(), a.get("out")));
    return 0;
}

int cmdGenerate(const Args& a) {
    if (a.positional.empty() || !a.has("out")) return fail("usage: generate <type> --out file.wav");
    auto type = dsp::signalTypeFromName(a.positional[0]);
    if (!type) return fail("unknown signal type " + a.positional[0]);
    dsp::SignalSpec s;
    s.type = *type;
    s.levelDbfs = a.num("level", -20.0);
    s.frequency = a.num("freq", 1000.0);
    s.frequency2 = a.num("freq2", 1250.0);
    s.slopeDbPerOctave = a.num("slope", -3.0);
    s.sweepStartHz = a.num("start", 20.0);
    s.sweepEndHz = a.num("end", 20000.0);
    s.sweepSeconds = a.num("sweep-seconds", 5.0);
    s.sweepSilenceSeconds = a.num("silence", 1.0);
    s.periodLog2 = static_cast<int>(a.num("period-log2", 16));
    s.loop = true;
    if (s.levelDbfs > 0.0) return fail("level above 0 dBFS");
    const double fs = a.num("rate", 48000.0);
    const int channels = static_cast<int>(a.num("channels", 1));
    const auto frames = static_cast<std::size_t>(a.num("seconds", 10.0) * fs);
    audio::AudioData out;
    out.sampleRate = fs;
    out.channels = channels;
    out.samples.assign(frames * static_cast<std::size_t>(channels), 0.0f);
    std::vector<float> buf(frames);
    for (int c = 0; c < channels; ++c) {
        auto src = dsp::makeSignalSource(s, fs, a.has("decorrelate") ? static_cast<std::uint64_t>(c) : 0);
        src->render(buf.data(), frames);
        for (std::size_t i = 0; i < frames; ++i) out.samples[i * static_cast<std::size_t>(channels) + static_cast<std::size_t>(c)] = buf[i];
    }
    std::string err;
    if (!audio::writeWavFile(a.get("out"), out, audio::SampleFormat::Float32, &err)) return fail(err);
    print(std::format("wrote {:.1f} s of {} at {:.1f} dBFS to {}\n", static_cast<double>(frames) / fs, dsp::signalTypeName(s.type), s.levelDbfs, a.get("out")));
    return 0;
}

int cmdLogVerify(const Args& a) {
    if (a.positional.empty()) return fail("missing database path");
    data::DataLibrary lib(a.positional[0]);
    if (!lib.ok()) return fail(lib.lastError());
    int bad = 0;
    for (const auto& l : lib.splLogs()) {
        if (a.positional.size() > 1 && std::to_string(l.id) != a.positional[1]) continue;
        const auto r = lib.verifySplLog(l.id);
        print(std::format("log {} '{}': {} - {}\n", l.id, l.name, r.ok ? "OK" : "FAILED", r.message));
        bad += r.ok ? 0 : 1;
    }
    return bad ? 3 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    const Args a = parse(argc, argv, 2);
    try {
        if (cmd == "devices") return cmdDevices(a);
        if (cmd == "monitor") return cmdMonitor(a);
        if (cmd == "output-test") return cmdOutputTest(a);
        if (cmd == "rta") return cmdRta(a);
        if (cmd == "tf") return cmdTf(a);
        if (cmd == "delay") return cmdDelay(a);
        if (cmd == "spl") return cmdSpl(a);
        if (cmd == "ir") return cmdIr(a);
        if (cmd == "deconvolve") return cmdDeconvolve(a);
        if (cmd == "generate") return cmdGenerate(a);
        if (cmd == "log-verify") return cmdLogVerify(a);
        if (cmd == "version") {
            print("AETHER 0.1.0 - GPL-3.0-or-later\n");
            return 0;
        }
    } catch (const std::exception& e) {
        return fail(e.what());
    }
    return usage();
}
