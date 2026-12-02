// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/data/model.hpp"

#include "aether/audio/audio_file.hpp"
#include "aether/data/json_io.hpp"
#include "aether/dsp/random.hpp"
#include "aether/dsp/weighting.hpp"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <format>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#endif

namespace aether::data {

namespace fs = std::filesystem;

std::string_view traceKindName(TraceKind k) {
    switch (k) {
        case TraceKind::Spectrum: return "Spectrum";
        case TraceKind::Transfer: return "Transfer";
        case TraceKind::Impulse: return "Impulse";
    }
    return "Spectrum";
}

std::string newId() {
    static dsp::Random rng(static_cast<std::uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()));
    return std::format("{:016x}{:08x}", rng.next(), static_cast<std::uint32_t>(rng.next()));
}

std::string nowUtc() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

Trace traceFromSpectrum(const engine::SpectrumResult& r, std::string name, std::string source) {
    Trace t;
    t.id = newId();
    t.name = std::move(name);
    t.kind = TraceKind::Spectrum;
    t.createdUtc = nowUtc();
    t.source = std::move(source);
    t.sampleRate = r.sampleRate;
    t.fftSize = r.fftSize;
    t.calibrated = r.calibrated;
    t.offsetDb = r.offsetDb;
    if (!r.bandDb.empty()) {
        t.freq = r.bandCenters;
        t.magnitudeDb = r.bandDb;
        t.averaging = "banded";
    } else {
        t.freq = r.freq;
        t.magnitudeDb = r.lineDb;
    }
    return t;
}

Trace traceFromTransfer(const engine::TransferResult& r, std::string name, std::string source) {
    Trace t;
    t.id = newId();
    t.name = std::move(name);
    t.kind = TraceKind::Transfer;
    t.createdUtc = nowUtc();
    t.source = std::move(source);
    t.sampleRate = r.sampleRate;
    t.delayMs = r.delayMs;
    t.freq = r.freq;
    t.magnitudeDb = r.magnitudeDb;
    t.phaseDeg = r.phaseDeg;
    t.coherence = r.coherence;
    t.groupDelayMs = r.groupDelayMs;
    return t;
}

namespace {

// Value of trace `t` at frequency f (log-frequency interpolation; magnitude in dB, phase via complex).
dsp::ResponsePoint sampleTrace(const Trace& t, double f) {
    dsp::ResponsePoint p;
    if (t.freq.empty()) return p;
    auto it = std::lower_bound(t.freq.begin(), t.freq.end(), f);
    std::size_t i = static_cast<std::size_t>(it - t.freq.begin());
    auto pointAt = [&](std::size_t k) {
        dsp::ResponsePoint q;
        q.magnitude = dsp::dbToAmplitude(t.magnitudeDb[k]);
        q.phase = k < t.phaseDeg.size() ? dsp::degToRad(t.phaseDeg[k]) : 0.0;
        q.coherence = k < t.coherence.size() ? t.coherence[k] : 1.0;
        return q;
    };
    if (i < t.freq.size() && t.freq[i] == f) return pointAt(i);
    if (i == 0) return pointAt(0);
    if (i >= t.freq.size()) return pointAt(t.freq.size() - 1);
    const double a = std::log(f / t.freq[i - 1]) / std::log(t.freq[i] / t.freq[i - 1]);
    const auto lo = pointAt(i - 1), hi = pointAt(i);
    p.magnitude = dsp::dbToAmplitude(dsp::amplitudeToDb(lo.magnitude) + a * (dsp::amplitudeToDb(hi.magnitude) - dsp::amplitudeToDb(lo.magnitude)));
    const dsp::Complex z = std::polar(1.0, lo.phase) + a * (std::polar(1.0, hi.phase) - std::polar(1.0, lo.phase));
    p.phase = std::arg(z);
    p.coherence = lo.coherence + a * (hi.coherence - lo.coherence);
    return p;
}

std::vector<double> parseNumbers(const std::string& line) {
    std::vector<double> v;
    std::string tok;
    auto flush = [&] {
        if (tok.empty()) return;
        char* end = nullptr;
        const double x = std::strtod(tok.c_str(), &end);
        if (end && *end == '\0') v.push_back(x);
        else v.push_back(std::nan(""));
        tok.clear();
    };
    for (char c : line) {
        if (c == ',' || c == ';' || c == '\t' || c == ' ' || c == '\r')
            flush();
        else
            tok.push_back(c);
    }
    flush();
    return v;
}

}  // namespace

std::optional<Trace> averageTraces(const std::vector<const Trace*>& traces, dsp::TraceAverageType type, std::string name,
                                   std::string* error) {
    if (traces.empty() || !traces.front()) {
        if (error) *error = "no traces selected";
        return std::nullopt;
    }
    const Trace& ref = *traces.front();
    for (const Trace* t : traces) {
        if (!t || t->kind != ref.kind || t->kind == TraceKind::Impulse) {
            if (error) *error = "traces must be all spectrum or all transfer-function traces";
            return std::nullopt;
        }
    }
    if (ref.kind == TraceKind::Spectrum && (type == dsp::TraceAverageType::Vector || type == dsp::TraceAverageType::CoherenceWeighted)) {
        if (error) *error = "spectrum traces have no phase or coherence: use power, linear or dB averaging";
        return std::nullopt;
    }
    Trace out = ref;
    out.id = newId();
    out.name = std::move(name);
    out.createdUtc = nowUtc();
    out.source = std::format("{} average of {} traces", dsp::traceAverageName(type), traces.size());
    out.ir.clear();
    std::vector<dsp::ResponsePoint> pts;
    std::vector<dsp::Complex> h(ref.freq.size());
    for (std::size_t i = 0; i < ref.freq.size(); ++i) {
        pts.clear();
        for (const Trace* t : traces) pts.push_back(sampleTrace(*t, ref.freq[i]));
        const auto a = dsp::averageResponses(pts, type);
        out.magnitudeDb[i] = static_cast<float>(dsp::amplitudeToDb(a.magnitude));
        if (ref.kind == TraceKind::Transfer) {
            if (i < out.phaseDeg.size()) out.phaseDeg[i] = static_cast<float>(dsp::radToDeg(a.phase));
            if (i < out.coherence.size()) out.coherence[i] = static_cast<float>(a.coherence);
            h[i] = std::polar(a.magnitude, a.phase);
        }
    }
    if (ref.kind == TraceKind::Transfer) {
        const auto gd = dsp::groupDelay(out.freq, h);
        out.groupDelayMs.resize(gd.size());
        for (std::size_t i = 0; i < gd.size(); ++i) out.groupDelayMs[i] = static_cast<float>(gd[i] * 1000.0);
    }
    return out;
}

bool exportTraceText(const Trace& t, const fs::path& path, std::string* error) {
    std::ofstream o(path);
    if (!o) {
        if (error) *error = "cannot write " + path.string();
        return false;
    }
    o << "# AETHER trace export\n# name: " << t.name << "\n# kind: " << traceKindName(t.kind) << "\n# created: " << t.createdUtc
      << "\n# source: " << t.source << "\n# units: " << (t.calibrated ? "dB SPL" : "dBFS / dB") << "\n";
    if (t.kind == TraceKind::Impulse) {
        o << "time_ms,amplitude\n";
        for (std::size_t i = 0; i < t.ir.size(); ++i)
            o << std::format("{:.6f},{:.9g}\n", (static_cast<double>(i) - static_cast<double>(t.irZeroIndex)) * 1000.0 / t.sampleRate, t.ir[i]);
        return static_cast<bool>(o);
    }
    const bool tf = t.kind == TraceKind::Transfer;
    o << (tf ? "frequency_hz,magnitude_db,phase_deg,coherence\n" : "frequency_hz,magnitude_db\n");
    for (std::size_t i = 0; i < t.freq.size(); ++i) {
        if (tf)
            o << std::format("{:.6f},{:.4f},{:.3f},{:.4f}\n", t.freq[i], t.magnitudeDb[i], i < t.phaseDeg.size() ? t.phaseDeg[i] : 0.0f,
                             i < t.coherence.size() ? t.coherence[i] : 1.0f);
        else
            o << std::format("{:.6f},{:.4f}\n", t.freq[i], t.magnitudeDb[i]);
    }
    return static_cast<bool>(o);
}

std::optional<Trace> importTraceText(const fs::path& path, std::string* error) {
    std::ifstream in(path);
    if (!in) {
        if (error) *error = "cannot open " + path.string();
        return std::nullopt;
    }
    Trace t;
    t.id = newId();
    t.name = path.stem().string();
    t.createdUtc = nowUtc();
    t.source = "Imported: " + path.filename().string();
    std::string line;
    std::size_t cols = 0;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#' || line[0] == '*' || line[0] == ';') continue;
        auto v = parseNumbers(line);
        if (v.size() < 2 || std::isnan(v[0]) || std::isnan(v[1]) || v[0] <= 0.0) continue;  // header or junk
        if (!t.freq.empty() && v[0] <= t.freq.back()) continue;                           // keep increasing grid
        cols = std::max(cols, v.size());
        t.freq.push_back(v[0]);
        t.magnitudeDb.push_back(static_cast<float>(v[1]));
        if (v.size() >= 3 && !std::isnan(v[2])) t.phaseDeg.push_back(static_cast<float>(v[2]));
        if (v.size() >= 4 && !std::isnan(v[3])) t.coherence.push_back(static_cast<float>(v[3]));
    }
    if (t.freq.size() < 2) {
        if (error) *error = "no frequency/magnitude data found";
        return std::nullopt;
    }
    if (t.phaseDeg.size() == t.freq.size()) {
        t.kind = TraceKind::Transfer;
        if (t.coherence.size() != t.freq.size()) t.coherence.assign(t.freq.size(), 1.0f);
        std::vector<dsp::Complex> h(t.freq.size());
        for (std::size_t i = 0; i < h.size(); ++i) h[i] = std::polar(dsp::dbToAmplitude(t.magnitudeDb[i]), dsp::degToRad(t.phaseDeg[i]));
        const auto gd = dsp::groupDelay(t.freq, h);
        for (double g : gd) t.groupDelayMs.push_back(static_cast<float>(g * 1000.0));
    } else {
        t.kind = TraceKind::Spectrum;
        t.phaseDeg.clear();
        t.coherence.clear();
    }
    return t;
}

// ------------------------------------------------------------------------------------------------
double TargetCurve::at(double f) const {
    return dsp::Curve(points).at(f) + offsetDb;
}

std::vector<TargetCurve> builtinTargets() {
    std::vector<TargetCurve> r;
    auto add = [&](std::string id, std::string name, std::vector<std::pair<double, double>> pts, double tol, std::string notes) {
        TargetCurve t;
        t.id = std::move(id);
        t.name = std::move(name);
        t.points = std::move(pts);
        t.toleranceUpperDb = tol;
        t.toleranceLowerDb = tol;
        t.builtin = true;
        t.notes = std::move(notes);
        r.push_back(std::move(t));
    };
    add("flat", "Flat", {{20.0, 0.0}, {20000.0, 0.0}}, 3.0, "0 dB, +/-3 dB window");
    add("tilt1", "Tilt -1 dB/octave", {{20.0, 5.64}, {1000.0, 0.0}, {20000.0, -4.32}}, 3.0, "relative to 1 kHz");
    add("tilt3", "Tilt -3 dB/octave", {{20.0, 16.93}, {1000.0, 0.0}, {20000.0, -12.97}}, 3.0, "pink-like slope, relative to 1 kHz");
    add("lfshelf", "LF shelf +6 dB, tilt -1 dB/oct",
        {{20.0, 11.6}, {40.0, 10.6}, {63.0, 9.4}, {100.0, 7.0}, {160.0, 4.0}, {250.0, 2.0}, {500.0, 1.0}, {1000.0, 0.0}, {20000.0, -4.32}}, 3.0,
        "typical live-sound house curve starting point");
    add("xcurve", "X-curve (approximation)", {{20.0, 0.0}, {2000.0, 0.0}, {10000.0, -6.97}, {16000.0, -9.0}, {20000.0, -10.0}}, 3.0,
        "approximation: flat to 2 kHz, -3 dB/octave above; not the normative ISO 2969 / SMPTE ST 202 tolerance");
    return r;
}

double fitTargetOffset(const TargetCurve& t, const std::vector<double>& freq, const std::vector<float>& db, double fLo, double fHi) {
    double s = 0.0;
    std::size_t n = 0;
    TargetCurve raw = t;
    raw.offsetDb = 0.0;
    for (std::size_t i = 0; i < freq.size() && i < db.size(); ++i) {
        if (freq[i] < fLo || freq[i] > fHi) continue;
        s += db[i] - raw.at(freq[i]);
        ++n;
    }
    return n ? s / static_cast<double>(n) : 0.0;
}

double toleranceCompliance(const TargetCurve& t, const std::vector<double>& freq, const std::vector<float>& db, double fLo, double fHi) {
    std::size_t in = 0, n = 0;
    for (std::size_t i = 0; i < freq.size() && i < db.size(); ++i) {
        if (freq[i] < fLo || freq[i] > fHi) continue;
        const double d = db[i] - t.at(freq[i]);
        ++n;
        if (d <= t.toleranceUpperDb && d >= -t.toleranceLowerDb) ++in;
    }
    return n ? static_cast<double>(in) / static_cast<double>(n) : 0.0;
}

bool exportTargetText(const TargetCurve& t, const fs::path& path, std::string* error) {
    std::ofstream o(path);
    if (!o) {
        if (error) *error = "cannot write " + path.string();
        return false;
    }
    o << "# AETHER target curve\n# name: " << t.name << "\n# tolerance: +" << t.toleranceUpperDb << " / -" << t.toleranceLowerDb
      << " dB\nfrequency_hz,level_db\n";
    for (const auto& [f, db] : t.points) o << std::format("{:.6f},{:.4f}\n", f, db);
    return static_cast<bool>(o);
}

std::optional<TargetCurve> importTargetText(const fs::path& path, std::string* error) {
    auto tr = importTraceText(path, error);
    if (!tr) return std::nullopt;
    TargetCurve t;
    t.id = newId();
    t.name = tr->name;
    for (std::size_t i = 0; i < tr->freq.size(); ++i) t.points.emplace_back(tr->freq[i], tr->magnitudeDb[i]);
    t.toleranceUpperDb = t.toleranceLowerDb = 3.0;
    t.visible = true;
    return t;
}

// ------------------------------------------------------------------------------------------------
std::vector<GeneratorPreset> defaultGeneratorPresets() {
    std::vector<GeneratorPreset> p;
    auto add = [&](std::string name, dsp::SignalType type, double level, auto&& tweak) {
        GeneratorPreset g;
        g.name = std::move(name);
        g.settings.name = g.name;
        g.settings.signal.type = type;
        g.settings.signal.levelDbfs = level;
        tweak(g.settings);
        p.push_back(std::move(g));
    };
    auto none = [](engine::GeneratorSettings&) {};
    add("Pink noise -30 dBFS", dsp::SignalType::PinkNoise, -30.0, none);
    add("Pink noise -20 dBFS", dsp::SignalType::PinkNoise, -20.0, none);
    add("Pseudorandom pink 64k", dsp::SignalType::PseudoRandomPink, -24.0, [](auto& s) { s.signal.periodLog2 = 16; });
    add("White noise -30 dBFS", dsp::SignalType::WhiteNoise, -30.0, none);
    add("Sine 1 kHz -20 dBFS", dsp::SignalType::Sine, -20.0, [](auto& s) { s.signal.frequency = 1000.0; });
    add("Sine 100 Hz -20 dBFS", dsp::SignalType::Sine, -20.0, [](auto& s) { s.signal.frequency = 100.0; });
    add("Pink sweep 20-20k 5 s", dsp::SignalType::LogSweep, -20.0, [](auto& s) {
        s.signal.sweepSeconds = 5.0;
        s.signal.sweepSilenceSeconds = 2.0;
    });
    add("Band-limited pink (SMPTE-style)", dsp::SignalType::BandLimitedPink, -24.0, none);
    add("Speech-weighted noise", dsp::SignalType::SpeechNoise, -24.0, none);
    add("Multi-mono pink -30 dBFS", dsp::SignalType::PinkNoise, -30.0, [](auto& s) { s.mode = engine::GeneratorMode::MultiMono; });
    return p;
}

bool saveSession(const SessionDocument& s, const fs::path& folder, std::string* error) {
    std::error_code ec;
    fs::create_directories(folder / "ir", ec);
    if (ec) {
        if (error) *error = "cannot create " + folder.string() + ": " + ec.message();
        return false;
    }
    SessionDocument copy = s;
    copy.modifiedUtc = nowUtc();
    if (copy.createdUtc.empty()) copy.createdUtc = copy.modifiedUtc;
    for (const Trace& t : s.traces) {
        if (t.kind != TraceKind::Impulse || t.ir.empty()) continue;
        audio::AudioData d;
        d.sampleRate = t.sampleRate;
        d.channels = 1;
        d.samples = t.ir;
        if (!audio::writeWavFile(folder / "ir" / (t.id + ".wav"), d, audio::SampleFormat::Float32, error)) return false;
    }
    const fs::path tmp = folder / "session.json.tmp";
    {
        std::ofstream o(tmp, std::ios::trunc);
        if (!o) {
            if (error) *error = "cannot write " + tmp.string();
            return false;
        }
        o << toJson(copy).dump(1);
        if (!o) {
            if (error) *error = "write failed";
            return false;
        }
    }
    fs::rename(tmp, folder / "session.json", ec);  // atomic replace on the same volume
    if (ec) {
        if (error) *error = ec.message();
        return false;
    }
    return true;
}

std::optional<SessionDocument> loadSession(const fs::path& folder, std::string* error) {
    const fs::path file = fs::is_directory(folder) ? folder / "session.json" : folder;
    std::ifstream in(file);
    if (!in) {
        if (error) *error = "cannot open " + file.string();
        return std::nullopt;
    }
    try {
        const auto j = nlohmann::json::parse(in);
        SessionDocument s;
        fromJson(j, s);
        const fs::path dir = file.parent_path();
        for (Trace& t : s.traces) {
            if (t.kind != TraceKind::Impulse) continue;
            if (auto d = audio::readAudioFile(dir / "ir" / (t.id + ".wav"))) {
                t.ir = d->samples;
                t.sampleRate = d->sampleRate;
            }
        }
        return s;
    } catch (const std::exception& e) {
        if (error) *error = std::string("invalid session file: ") + e.what();
        return std::nullopt;
    }
}

fs::path defaultDataDirectory() {
#ifdef _WIN32
    if (const char* p = std::getenv("LOCALAPPDATA")) return fs::path(p) / "AETHER";
#endif
    if (const char* h = std::getenv("HOME")) return fs::path(h) / ".local" / "share" / "aether";
    return fs::temp_directory_path() / "aether";
}

RecoveryManager::RecoveryManager(fs::path dir) : dir_(std::move(dir)) {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    crashed_ = fs::exists(dir_ / "running.lock") && fs::exists(dir_ / "session.json");
    std::ofstream(dir_ / "running.lock") << nowUtc();
}

std::optional<SessionDocument> RecoveryManager::recover(std::string* error) const { return loadSession(dir_, error); }

bool RecoveryManager::autosave(const SessionDocument& s, std::string* error) { return saveSession(s, dir_, error); }

void RecoveryManager::markCleanShutdown() {
    std::error_code ec;
    fs::remove(dir_ / "running.lock", ec);
}

}  // namespace aether::data
