// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/data/json_io.hpp"

#include "aether/dsp/window.hpp"

namespace aether::data {

using nlohmann::json;

namespace {

template <class T>
void get(const json& j, const char* key, T& v) {
    if (auto it = j.find(key); it != j.end() && !it->is_null()) {
        try {
            v = it->get<T>();
        } catch (const json::exception&) {
            // keep the default on type mismatch (forward/backward compatibility)
        }
    }
}

std::string windowStr(dsp::WindowType w) { return std::string(dsp::windowName(w)); }
dsp::WindowType windowFrom(const json& j, const char* key, dsp::WindowType def) {
    std::string s;
    get(j, key, s);
    return dsp::windowFromName(s).value_or(def);
}
std::string avgStr(dsp::AverageMode m) { return std::string(dsp::averageModeName(m)); }
dsp::AverageMode avgFrom(const json& j, const char* key, dsp::AverageMode def) {
    std::string s;
    get(j, key, s);
    return dsp::averageModeFromName(s).value_or(def);
}

}  // namespace

json toJson(const dsp::SignalSpec& s) {
    return {{"type", dsp::signalTypeName(s.type)},
            {"levelDbfs", s.levelDbfs},
            {"frequency", s.frequency},
            {"frequency2", s.frequency2},
            {"level2Db", s.level2Db},
            {"slopeDbPerOctave", s.slopeDbPerOctave},
            {"bandLimit", s.bandLimit},
            {"highPassHz", s.highPassHz},
            {"lowPassHz", s.lowPassHz},
            {"periodLog2", s.periodLog2},
            {"sweepStartHz", s.sweepStartHz},
            {"sweepEndHz", s.sweepEndHz},
            {"sweepSeconds", s.sweepSeconds},
            {"sweepSilenceSeconds", s.sweepSilenceSeconds},
            {"loop", s.loop},
            {"seed", s.seed}};
}

void fromJson(const json& j, dsp::SignalSpec& s) {
    std::string type;
    get(j, "type", type);
    if (auto t = dsp::signalTypeFromName(type)) s.type = *t;
    get(j, "levelDbfs", s.levelDbfs);
    get(j, "frequency", s.frequency);
    get(j, "frequency2", s.frequency2);
    get(j, "level2Db", s.level2Db);
    get(j, "slopeDbPerOctave", s.slopeDbPerOctave);
    get(j, "bandLimit", s.bandLimit);
    get(j, "highPassHz", s.highPassHz);
    get(j, "lowPassHz", s.lowPassHz);
    get(j, "periodLog2", s.periodLog2);
    get(j, "sweepStartHz", s.sweepStartHz);
    get(j, "sweepEndHz", s.sweepEndHz);
    get(j, "sweepSeconds", s.sweepSeconds);
    get(j, "sweepSilenceSeconds", s.sweepSilenceSeconds);
    get(j, "loop", s.loop);
    get(j, "seed", s.seed);
}

json toJson(const engine::SpectrumConfig& c) {
    json curve = json::array();
    for (const auto& [f, db] : c.customWeighting.points()) curve.push_back({f, db});
    return {{"channel", c.channel},
            {"fftSize", c.fftSize},
            {"window", windowStr(c.window)},
            {"overlap", c.overlap},
            {"averaging", avgStr(c.averaging)},
            {"averageFrames", c.averageFrames},
            {"averageSeconds", c.averageSeconds},
            {"fifoByTime", c.fifoByTime},
            {"weighting", dsp::weightingName(c.weighting)},
            {"useCustomWeighting", c.useCustomWeighting},
            {"customWeighting", curve},
            {"bandFraction", c.bandFraction},
            {"peakHold", c.peakHold},
            {"peakDecayDbPerSecond", c.peakDecayDbPerSecond},
            {"harmonicAnalysis", c.harmonicAnalysis},
            {"fundamentalHz", c.fundamentalHz},
            {"spectrograph", c.spectrograph},
            {"spectrographColumns", c.spectrographColumns},
            {"spectrographMinHz", c.spectrographMinHz},
            {"spectrographHistory", c.spectrographHistory}};
}

void fromJson(const json& j, engine::SpectrumConfig& c) {
    get(j, "channel", c.channel);
    get(j, "fftSize", c.fftSize);
    c.window = windowFrom(j, "window", c.window);
    get(j, "overlap", c.overlap);
    c.averaging = avgFrom(j, "averaging", c.averaging);
    get(j, "averageFrames", c.averageFrames);
    get(j, "averageSeconds", c.averageSeconds);
    get(j, "fifoByTime", c.fifoByTime);
    std::string w;
    get(j, "weighting", w);
    c.weighting = dsp::weightingFromName(w).value_or(c.weighting);
    get(j, "useCustomWeighting", c.useCustomWeighting);
    if (auto it = j.find("customWeighting"); it != j.end() && it->is_array()) {
        std::vector<std::pair<double, double>> pts;
        for (const auto& p : *it)
            if (p.is_array() && p.size() == 2) pts.emplace_back(p[0].get<double>(), p[1].get<double>());
        c.customWeighting.setPoints(std::move(pts));
    }
    get(j, "bandFraction", c.bandFraction);
    get(j, "peakHold", c.peakHold);
    get(j, "peakDecayDbPerSecond", c.peakDecayDbPerSecond);
    get(j, "harmonicAnalysis", c.harmonicAnalysis);
    get(j, "fundamentalHz", c.fundamentalHz);
    get(j, "spectrograph", c.spectrograph);
    get(j, "spectrographColumns", c.spectrographColumns);
    get(j, "spectrographMinHz", c.spectrographMinHz);
    get(j, "spectrographHistory", c.spectrographHistory);
}

json toJson(const engine::TransferConfig& c) {
    return {{"reference", c.reference},
            {"measurement", c.measurement},
            {"multiTimeWindow", c.multiTimeWindow},
            {"fftSize", c.fftSize},
            {"window", windowStr(c.window)},
            {"overlap", c.overlap},
            {"averaging", avgStr(c.averaging)},
            {"averageFrames", c.averageFrames},
            {"averageSeconds", c.averageSeconds},
            {"averagingType", c.averagingType == dsp::TfAveraging::Polar ? "Polar" : "Complex"},
            {"delayMs", c.delayMs},
            {"smoothingFraction", c.smoothingFraction},
            {"invertPolarity", c.invertPolarity},
            {"minFrequency", c.minFrequency},
            {"delayFinderLowHz", c.delayFinderLowHz},
            {"delayFinderHighHz", c.delayFinderHighHz},
            {"delaySearchMs", c.delaySearchMs},
            {"trackDelay", c.trackDelay},
            {"trackIntervalSeconds", c.trackIntervalSeconds},
            {"stopTrackingWhenStable", c.stopTrackingWhenStable},
            {"stableToleranceMs", c.stableToleranceMs},
            {"stableCount", c.stableCount},
            {"applyFoundDelay", c.applyFoundDelay},
            {"signalGateDbfs", c.signalGateDbfs},
            {"compensateDrift", c.compensateDrift},
            {"driftProbeSeconds", c.driftProbeSeconds}};
}

void fromJson(const json& j, engine::TransferConfig& c) {
    get(j, "reference", c.reference);
    get(j, "measurement", c.measurement);
    get(j, "multiTimeWindow", c.multiTimeWindow);
    get(j, "fftSize", c.fftSize);
    c.window = windowFrom(j, "window", c.window);
    get(j, "overlap", c.overlap);
    c.averaging = avgFrom(j, "averaging", c.averaging);
    get(j, "averageFrames", c.averageFrames);
    get(j, "averageSeconds", c.averageSeconds);
    // Only when present: the UI applies partial updates ({"smoothingFraction": 12}), which must not reset
    // the averaging type.
    if (std::string t; j.contains("averagingType") && j["averagingType"].is_string()) {
        t = j["averagingType"].get<std::string>();
        c.averagingType = t == "Polar" ? dsp::TfAveraging::Polar : dsp::TfAveraging::Vector;
    }
    get(j, "delayMs", c.delayMs);
    get(j, "smoothingFraction", c.smoothingFraction);
    get(j, "invertPolarity", c.invertPolarity);
    get(j, "minFrequency", c.minFrequency);
    get(j, "delayFinderLowHz", c.delayFinderLowHz);
    get(j, "delayFinderHighHz", c.delayFinderHighHz);
    get(j, "delaySearchMs", c.delaySearchMs);
    get(j, "trackDelay", c.trackDelay);
    get(j, "trackIntervalSeconds", c.trackIntervalSeconds);
    get(j, "stopTrackingWhenStable", c.stopTrackingWhenStable);
    get(j, "stableToleranceMs", c.stableToleranceMs);
    get(j, "stableCount", c.stableCount);
    get(j, "applyFoundDelay", c.applyFoundDelay);
    get(j, "signalGateDbfs", c.signalGateDbfs);
    get(j, "compensateDrift", c.compensateDrift);
    get(j, "driftProbeSeconds", c.driftProbeSeconds);
}

json toJson(const engine::SplMeterConfig& c) {
    return {{"channel", c.channel},
            {"leqWindowSeconds", c.leqWindowSeconds},
            {"octaveBands", c.octaveBands},
            {"compensationDb", c.compensationDb},
            {"compensationNote", c.compensationNote},
            {"logIntervalSeconds", c.logIntervalSeconds}};
}

void fromJson(const json& j, engine::SplMeterConfig& c) {
    get(j, "channel", c.channel);
    get(j, "leqWindowSeconds", c.leqWindowSeconds);
    get(j, "octaveBands", c.octaveBands);
    get(j, "compensationDb", c.compensationDb);
    get(j, "compensationNote", c.compensationNote);
    get(j, "logIntervalSeconds", c.logIntervalSeconds);
}

json toJson(const engine::GeneratorSettings& g) {
    json routes = json::array();
    for (const auto& r : g.routes) routes.push_back({{"channel", r.channel}, {"trimDb", r.trimDb}, {"enabled", r.enabled}});
    const char* mode = g.mode == engine::GeneratorMode::MultiMono ? "MultiMono" : g.mode == engine::GeneratorMode::File ? "File" : "Mono";
    return {{"name", g.name},       {"outputDeviceId", g.outputDeviceId}, {"routes", routes},
            {"signal", toJson(g.signal)}, {"mode", mode},                  {"files", g.files},
            {"loopFiles", g.loopFiles}, {"fadeInMs", g.fadeInMs},          {"fadeOutMs", g.fadeOutMs},
            {"internalReference", g.internalReference}};
}

void fromJson(const json& j, engine::GeneratorSettings& g) {
    // Fields absent from `j` keep their value: the UI applies partial updates ({"fadeInMs": 500}), which must
    // not drop the routing or reset the mode.
    get(j, "name", g.name);
    get(j, "outputDeviceId", g.outputDeviceId);
    if (auto it = j.find("routes"); it != j.end() && it->is_array()) {
        g.routes.clear();
        for (const auto& r : *it) {
            engine::OutputRoute o;
            get(r, "channel", o.channel);
            get(r, "trimDb", o.trimDb);
            get(r, "enabled", o.enabled);
            g.routes.push_back(o);
        }
    }
    if (auto it = j.find("signal"); it != j.end()) fromJson(*it, g.signal);
    if (std::string mode; j.contains("mode") && j["mode"].is_string()) {
        mode = j["mode"].get<std::string>();
        g.mode = mode == "MultiMono" ? engine::GeneratorMode::MultiMono : mode == "File" ? engine::GeneratorMode::File : engine::GeneratorMode::Mono;
    }
    get(j, "files", g.files);
    get(j, "loopFiles", g.loopFiles);
    get(j, "fadeInMs", g.fadeInMs);
    get(j, "fadeOutMs", g.fadeOutMs);
    get(j, "internalReference", g.internalReference);
    // Safety: a loaded generator never exceeds the default safety limit until the user raises it.
    g.signal.levelDbfs = std::min(g.signal.levelDbfs, engine::kDefaultSafetyLimitDbfs);
}

json toJson(const engine::Calibration& c) {
    return {{"valid", c.valid},
            {"offsetDb", c.offsetDb},
            {"method", c.method},
            {"referenceLevelDb", c.referenceLevelDb},
            {"referenceFrequencyHz", c.referenceFrequencyHz},
            {"measuredDbfs", c.measuredDbfs},
            {"timestampUtc", c.timestampUtc},
            {"microphone", c.microphone},
            {"serial", c.serial},
            {"sensitivityMvPerPa", c.sensitivityMvPerPa},
            {"inputGainDb", c.inputGainDb},
            {"notes", c.notes}};
}

void fromJson(const json& j, engine::Calibration& c) {
    get(j, "valid", c.valid);
    get(j, "offsetDb", c.offsetDb);
    get(j, "method", c.method);
    get(j, "referenceLevelDb", c.referenceLevelDb);
    get(j, "referenceFrequencyHz", c.referenceFrequencyHz);
    get(j, "measuredDbfs", c.measuredDbfs);
    get(j, "timestampUtc", c.timestampUtc);
    get(j, "microphone", c.microphone);
    get(j, "serial", c.serial);
    get(j, "sensitivityMvPerPa", c.sensitivityMvPerPa);
    get(j, "inputGainDb", c.inputGainDb);
    get(j, "notes", c.notes);
}

json toJson(const audio::StreamConfig& c) {
    return {{"deviceId", c.deviceId},
            {"sampleRate", c.sampleRate},
            {"bufferFrames", c.bufferFrames},
            {"mode", audio::shareModeName(c.mode)},
            {"preferredFormat", audio::sampleFormatName(c.preferredFormat)},
            {"channels", c.channels},
            {"allowResampling", c.allowResampling},
            {"loop", c.loop}};
}

void fromJson(const json& j, audio::StreamConfig& c) {
    get(j, "deviceId", c.deviceId);
    get(j, "sampleRate", c.sampleRate);
    get(j, "bufferFrames", c.bufferFrames);
    if (j.contains("mode") && j["mode"].is_string())
        c.mode = j["mode"].get<std::string>() == "Exclusive" ? audio::ShareMode::Exclusive : audio::ShareMode::Shared;
    if (j.contains("preferredFormat") && j["preferredFormat"].is_string())
        c.preferredFormat = audio::sampleFormatFromName(j["preferredFormat"].get<std::string>()).value_or(c.preferredFormat);
    get(j, "channels", c.channels);
    get(j, "allowResampling", c.allowResampling);
    get(j, "loop", c.loop);
}

json toJson(const Trace& t, bool includeIr) {
    json j = {{"id", t.id},
              {"name", t.name},
              {"kind", traceKindName(t.kind)},
              {"color", t.color},
              {"visible", t.visible},
              {"folder", t.folder},
              {"createdUtc", t.createdUtc},
              {"source", t.source},
              {"channels", t.channels},
              {"notes", t.notes},
              {"sampleRate", t.sampleRate},
              {"fftSize", t.fftSize},
              {"averaging", t.averaging},
              {"delayMs", t.delayMs},
              {"calibrated", t.calibrated},
              {"offsetDb", t.offsetDb},
              {"alignDelayMs", t.alignDelayMs},
              {"alignGainDb", t.alignGainDb},
              {"alignInvert", t.alignInvert},
              {"settings", t.settings},
              {"freq", t.freq},
              {"magnitudeDb", t.magnitudeDb},
              {"phaseDeg", t.phaseDeg},
              {"coherence", t.coherence},
              {"groupDelayMs", t.groupDelayMs},
              {"irZeroIndex", t.irZeroIndex}};
    if (includeIr) j["ir"] = t.ir;
    return j;
}

void fromJson(const json& j, Trace& t) {
    get(j, "id", t.id);
    get(j, "name", t.name);
    std::string k;
    get(j, "kind", k);
    t.kind = k == "Transfer" ? TraceKind::Transfer : k == "Impulse" ? TraceKind::Impulse : TraceKind::Spectrum;
    get(j, "color", t.color);
    get(j, "visible", t.visible);
    get(j, "folder", t.folder);
    get(j, "createdUtc", t.createdUtc);
    get(j, "source", t.source);
    get(j, "channels", t.channels);
    get(j, "notes", t.notes);
    get(j, "sampleRate", t.sampleRate);
    get(j, "fftSize", t.fftSize);
    get(j, "averaging", t.averaging);
    get(j, "delayMs", t.delayMs);
    get(j, "calibrated", t.calibrated);
    get(j, "offsetDb", t.offsetDb);
    get(j, "alignDelayMs", t.alignDelayMs);
    get(j, "alignGainDb", t.alignGainDb);
    get(j, "alignInvert", t.alignInvert);
    if (auto it = j.find("settings"); it != j.end()) t.settings = *it;
    get(j, "freq", t.freq);
    get(j, "magnitudeDb", t.magnitudeDb);
    get(j, "phaseDeg", t.phaseDeg);
    get(j, "coherence", t.coherence);
    get(j, "groupDelayMs", t.groupDelayMs);
    get(j, "irZeroIndex", t.irZeroIndex);
    get(j, "ir", t.ir);
}

json toJson(const TargetCurve& t) {
    json pts = json::array();
    for (const auto& [f, db] : t.points) pts.push_back({f, db});
    return {{"id", t.id},           {"name", t.name},     {"points", pts},       {"toleranceUpperDb", t.toleranceUpperDb},
            {"toleranceLowerDb", t.toleranceLowerDb}, {"offsetDb", t.offsetDb}, {"color", t.color}, {"visible", t.visible},
            {"builtin", t.builtin}, {"notes", t.notes}};
}

void fromJson(const json& j, TargetCurve& t) {
    get(j, "id", t.id);
    get(j, "name", t.name);
    t.points.clear();
    if (auto it = j.find("points"); it != j.end() && it->is_array())
        for (const auto& p : *it)
            if (p.is_array() && p.size() == 2) t.points.emplace_back(p[0].get<double>(), p[1].get<double>());
    get(j, "toleranceUpperDb", t.toleranceUpperDb);
    get(j, "toleranceLowerDb", t.toleranceLowerDb);
    get(j, "offsetDb", t.offsetDb);
    get(j, "color", t.color);
    get(j, "visible", t.visible);
    get(j, "builtin", t.builtin);
    get(j, "notes", t.notes);
}

json toJson(const SessionDocument& s) {
    json engines = json::array();
    for (const auto& e : s.engines)
        engines.push_back({{"kind", engine::engineKindName(e.kind)},
                           {"name", e.name},
                           {"color", e.color},
                           {"visible", e.visible},
                           {"active", e.active},
                           {"config", e.config},
                           {"sources", e.sources},
                           {"averageType", e.averageType}});
    json gens = json::array();
    for (const auto& g : s.generators) gens.push_back(toJson(g));
    json presets = json::array();
    for (const auto& p : s.generatorPresets) presets.push_back({{"name", p.name}, {"settings", toJson(p.settings)}});
    json traces = json::array();
    for (const auto& t : s.traces) traces.push_back(toJson(t, false));
    json targets = json::array();
    for (const auto& t : s.targets)
        if (!t.builtin) targets.push_back(toJson(t));
    json cals = json::object();
    for (const auto& [k, c] : s.calibrations) cals[k] = toJson(c);
    json ins = json::array(), outs = json::array();
    for (const auto& c : s.inputs) ins.push_back(toJson(c));
    for (const auto& c : s.outputs) outs.push_back(toJson(c));
    return {{"format", "AETHER session"},
            {"formatVersion", s.formatVersion},
            {"name", s.name},
            {"createdUtc", s.createdUtc},
            {"modifiedUtc", s.modifiedUtc},
            {"sampleRate", s.sampleRate},
            {"inputs", ins},
            {"outputs", outs},
            {"engines", engines},
            {"generators", gens},
            {"generatorPresets", presets},
            {"traces", traces},
            {"targets", targets},
            {"calibrations", cals},
            {"channelNames", s.channelNames},
            {"safetyLimitDbfs", s.safetyLimitDbfs},
            {"ui", s.ui},
            {"notes", s.notes}};
}

void fromJson(const json& j, SessionDocument& s) {
    get(j, "formatVersion", s.formatVersion);
    get(j, "name", s.name);
    get(j, "createdUtc", s.createdUtc);
    get(j, "modifiedUtc", s.modifiedUtc);
    get(j, "sampleRate", s.sampleRate);
    s.inputs.clear();
    s.outputs.clear();
    for (const auto& c : j.value("inputs", json::array())) {
        audio::StreamConfig sc;
        fromJson(c, sc);
        s.inputs.push_back(sc);
    }
    for (const auto& c : j.value("outputs", json::array())) {
        audio::StreamConfig sc;
        fromJson(c, sc);
        s.outputs.push_back(sc);
    }
    s.engines.clear();
    for (const auto& e : j.value("engines", json::array())) {
        EngineDoc d;
        std::string kind;
        get(e, "kind", kind);
        d.kind = kind == "Transfer function" ? engine::EngineKind::Transfer
                 : kind == "SPL"             ? engine::EngineKind::Spl
                 : kind == "Live average"    ? engine::EngineKind::LiveAverage
                                             : engine::EngineKind::Spectrum;
        get(e, "name", d.name);
        get(e, "color", d.color);
        get(e, "visible", d.visible);
        get(e, "active", d.active);
        if (auto it = e.find("config"); it != e.end()) d.config = *it;
        get(e, "sources", d.sources);
        get(e, "averageType", d.averageType);
        s.engines.push_back(std::move(d));
    }
    s.generators.clear();
    for (const auto& g : j.value("generators", json::array())) {
        engine::GeneratorSettings gs;
        fromJson(g, gs);
        s.generators.push_back(gs);
    }
    s.generatorPresets.clear();
    for (const auto& p : j.value("generatorPresets", json::array())) {
        GeneratorPreset gp;
        get(p, "name", gp.name);
        if (auto it = p.find("settings"); it != p.end()) fromJson(*it, gp.settings);
        s.generatorPresets.push_back(gp);
    }
    s.traces.clear();
    for (const auto& t : j.value("traces", json::array())) {
        Trace tr;
        fromJson(t, tr);
        s.traces.push_back(std::move(tr));
    }
    s.targets.clear();
    for (const auto& t : j.value("targets", json::array())) {
        TargetCurve tc;
        fromJson(t, tc);
        s.targets.push_back(std::move(tc));
    }
    s.calibrations.clear();
    for (const auto& [k, v] : j.value("calibrations", json::object()).items()) {
        engine::Calibration c;
        fromJson(v, c);
        s.calibrations[k] = c;
    }
    get(j, "channelNames", s.channelNames);
    get(j, "safetyLimitDbfs", s.safetyLimitDbfs);
    if (auto it = j.find("ui"); it != j.end()) s.ui = *it;
    get(j, "notes", s.notes);
}

}  // namespace aether::data
