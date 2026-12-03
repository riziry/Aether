// SPDX-License-Identifier: GPL-3.0-or-later
#include "controllers.hpp"

#include "aether/data/json_io.hpp"
#include "aether/dsp/fft.hpp"
#include "aether/dsp/spectrum.hpp"

#include <QDateTime>
#include <QDesktopServices>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonValue>
#include <QDir>
#include <QJsonDocument>
#include <QSettings>
#include <QUrl>

#include <format>

namespace aether::app {

QVariant jsonToVariant(const nlohmann::json& j) {
    return QJsonDocument::fromJson(QByteArray::fromStdString(nlohmann::json::array({j}).dump())).array().at(0).toVariant();
}

nlohmann::json variantToJson(const QVariant& v) {
    const QJsonDocument d = QJsonDocument(QJsonArray{QJsonValue::fromVariant(v)});
    return nlohmann::json::parse(d.toJson(QJsonDocument::Compact).toStdString()).at(0);
}

namespace {
const char* kPalette[] = {"#4FC3F7", "#FF8A65", "#AED581", "#BA68C8", "#FFD54F", "#4DB6AC", "#F06292", "#90A4AE",
                          "#7986CB", "#E57373", "#81C784", "#FFB74D"};
QString q(const std::string& s) { return QString::fromStdString(s); }
std::string localPath(const QUrl& u) { return (u.isLocalFile() ? u.toLocalFile() : u.toString()).toStdString(); }
}  // namespace

AppController::AppController(QObject* parent, bool testMode) : QObject(parent), testMode_(testMode) {
    engine_ = std::make_unique<engine::AudioEngine>();
    const auto dir = data::defaultDataDirectory();
    // Test aids never write calibrations, logs or library entries into the user's real library.
    library_ = std::make_unique<data::DataLibrary>(dir / (testMode ? "library-test.db" : "library.db"));
    logger_ = std::make_unique<data::SplLogger>(*library_);
    const auto recoveryDir = dir / (testMode ? "recovery-test" : "recovery");
    // Keep the last few workspace copies: the running session's autosave overwrites recovery/session.json.
    {
        std::error_code ec;
        const auto current = recoveryDir / "session.json";
        if (std::filesystem::exists(current, ec)) {
            const auto prev = recoveryDir / "previous";
            std::filesystem::create_directories(prev, ec);
            const auto stamp = QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss").toStdString();
            std::filesystem::copy_file(current, prev / ("session-" + stamp + ".json"), std::filesystem::copy_options::overwrite_existing, ec);
            std::vector<std::filesystem::path> copies;
            for (const auto& e : std::filesystem::directory_iterator(prev, ec))
                if (e.path().extension() == ".json") copies.push_back(e.path());
            std::sort(copies.begin(), copies.end());
            while (copies.size() > 5) {
                std::filesystem::remove(copies.front(), ec);
                copies.erase(copies.begin());
            }
        }
    }
    recovery_ = std::make_unique<data::RecoveryManager>(recoveryDir);
    recoveryAvailable_ = recovery_->previousRunCrashed();
    traces_ = std::make_unique<TraceController>(this);
    rta_ = std::make_unique<RtaController>(this);
    tf_ = std::make_unique<TransferController>(this);
    spl_ = std::make_unique<SplController>(this);
    gen_ = std::make_unique<GeneratorController>(this);
    ir_ = std::make_unique<ImpulseController>(this);
    remote_ = std::make_unique<RemoteController>(this);
    engine_->setEventHandler([this](const engine::EngineEvent& e) {
        std::lock_guard lock(eventMutex_);
        pendingEvents_.emplace_back(QString::fromUtf8(engine::engineEventName(e.kind)), q(e.deviceId + (e.message.empty() ? "" : ": " + e.message)));
    });
    session_.generatorPresets = data::defaultGeneratorPresets();
    session_.targets = data::builtinTargets();
    traces_->setAll({}, session_.targets);
    gen_->reset();
    gen_->loadGlobalPresets();
    connect(&timer_, &QTimer::timeout, this, &AppController::onTick);
    timer_.start(33);
    if (recoveryAvailable_) logEvent("Recovery", "The previous session did not close cleanly. A recovery copy is available.");
}

AppController::~AppController() {
    timer_.stop();
    remote_->stop();
    spl_->stopLogging();
    logger_->flush();
    gen_->stopLineCheck();  // original routing back before the last workspace copy
    engine_->emergencyStop();
    if (autosaveJob_.valid()) autosaveJob_.wait();  // never two writers on the recovery copy
    std::string err;
    recovery_->autosave(collectSession(), &err);
    recovery_->markCleanShutdown();
    if (!testMode_) QSettings().setValue("workspace/lastSessionPath", sessionPath_);
    rta_->clear();
    tf_->clear();
    spl_->clear();
    engine_->closeAll();
}

QColor AppController::nextColor() { return QColor(kPalette[colorIndex_++ % 12]); }

QString AppController::extractGuide(QString* error) const {
    // The guide is built into the executable (:/guide/guide/index.html, :/guide/images/*.jpg). Browsers cannot read
    // Qt resources, so it is copied to the user's data folder, keeping its folder layout (index.html refers to
    // ../images). Files are rewritten every time, so the guide always matches the running version.
    const QString root = QString::fromStdString((data::defaultDataDirectory() / "guide").string());
    QDirIterator it(":/guide", QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString src = it.next();
        if (QFileInfo(src).isDir()) continue;
        const QString dst = root + src.mid(QString(":/guide").size());
        QDir().mkpath(QFileInfo(dst).absolutePath());
        QFile::remove(dst);
        if (!QFile::copy(src, dst)) {
            if (error) *error = "could not write " + dst;
            return {};
        }
        QFile::setPermissions(dst, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadUser | QFile::WriteUser);
    }
    const QString index = root + "/guide/index.html";
    if (!QFileInfo::exists(index)) {
        if (error) *error = "the guide is missing from this build";
        return {};
    }
    return index;
}

QString AppController::openGuide() {
    QString error;
    const QString index = extractGuide(&error);
    if (index.isEmpty()) return "Guide: " + error;
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(index))) return "Could not open a browser for " + index;
    return {};
}

QString AppController::fftBackend() const { return q(std::string(dsp::defaultFftBackend().name())); }

bool AppController::setFftBackend(const QString& name) {
    const bool ok = dsp::setDefaultFftBackend(name.toStdString());
    if (ok) {
        // Engines create their FFT plans when they are reconfigured.
        for (auto& e : rta_->list()) e->setConfig(e->config());
        for (auto& e : tf_->list()) e->setConfig(e->config());
        emit settingsChanged();
    }
    return ok;
}

QStringList AppController::fftBackends() const {
    QStringList r;
    for (const auto* b : dsp::fftBackends()) r << q(std::string(b->name()));
    return r;
}

void AppController::logEvent(const QString& kind, const QString& text) {
    QVariantMap m;
    m["time"] = QDateTime::currentDateTime().toString("HH:mm:ss");
    m["kind"] = kind;
    m["text"] = text;
    events_.prepend(m);
    while (events_.size() > 200) events_.removeLast();
    emit eventsChanged();
}

void AppController::clearEvents() {
    events_.clear();
    emit eventsChanged();
}

QString AppController::channelLabel(engine::ChannelId id) const {
    if (auto c = engine_->channel(id)) return q(c->name);
    return "-";
}

QString AppController::channelKey(engine::ChannelId id) const {
    if (auto c = engine_->channel(id)) return q(c->key);
    return {};
}

engine::ChannelId AppController::channelByKey(const QString& key) const {
    if (auto id = engine_->findChannel(key.toStdString())) return *id;
    return engine::kNoChannel;
}

void AppController::onTick() {
    ++tickCount_;
    {
        std::vector<std::pair<QString, QString>> ev;
        {
            std::lock_guard lock(eventMutex_);
            ev.swap(pendingEvents_);
        }
        bool deviceEvent = false;
        for (auto& [k, t] : ev) {
            logEvent(k, t);
            deviceEvent = deviceEvent || k.startsWith("Device") || k.startsWith("Default device");
        }
        if (!ev.empty()) refreshChannels();
        if (deviceEvent) emit devicesChanged();  // hot-plug: lists of devices refresh themselves
    }
    rta_->tick();
    tf_->tick();
    ir_->tick();
    if (tickCount_ % 3 == 0) spl_->tick();
    if (tickCount_ % 6 == 0) {
        gen_->tick();
        const auto st = engine_->stats();
        QVariantMap s;
        s["analysisLoad"] = st.analysisLoad;
        s["sampleRate"] = st.sampleRate;
        s["engines"] = static_cast<int>(st.engines);
        s["inputs"] = static_cast<int>(st.inputs);
        s["outputs"] = static_cast<int>(st.outputs);
        QVariantList streams;
        std::uint64_t glitches = 0, xruns = 0;
        auto add = [&](const engine::DeviceSessionStatus& d, bool input) {
            QVariantMap m;
            m["deviceId"] = q(d.config.deviceId);
            m["name"] = q(d.stream.deviceName);
            m["input"] = input;
            m["state"] = q(std::string(audio::streamStateName(d.stream.state)));
            m["error"] = q(d.stream.error);
            m["rate"] = d.stream.sampleRate;
            m["channels"] = d.stream.channels;
            m["buffer"] = d.stream.bufferFrames;
            m["latencyMs"] = d.stream.latencyMs;
            m["format"] = q(std::string(audio::sampleFormatName(d.stream.format)));
            m["mode"] = q(std::string(audio::shareModeName(d.stream.mode)));
            m["frames"] = static_cast<double>(d.stream.frames);
            m["glitches"] = static_cast<double>(d.stream.glitches);
            m["xruns"] = static_cast<double>(d.stream.xruns + d.overflows);
            m["measuredRate"] = d.stream.measuredRate;
            m["ppm"] = d.stream.clockPpm;
            m["lost"] = d.lost;
            glitches += d.stream.glitches;
            xruns += d.stream.xruns + d.overflows;
            streams.push_back(m);
        };
        for (const auto& d : engine_->inputs()) add(d, true);
        for (const auto& d : engine_->outputs()) add(d, false);
        s["glitches"] = static_cast<double>(glitches);
        s["xruns"] = static_cast<double>(xruns);
        status_ = s;
        streams_ = streams;
        emit statusChanged();
    }
    if (tickCount_ % 15 == 0) refreshChannels();
    if (tickCount_ % (30 * 60) == 0) {  // autosave every minute
        // The workspace is collected here (a copy, a few ms) and written on a worker thread: serialising a large
        // trace library took 0.6 s and froze the UI every minute (field audit AUD-18). A write still running is
        // not overlapped.
        if (autosaveJob_.valid() && autosaveJob_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto err = autosaveJob_.get();
            if (!err.empty()) logEvent("Autosave", q(err));
        }
        if (!autosaveJob_.valid()) {
            autosaveJob_ = std::async(std::launch::async, [rec = recovery_.get(), s = collectSession()] {
                std::string e;
                return rec->autosave(s, &e) ? std::string() : (e.empty() ? std::string("autosave failed") : e);
            });
        }
    }
    remote_->tick();
    if (tickCount_ % 15 == 0) runAutomation();
    emit tick();
}

// Automation and timers ---------------------------------------------------------------------------
QString AppController::startAutoCapture(int intervalSeconds, int count, bool rta, bool tf) {
    if (intervalSeconds < 2) return "interval must be at least 2 s";
    if (!rta && !tf) return "choose RTA and/or transfer-function engines";
    autoCapture_ = {true, rta, tf, intervalSeconds, count > 0 ? count : -1, 0, engine_->timeSeconds() + intervalSeconds};
    logEvent("Automation", QString("auto-capture every %1 s%2").arg(intervalSeconds).arg(count > 0 ? QString(", %1 times").arg(count) : QString()));
    runAutomation();
    return {};
}

void AppController::stopAutoCapture() {
    autoCapture_.active = false;
    runAutomation();
}

QString AppController::scheduleSplLog(const QString& name, double startInMinutes, double durationMinutes) {
    if (spl_->list().empty()) return "add an SPL meter first";
    const double now = engine_->timeSeconds();
    splSchedule_ = {true, false, name, now + std::max(0.0, startInMinutes) * 60.0, durationMinutes > 0 ? now + (std::max(0.0, startInMinutes) + durationMinutes) * 60.0 : 0.0};
    logEvent("Automation", QString("SPL logging scheduled in %1 min%2").arg(startInMinutes).arg(durationMinutes > 0 ? QString(" for %1 min").arg(durationMinutes) : QString()));
    runAutomation();
    return {};
}

void AppController::cancelSplSchedule() {
    if (splSchedule_.started) spl_->stopLogging();
    splSchedule_ = {};
    runAutomation();
}

void AppController::runAutomation() {
    const double now = engine_->timeSeconds();
    if (autoCapture_.active && now >= autoCapture_.next) {
        if (autoCapture_.rta) rta_->captureAll();
        if (autoCapture_.tf) tf_->captureAll();
        ++autoCapture_.done;
        if (autoCapture_.remaining > 0 && --autoCapture_.remaining == 0) {
            autoCapture_.active = false;
            logEvent("Automation", QString("auto-capture finished (%1 captures)").arg(autoCapture_.done));
        }
        autoCapture_.next = now + autoCapture_.interval;
    }
    if (splSchedule_.active) {
        if (!splSchedule_.started && now >= splSchedule_.startAt) {
            const QString err = spl_->startLogging(splSchedule_.name);
            splSchedule_.started = err.isEmpty();
            if (!err.isEmpty()) {
                logEvent("Automation", "scheduled SPL logging failed: " + err);
                splSchedule_.active = false;
            }
        } else if (splSchedule_.started && splSchedule_.stopAt > 0.0 && now >= splSchedule_.stopAt) {
            spl_->stopLogging();
            splSchedule_ = {};
            logEvent("Automation", "scheduled SPL logging completed");
        }
    }
    QVariantMap a;
    a["captureActive"] = autoCapture_.active;
    a["captureInterval"] = autoCapture_.interval;
    a["captureDone"] = autoCapture_.done;
    a["captureRemaining"] = autoCapture_.remaining;
    a["captureNextIn"] = autoCapture_.active ? std::max(0.0, autoCapture_.next - now) : 0.0;
    a["splActive"] = splSchedule_.active;
    a["splStarted"] = splSchedule_.started;
    a["splStartsIn"] = splSchedule_.active && !splSchedule_.started ? std::max(0.0, splSchedule_.startAt - now) : 0.0;
    a["splEndsIn"] = splSchedule_.active && splSchedule_.stopAt > 0.0 ? std::max(0.0, splSchedule_.stopAt - now) : -1.0;
    if (a != automation_) {
        automation_ = a;
        emit automationChanged();
    }
}

void AppController::refreshChannels() {
    QVariantList list;
    for (const auto& c : engine_->channels()) {
        QVariantMap m;
        m["id"] = c.id;
        m["name"] = q(c.name);
        m["key"] = q(c.key);
        m["device"] = q(c.deviceName);
        m["index"] = c.index;
        m["connected"] = c.connected;
        m["virtual"] = c.virtualChannel;
        m["calibrated"] = c.calibration.valid;
        m["offsetDb"] = c.calibration.offsetDb;
        m["calibrationDate"] = q(c.calibration.timestampUtc);
        m["microphone"] = q(c.calibration.microphone);
        list.push_back(m);
    }
    if (list != channels_) {
        channels_ = list;
        emit channelsChanged();
    }
}

QVariantMap AppController::meter(int channel) const {
    const auto m = engine_->meter(channel);
    QVariantMap r;
    r["peak"] = m.peakDbfs;
    r["rms"] = m.rmsDbfs;
    r["hold"] = m.peakHoldDbfs;
    r["clipping"] = m.clipping;
    r["clips"] = static_cast<double>(m.clipCount);
    r["connected"] = m.connected;
    return r;
}

void AppController::renameChannel(int channel, const QString& name) {
    engine_->setChannelName(channel, name.toStdString());
    refreshChannels();
}

void AppController::resetClips() { engine_->resetClipIndicators(); }

// Devices -------------------------------------------------------------------------------------------
QVariantList AppController::devices(bool detailed) {
    QVariantList r;
    for (const auto& d : engine_->devices(detailed)) {
        QVariantMap m;
        m["id"] = q(d.id);
        m["name"] = q(d.name);
        m["backend"] = q(d.backend);
        m["isInput"] = d.isInput;
        m["isOutput"] = d.isOutput;
        m["inputChannels"] = d.inputChannels;
        m["outputChannels"] = d.outputChannels;
        m["defaultRate"] = d.defaultSampleRate;
        m["format"] = q(std::string(audio::sampleFormatName(d.defaultFormat)));
        QVariantList rates, fmts, bufs, names;
        for (double x : d.sampleRates) rates << x;
        for (auto f : d.formats) fmts << q(std::string(audio::sampleFormatName(f)));
        for (int b : d.bufferSizes) bufs << b;
        for (const auto& n : d.channelNames) names << q(n);
        m["rates"] = rates;
        m["formats"] = fmts;
        m["buffers"] = bufs;
        m["channelNames"] = names;
        m["exclusive"] = d.supportsExclusive;
        m["periodMs"] = d.defaultPeriodMs;
        m["minPeriodMs"] = d.minimumPeriodMs;
        m["isDefault"] = d.isDefault;
        m["detailed"] = d.detailed;
        m["openInput"] = false;
        m["openOutput"] = false;
        for (const auto& s : engine_->inputs())
            if (s.config.deviceId == d.id) m["openInput"] = true;
        if (engine_->isOutputOpen(d.id)) m["openOutput"] = true;
        r.push_back(m);
    }
    return r;
}

QString AppController::openInput(const QString& id, double rate, int buffer, bool exclusive, bool allowResampling) {
    audio::StreamConfig c;
    c.deviceId = id.toStdString();
    c.sampleRate = rate;
    c.bufferFrames = buffer;
    c.mode = exclusive ? audio::ShareMode::Exclusive : audio::ShareMode::Shared;
    c.allowResampling = allowResampling;
    std::string err;
    if (!engine_->openInput(c, &err)) {
        logEvent("Input", q(err));
        return q(err);
    }
    refreshChannels();
    logEvent("Input", "opened " + id);
    return {};
}

void AppController::closeInput(const QString& id) {
    engine_->closeInput(id.toStdString());
    refreshChannels();
}

QString AppController::openOutput(const QString& id, double rate, int buffer, bool exclusive, bool allowResampling) {
    audio::StreamConfig c;
    c.deviceId = id.toStdString();
    c.sampleRate = rate;
    c.bufferFrames = buffer;
    c.mode = exclusive ? audio::ShareMode::Exclusive : audio::ShareMode::Shared;
    c.allowResampling = allowResampling;
    std::string err;
    if (!engine_->openOutput(c, &err)) {
        logEvent("Output", q(err));
        return q(err);
    }
    logEvent("Output", "opened " + id + " (generators stay off until enabled)");
    gen_->ensureGenerator();
    return {};
}

void AppController::closeOutput(const QString& id) { engine_->closeOutput(id.toStdString()); }

QVariantList AppController::outputDevicesOpen() const {
    QVariantList r;
    for (const auto& s : engine_->outputs()) {
        QVariantMap m;
        m["id"] = q(s.config.deviceId);
        m["name"] = q(s.stream.deviceName);
        m["channels"] = s.stream.channels;
        r << m;
    }
    return r;
}

QString AppController::setSampleRate(double rate) {
    std::string err;
    if (!engine_->setSampleRate(rate, &err)) {
        logEvent("Sample rate", q(err));
        return q(err);
    }
    refreshChannels();
    return {};
}

// Calibration -------------------------------------------------------------------------------------
QVariantMap AppController::measureLevel(int channel, double seconds) {
    QVariantMap r;
    const double fs = engine_->sampleRate();
    std::vector<float> x;
    if (fs <= 0.0 || !engine_->recentSamples(channel, static_cast<std::size_t>(seconds * fs), x)) {
        r["error"] = "not enough signal recorded yet on this channel";
        return r;
    }
    double ms = 0.0, pk = 0.0;
    for (float v : x) {
        ms += static_cast<double>(v) * v;
        pk = std::max(pk, static_cast<double>(std::abs(v)));
    }
    ms /= static_cast<double>(x.size());
    // dominant frequency (for checking the calibrator tone)
    const std::size_t n = std::min<std::size_t>(dsp::nextPowerOfTwo(x.size()) / 2, 65536);
    dsp::FrameSpectrum spec(n, dsp::WindowType::BlackmanHarris);
    std::vector<double> p(spec.bins());
    spec.power(x.data() + (x.size() - n), p.data());
    const auto h = dsp::analyzeHarmonics(p, fs, dsp::WindowType::BlackmanHarris);
    r["dbfs"] = dsp::meanSquareToDbfs(ms);
    r["peakDbfs"] = dsp::peakToDbfs(pk);
    r["frequency"] = h.valid ? h.fundamentalHz : 0.0;
    r["thdPercent"] = h.valid ? h.thdnPercent() : 0.0;
    return r;
}

namespace {
engine::Calibration calFromInfo(const QVariantMap& info) {
    engine::Calibration c;
    c.microphone = info.value("microphone").toString().toStdString();
    c.serial = info.value("serial").toString().toStdString();
    c.inputGainDb = info.value("inputGainDb").toDouble();
    c.notes = info.value("notes").toString().toStdString();
    c.timestampUtc = data::nowUtc();
    c.valid = true;
    return c;
}
}  // namespace

QString AppController::applyCalibrator(int channel, double referenceDb, double referenceHz, double measuredDbfs, const QVariantMap& info) {
    if (measuredDbfs < -100.0) return "the calibrator signal is too low; check the microphone and input gain";
    engine::Calibration c = calFromInfo(info);
    c.method = "calibrator";
    c.referenceLevelDb = referenceDb;
    c.referenceFrequencyHz = referenceHz;
    c.measuredDbfs = measuredDbfs;
    c.offsetDb = engine::calibrationOffset(referenceDb, measuredDbfs);
    engine_->setCalibration(channel, c);
    library_->addCalibration(channelKey(channel).toStdString(), c);
    logEvent("Calibration", QString("%1: %2 dB SPL = %3 dBFS (offset %4 dB)").arg(channelLabel(channel)).arg(referenceDb).arg(measuredDbfs, 0, 'f', 2).arg(c.offsetDb, 0, 'f', 2));
    refreshChannels();
    return {};
}

QString AppController::applySensitivity(int channel, double mvPerPa, double fullScaleDbu, double gainDb, const QVariantMap& info) {
    if (mvPerPa <= 0.0) return "sensitivity must be positive";
    engine::Calibration c = calFromInfo(info);
    c.method = "sensitivity";
    c.sensitivityMvPerPa = mvPerPa;
    c.inputGainDb = gainDb;
    c.offsetDb = engine::calibrationOffsetFromSensitivity(mvPerPa, fullScaleDbu, gainDb);
    c.notes += std::format(" full scale {:.1f} dBu", fullScaleDbu);
    engine_->setCalibration(channel, c);
    library_->addCalibration(channelKey(channel).toStdString(), c);
    refreshChannels();
    return {};
}

QString AppController::applyManual(int channel, double offsetDb, const QVariantMap& info) {
    engine::Calibration c = calFromInfo(info);
    c.method = "manual";
    c.offsetDb = offsetDb;
    engine_->setCalibration(channel, c);
    library_->addCalibration(channelKey(channel).toStdString(), c);
    refreshChannels();
    return {};
}

void AppController::clearCalibration(int channel) {
    engine_->setCalibration(channel, engine::Calibration{});
    refreshChannels();
}

QVariantMap AppController::verifyCalibration(int channel, double referenceDb, double seconds, double tol) {
    QVariantMap r = measureLevel(channel, seconds);
    const auto ch = engine_->channel(channel);
    if (r.contains("error") || !ch) return r;
    if (!ch->calibration.valid) {
        r["error"] = "channel is not calibrated";
        return r;
    }
    const double measured = r["dbfs"].toDouble() + ch->calibration.offsetDb;
    const double dev = measured - referenceDb;
    r["measuredSpl"] = measured;
    r["deviationDb"] = dev;
    r["pass"] = std::abs(dev) <= tol;
    library_->addVerification(ch->key, ch->calibration, dev);
    logEvent("Calibration check", QString("%1: %2 dB (deviation %3 dB) %4").arg(channelLabel(channel)).arg(measured, 0, 'f', 2).arg(dev, 0, 'f', 2).arg(std::abs(dev) <= tol ? "PASS" : "FAIL"));
    return r;
}

QVariantList AppController::calibrationHistory(int channel) const {
    QVariantList r;
    for (const auto& c : library_->calibrationHistory(channelKey(channel).toStdString())) {
        QVariantMap m;
        m["date"] = q(c.calibration.timestampUtc);
        m["method"] = c.isVerification ? QString("verification") : q(c.calibration.method);
        m["offsetDb"] = c.calibration.offsetDb;
        m["reference"] = c.calibration.referenceLevelDb;
        m["measured"] = c.calibration.measuredDbfs;
        m["microphone"] = q(c.calibration.microphone);
        m["deviation"] = c.isVerification ? QVariant(c.verificationDeviationDb) : QVariant();
        r << m;
    }
    return r;
}

void AppController::emergencyStop() {
    engine_->emergencyStop();
    logEvent("EMERGENCY STOP", "all outputs muted, all generators disabled");
    gen_->tick();
    emit statusChanged();
}

// Session ---------------------------------------------------------------------------------------------
data::SessionDocument AppController::collectSession() const {
    data::SessionDocument s = session_;
    s.sampleRate = engine_->sampleRate();
    s.inputs.clear();
    s.outputs.clear();
    for (const auto& d : engine_->inputs()) s.inputs.push_back(d.config);
    for (const auto& d : engine_->outputs()) s.outputs.push_back(d.config);
    s.engines.clear();
    for (const auto& e : rta_->list()) {
        auto cfg = data::toJson(e->config());
        cfg["channelKey"] = channelKey(e->config().channel).toStdString();
        s.engines.push_back({engine::EngineKind::Spectrum, e->name(), rta_->colorOf(e->id()).toStdString(), true, e->active(), cfg, {}, {}});
    }
    for (const auto& e : tf_->list()) {
        auto cfg = data::toJson(e->config());
        cfg["referenceKey"] = channelKey(e->config().reference).toStdString();
        cfg["measurementKey"] = channelKey(e->config().measurement).toStdString();
        s.engines.push_back({engine::EngineKind::Transfer, e->name(), tf_->colorOf(e->id()).toStdString(), true, e->active(), cfg, {}, {}});
    }
    for (const auto& m : spl_->list()) {
        auto cfg = data::toJson(m.engine->config());
        cfg["channelKey"] = channelKey(m.engine->config().channel).toStdString();
        cfg["label"] = m.label.toStdString();
        cfg["warning"] = m.warning;
        cfg["alarm"] = m.alarm;
        cfg["metric"] = m.metric.toStdString();
        s.engines.push_back({engine::EngineKind::Spl, m.engine->name(), m.color.toStdString(), true, m.engine->active(), cfg, {}, {}});
    }
    s.generators.clear();
    if (auto g = gen_->settingsForSession()) s.generators.push_back(*g);
    s.generatorPresets = gen_->presetList();
    s.traces = traces_->all();
    s.targets = traces_->allTargets();
    s.calibrations.clear();
    s.channelNames.clear();
    for (const auto& c : engine_->channels()) {
        if (c.calibration.valid) s.calibrations[c.key] = c.calibration;
        s.channelNames[c.key] = c.name;
    }
    s.safetyLimitDbfs = engine_->safetyLimitDbfs();
    return s;
}

QString AppController::applySession(const data::SessionDocument& s) {
    // Silence anything that is playing before devices are reconfigured. Only an actual running generator needs
    // the emergency mute; otherwise the toolbar would show "OUTPUTS MUTED" after every session load or restore.
    bool playing = false;
    for (int id : engine_->generatorIds()) playing = playing || engine_->generatorStatus(id).enabled;
    if (playing) engine_->emergencyStop();
    rta_->clear();
    tf_->clear();
    spl_->clear();
    engine_->closeAll();
    QStringList errors;
    for (const auto& [key, cal] : s.calibrations) engine_->setCalibrationForKey(key, cal);
    if (s.sampleRate > 0.0) {
        std::string err;
        engine_->setSampleRate(s.sampleRate, &err);
    }
    for (auto cfg : s.inputs) {
        std::string err;
        if (!engine_->openInput(cfg, &err)) errors << q(cfg.deviceId + ": " + err);
    }
    for (auto cfg : s.outputs) {
        std::string err;
        if (!engine_->openOutput(cfg, &err)) errors << q(cfg.deviceId + ": " + err);
    }
    for (const auto& [key, name] : s.channelNames)
        if (auto id = engine_->findChannel(key)) engine_->setChannelName(*id, name);
    for (const auto& e : s.engines) {
        if (e.kind == engine::EngineKind::Spectrum) {
            engine::SpectrumConfig c;
            data::fromJson(e.config, c);
            c.channel = channelByKey(q(e.config.value("channelKey", "")));
            auto eng = rta_->add(q(e.name), c, q(e.color));
            eng->setActive(e.active);
        } else if (e.kind == engine::EngineKind::Transfer) {
            engine::TransferConfig c;
            data::fromJson(e.config, c);
            c.reference = channelByKey(q(e.config.value("referenceKey", "")));
            c.measurement = channelByKey(q(e.config.value("measurementKey", "")));
            c.trackDelay = false;
            auto eng = tf_->add(q(e.name), c, q(e.color));
            eng->setActive(e.active);
        } else if (e.kind == engine::EngineKind::Spl) {
            const int id = spl_->addMeter(channelByKey(q(e.config.value("channelKey", ""))));
            QVariantMap m = jsonToVariant(e.config).toMap();
            m["channel"] = spl_->config(id).value("channel");
            spl_->configure(id, m);
        }
    }
    engine_->setSafetyLimitDbfs(s.safetyLimitDbfs);
    gen_->reset();
    gen_->mergePresets(s.generatorPresets);  // global presets stay; the session adds any it carries
    if (!s.generators.empty()) {
        // Generators are always restored disabled, at their saved level (capped to the safety limit).
        QVariantMap gs = jsonToVariant(data::toJson(s.generators.front())).toMap();
        gen_->apply(gs);
    }
    std::vector<data::TargetCurve> targets = data::builtinTargets();
    for (const auto& t : s.targets)
        if (!t.builtin) targets.push_back(t);
    traces_->setAll(s.traces, targets);
    session_ = s;
    session_.targets = targets;
    refreshChannels();
    emit sessionChanged();
    emit gen_->presetsChanged();
    if (!errors.isEmpty()) {
        for (const auto& e : errors) logEvent("Session", e);
        return "Some devices could not be opened:\n" + errors.join('\n');
    }
    return {};
}

void AppController::newSession() {
    data::SessionDocument s;
    s.name = "Untitled";
    s.createdUtc = data::nowUtc();
    s.generatorPresets = data::defaultGeneratorPresets();
    s.sampleRate = engine_->sampleRate();
    // keep the currently open devices
    for (const auto& d : engine_->inputs()) s.inputs.push_back(d.config);
    for (const auto& d : engine_->outputs()) s.outputs.push_back(d.config);
    applySession(s);
    sessionPath_.clear();
    emit sessionChanged();
}

QString AppController::openSession(const QUrl& folder) {
    std::string err;
    auto s = data::loadSession(localPath(folder), &err);
    if (!s) return q(err);
    const QString r = applySession(*s);
    sessionPath_ = q(localPath(folder));
    library_->upsertItem({0, "session", s->name, localPath(folder), s->createdUtc, s->modifiedUtc, "", s->notes, s->sampleRate});
    emit sessionChanged();
    return r;
}

QString AppController::saveSession() {
    if (sessionPath_.isEmpty()) return "choose a folder with Save As first";
    auto s = collectSession();
    std::string err;
    if (!data::saveSession(s, sessionPath_.toStdString(), &err)) return q(err);
    session_ = s;
    library_->upsertItem({0, "session", s.name, sessionPath_.toStdString(), s.createdUtc, data::nowUtc(), "", s.notes, s.sampleRate});
    for (const auto& t : s.traces)
        library_->upsertItem({0, std::string(data::traceKindName(t.kind)), t.name, sessionPath_.toStdString() + "#" + t.id, t.createdUtc, t.createdUtc, s.name, t.notes, t.sampleRate});
    logEvent("Session", "saved to " + sessionPath_);
    return {};
}

QString AppController::saveSessionAs(const QUrl& folder) {
    QString path = q(localPath(folder));
    if (!path.endsWith(".aether")) path += ".aether";
    sessionPath_ = path;
    if (session_.name == "Untitled") session_.name = QFileInfo(path).completeBaseName().toStdString();
    emit sessionChanged();
    return saveSession();
}

void AppController::setSessionName(const QString& name) {
    session_.name = name.toStdString();
    emit sessionChanged();
}

QString AppController::recover() {
    std::string err;
    auto s = recovery_->recover(&err);
    if (!s) return q(err);
    recoveryAvailable_ = false;
    const QString r = applySession(*s);
    emit sessionChanged();
    return r;
}

bool AppController::restoreOnStart() const { return QSettings().value("workspace/restoreOnStart", true).toBool(); }

void AppController::setRestoreOnStart(bool on) {
    QSettings().setValue("workspace/restoreOnStart", on);
    emit settingsChanged();
}

QString AppController::restoreLastWorkspace() {
    std::string err;
    auto s = recovery_->recover(&err);
    if (!s) return {};  // nothing saved yet: first start
    if (s->inputs.empty() && s->outputs.empty() && s->engines.empty() && s->traces.empty()) return {};  // empty workspace
    const QString r = applySession(*s);  // generators come back disabled
    // Continue the saved session file the workspace belonged to, if there was one.
    const QString last = QSettings().value("workspace/lastSessionPath").toString();
    if (!last.isEmpty() && QFileInfo::exists(last)) sessionPath_ = last;
    std::size_t traces = s->traces.size(), engines = s->engines.size(), cals = s->calibrations.size();
    logEvent("Workspace", QString("Restored the last workspace: %1 input and %2 output device(s), %3 engine(s), %4 trace(s), %5 calibration(s). "
                                  "Generators are off. Verify calibrations before measuring.")
                              .arg(s->inputs.size())
                              .arg(s->outputs.size())
                              .arg(engines)
                              .arg(traces)
                              .arg(cals));
    emit sessionChanged();
    return r;
}

void AppController::discardRecovery() {
    recoveryAvailable_ = false;
    emit sessionChanged();
}

QVariantList AppController::librarySearch(const QString& text, const QString& kind) const {
    QVariantList r;
    for (const auto& i : library_->search(text.toStdString(), kind.toStdString())) {
        QVariantMap m;
        m["id"] = static_cast<double>(i.id);
        m["kind"] = q(i.kind);
        m["name"] = q(i.name);
        m["path"] = q(i.path);
        m["modified"] = q(i.modifiedUtc);
        m["tags"] = q(i.tags);
        r << m;
    }
    return r;
}

}  // namespace aether::app
