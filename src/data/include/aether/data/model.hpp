// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/audio/types.hpp"
#include "aether/dsp/averaging.hpp"
#include "aether/engine/channels.hpp"
#include "aether/engine/engines.hpp"
#include "aether/engine/generator.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aether::data {

enum class TraceKind { Spectrum, Transfer, Impulse };
[[nodiscard]] std::string_view traceKindName(TraceKind k);

// A captured measurement. Spectrum traces use magnitudeDb only; transfer traces add phase, coherence and
// group delay; impulse traces hold the IR samples (stored as a WAV file next to the session).
struct Trace {
    std::string id;
    std::string name;
    TraceKind kind = TraceKind::Spectrum;
    std::string color = "#4FC3F7";
    bool visible = true;
    std::string folder;          // grouping in the trace list
    std::string createdUtc;
    std::string source;          // engine name
    std::string channels;        // "Ref: ..., Meas: ..."
    std::string notes;
    double sampleRate = 0.0;
    std::size_t fftSize = 0;
    std::string averaging;
    double delayMs = 0.0;
    bool calibrated = false;     // magnitudes in dB SPL
    double offsetDb = 0.0;
    // Alignment offsets (transfer functions): applied when the trace is drawn, summed or aligned; the measured
    // data stays unchanged. Positive delay = this source later.
    double alignDelayMs = 0.0;
    double alignGainDb = 0.0;
    bool alignInvert = false;
    nlohmann::json settings;     // engine configuration at capture time
    std::vector<double> freq;
    std::vector<float> magnitudeDb, phaseDeg, coherence, groupDelayMs;
    std::vector<float> ir;       // impulse response
    std::size_t irZeroIndex = 0;
};

[[nodiscard]] std::string newId();
[[nodiscard]] std::string nowUtc();

[[nodiscard]] Trace traceFromSpectrum(const engine::SpectrumResult& r, std::string name, std::string source);
[[nodiscard]] Trace traceFromTransfer(const engine::TransferResult& r, std::string name, std::string source);

// Stored-trace (spatial) averaging. All traces must be the same kind; grids are matched to the first trace by
// log-frequency interpolation. Spectrum traces only support Power, Linear and Polar (dB) averaging.
[[nodiscard]] std::optional<Trace> averageTraces(const std::vector<const Trace*>& traces, dsp::TraceAverageType type,
                                                 std::string name, std::string* error = nullptr);

// Text export/import: CSV or tab/space separated, columns freq, magnitude dB [, phase deg [, coherence]].
bool exportTraceText(const Trace& t, const std::filesystem::path& path, std::string* error = nullptr);
[[nodiscard]] std::optional<Trace> importTraceText(const std::filesystem::path& path, std::string* error = nullptr);

// ------------------------------------------------------------------------------------------------
struct TargetCurve {
    std::string id;
    std::string name;
    std::vector<std::pair<double, double>> points;  // frequency Hz, level dB (relative)
    double toleranceUpperDb = 0.0;                   // tolerance window around the curve (0 = none)
    double toleranceLowerDb = 0.0;
    double offsetDb = 0.0;                           // display alignment against a trace
    std::string color = "#FFD54F";
    bool visible = false;
    bool builtin = false;
    std::string notes;

    [[nodiscard]] double at(double f) const;
};

[[nodiscard]] std::vector<TargetCurve> builtinTargets();
// Offset that best aligns the target to a trace in [fLo, fHi] (mean of the dB difference).
[[nodiscard]] double fitTargetOffset(const TargetCurve& t, const std::vector<double>& freq, const std::vector<float>& db,
                                     double fLo = 100.0, double fHi = 10000.0);
// Fraction of points inside the tolerance window, in [fLo, fHi].
[[nodiscard]] double toleranceCompliance(const TargetCurve& t, const std::vector<double>& freq, const std::vector<float>& db,
                                         double fLo = 20.0, double fHi = 20000.0);
bool exportTargetText(const TargetCurve& t, const std::filesystem::path& path, std::string* error = nullptr);
[[nodiscard]] std::optional<TargetCurve> importTargetText(const std::filesystem::path& path, std::string* error = nullptr);

// ------------------------------------------------------------------------------------------------
struct GeneratorPreset {
    std::string name;
    engine::GeneratorSettings settings;
};

struct EngineDoc {
    engine::EngineKind kind = engine::EngineKind::Spectrum;
    std::string name;
    std::string color = "#4FC3F7";
    bool visible = true;
    bool active = true;
    nlohmann::json config;       // kind-specific configuration
    std::vector<std::string> sources;  // live-average source engine names
    std::string averageType;
};

struct SessionDocument {
    int formatVersion = 1;
    std::string name = "Untitled";
    std::string createdUtc;
    std::string modifiedUtc;
    double sampleRate = 0.0;
    std::vector<audio::StreamConfig> inputs, outputs;
    std::vector<EngineDoc> engines;
    std::vector<engine::GeneratorSettings> generators;
    std::vector<GeneratorPreset> generatorPresets;
    std::vector<Trace> traces;
    std::vector<TargetCurve> targets;
    std::map<std::string, engine::Calibration> calibrations;  // by channel key
    std::map<std::string, std::string> channelNames;          // by channel key
    double safetyLimitDbfs = engine::kDefaultSafetyLimitDbfs;
    nlohmann::json ui;  // workspace layout (tabs, windows, plot settings)
    std::string notes;
};

[[nodiscard]] std::vector<GeneratorPreset> defaultGeneratorPresets();

// A session is a folder "<name>.aether" containing session.json and ir/<trace id>.wav.
bool saveSession(const SessionDocument& s, const std::filesystem::path& folder, std::string* error = nullptr);
[[nodiscard]] std::optional<SessionDocument> loadSession(const std::filesystem::path& folder, std::string* error = nullptr);

// Crash recovery: a lock file marks a running instance; a recovery copy is written periodically.
class RecoveryManager {
public:
    explicit RecoveryManager(std::filesystem::path dir);
    // Returns true if the previous run did not shut down cleanly and a recovery copy exists.
    [[nodiscard]] bool previousRunCrashed() const { return crashed_; }
    [[nodiscard]] std::optional<SessionDocument> recover(std::string* error = nullptr) const;
    bool autosave(const SessionDocument& s, std::string* error = nullptr);
    void markCleanShutdown();
    [[nodiscard]] const std::filesystem::path& directory() const { return dir_; }

private:
    std::filesystem::path dir_;
    bool crashed_ = false;
};

[[nodiscard]] std::filesystem::path defaultDataDirectory();  // %LOCALAPPDATA%/AETHER

}  // namespace aether::data
