// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "plotview.hpp"

#include "aether/data/library.hpp"
#include "aether/data/model.hpp"
#include "aether/dsp/align.hpp"
#include "aether/dsp/ir.hpp"
#include "aether/engine/audio_engine.hpp"
#include "aether/engine/ir_measurement.hpp"
#include "aether/engine/line_check.hpp"

#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <chrono>
#include <future>
#include <deque>
#include <memory>

class QHttpServer;
class QHttpServerRequest;
class QTcpServer;
class QWebSocket;

namespace aether::app {

class AppController;

QVariant jsonToVariant(const nlohmann::json& j);
nlohmann::json variantToJson(const QVariant& v);

// When an engine last produced a new result. A running engine without a new result for 1.5 s is stale:
// its input stopped (device lost, stream stalled) and the trace on screen is frozen.
struct Freshness {
    std::uint64_t seq = 0;
    std::chrono::steady_clock::time_point changed = std::chrono::steady_clock::now();
    void update(std::uint64_t s) {
        if (s != seq) {
            seq = s;
            changed = std::chrono::steady_clock::now();
        }
    }
    [[nodiscard]] double age() const { return std::chrono::duration<double>(std::chrono::steady_clock::now() - changed).count(); }
    [[nodiscard]] bool stale() const { return age() > 1.5; }
};

// Signal-integrity alert shown as a banner on a measurement page.
QVariantMap makeAlert(int engineId, const QString& level, const QString& text);

// Mean coherence of a TF result between lo and hi Hz; below kLowCoherence a measurement is called weak.
double meanCoherence(const engine::TransferResult& r, double lo, double hi);
inline constexpr double kLowCoherence = 0.6;

// ------------------------------------------------------------------------------------------------
class TraceController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList traces READ traces NOTIFY tracesChanged)
    Q_PROPERTY(QVariantList targets READ targets NOTIFY targetsChanged)
public:
    explicit TraceController(AppController* app);
    QVariantList traces() const;
    QVariantList targets() const;
    std::vector<data::Trace>& all() { return traces_; }
    std::vector<data::TargetCurve>& allTargets() { return targets_; }
    void add(data::Trace t);
    void setAll(std::vector<data::Trace> t, std::vector<data::TargetCurve> targets);
    QVector<PlotCurve> traceCurves(data::TraceKind kind, int plotKind) const;
    QVector<PlotCurve> targetCurves() const;

    Q_INVOKABLE void setVisible(const QString& id, bool v);
    Q_INVOKABLE void rename(const QString& id, const QString& name);
    Q_INVOKABLE void setColor(const QString& id, const QString& color);
    Q_INVOKABLE void setFolder(const QString& id, const QString& folder);
    Q_INVOKABLE void setNotes(const QString& id, const QString& notes);
    Q_INVOKABLE void remove(const QString& id);
    Q_INVOKABLE void duplicate(const QString& id);
    Q_INVOKABLE void move(const QString& id, int delta);
    Q_INVOKABLE QString average(const QStringList& ids, const QString& type, const QString& name);
    Q_INVOKABLE QString exportText(const QString& id, const QUrl& file);
    Q_INVOKABLE QString importText(const QUrl& file);
    Q_INVOKABLE QVariantMap info(const QString& id) const;
    // targets
    Q_INVOKABLE void setTargetVisible(const QString& id, bool v);
    Q_INVOKABLE void setTargetOffset(const QString& id, double db);
    Q_INVOKABLE void setTargetTolerance(const QString& id, double up, double down);
    Q_INVOKABLE double fitTarget(const QString& targetId, const QString& traceId);
    Q_INVOKABLE QString compliance(const QString& targetId, const QString& traceId) const;
    Q_INVOKABLE QString importTarget(const QUrl& file);
    Q_INVOKABLE QString exportTarget(const QString& id, const QUrl& file);
    Q_INVOKABLE QString targetFromTrace(const QString& traceId, const QString& name);
    Q_INVOKABLE void removeTarget(const QString& id);
    // Alignment (main/sub, main/fill, main/delay): offsets drawn on the trace, delay/polarity search over a band,
    // predicted sum and difference as new traces.
    Q_INVOKABLE void setAlignment(const QString& id, double delayMs, double gainDb, bool invert);
    Q_INVOKABLE QVariantMap align(const QString& idA, const QString& idB, double fLo, double fHi, double maxDelayMs, bool allowInvert);
    Q_INVOKABLE QString combine(const QString& idA, const QString& idB, bool difference);
    // EQ suggestion: parametric bands that bring a TF trace towards a target (aligned by level first). Adds the
    // predicted result as a trace; returns {ok, text, bands: [{frequency, gain, q}], skipped, rmsBefore, rmsAfter}.
    Q_INVOKABLE QVariantMap suggestEq(const QString& traceId, const QString& targetId, int maxBands, double maxBoostDb);
    bool unwrapPhase = false;  // set by the TF page (unwrapped phase view)
    // Unwrapped phase of the time-base trace as drawn: the curve other curves are matched to by whole turns in
    // the unwrapped view (empty without a visible TF trace).
    [[nodiscard]] dsp::PhaseCurve phaseReference() const;
    // Phase and group delay of TF traces drawn on one time base (that of the first visible TF trace). Traces
    // captured with different delay compensation cannot be compared by eye otherwise.
    Q_PROPERTY(bool commonTimeBase READ commonTimeBase WRITE setCommonTimeBase NOTIFY tracesChanged)
    Q_PROPERTY(QString timeBaseNote READ timeBaseNote NOTIFY tracesChanged)
    bool commonTimeBase() const { return commonTimeBase_; }
    void setCommonTimeBase(bool on);
    QString timeBaseNote() const;

signals:
    void tracesChanged();
    void targetsChanged();

private:
    data::Trace* find(const QString& id);
    [[nodiscard]] const data::Trace* timeBaseTrace() const;  // first visible TF trace
    // A trace's values for one plot as drawn: alignment offsets and time base applied (empty if it has none).
    [[nodiscard]] std::vector<double> drawnValues(const data::Trace& t, int plotKind) const;
    AppController* app_;
    std::vector<data::Trace> traces_;
    std::vector<data::TargetCurve> targets_;
    bool commonTimeBase_ = true;
};

// ------------------------------------------------------------------------------------------------
class RtaController : public PlotSource {
    Q_OBJECT
    Q_PROPERTY(QVariantList engines READ engines NOTIFY enginesChanged)
    Q_PROPERTY(QVariantMap readout READ readout NOTIFY readoutChanged)
    Q_PROPERTY(int selected READ selected WRITE setSelected NOTIFY enginesChanged)
    Q_PROPERTY(QVariantList alerts READ alerts NOTIFY alertsChanged)
    // Ring-out assistant: narrow peaks of the selected engine that stand out (feedback building up).
    Q_PROPERTY(bool ringOut READ ringOut WRITE setRingOut NOTIFY readoutChanged)
    Q_PROPERTY(double ringThresholdDb READ ringThresholdDb WRITE setRingThresholdDb NOTIFY readoutChanged)
public:
    explicit RtaController(AppController* app);
    bool ringOut() const { return ringOut_; }
    void setRingOut(bool on);
    double ringThresholdDb() const { return ringThresholdDb_; }
    void setRingThresholdDb(double db);
    QVector<PlotCurve> curves(int kind) const override;
    engine::SpectrographBlock spectrogramRows(quint64 after, int maxRows) const;
    QVariantList engines() const;
    QVariantList alerts() const { return alerts_; }
    QVariantMap readout() const { return readout_; }
    int selected() const { return selected_; }
    void setSelected(int id);
    void tick();
    std::vector<std::shared_ptr<engine::SpectrumEngine>>& list() { return engines_; }
    std::shared_ptr<engine::SpectrumEngine> add(const QString& name, const engine::SpectrumConfig& cfg, const QString& color);
    QString colorOf(int id) const;
    void setColorOf(int id, const QString& c);
    void clear();

    Q_INVOKABLE int addEngine(int channel);
    Q_INVOKABLE void removeEngine(int id);
    Q_INVOKABLE QVariantMap config(int id) const;
    Q_INVOKABLE void setConfig(int id, const QVariantMap& cfg);
    Q_INVOKABLE void setEngineName(int id, const QString& name);
    Q_INVOKABLE void setEngineVisible(int id, bool v);
    Q_INVOKABLE void setEngineActive(int id, bool v);
    Q_INVOKABLE void resetAverages(int id);
    Q_INVOKABLE void clearPeak(int id);
    Q_INVOKABLE QString capture(int id);
    Q_INVOKABLE QString captureAll();

signals:
    void enginesChanged();
    void readoutChanged();
    void alertsChanged();

private:
    [[nodiscard]] bool isStale(const engine::SpectrumEngine& e) const;
    [[nodiscard]] QString stateOf(const engine::SpectrumEngine& e) const;  // "", "paused" or "no data"
    AppController* app_;
    std::vector<std::shared_ptr<engine::SpectrumEngine>> engines_;
    std::map<int, QString> colors_;
    std::map<int, bool> visible_;
    std::map<int, Freshness> seen_;
    int selected_ = -1;
    QVariantMap readout_;
    QVariantList alerts_;
    QStringList engineStates_;  // states last shown in the engine list
    bool ringOut_ = false;
    double ringThresholdDb_ = 12.0;
    std::map<long, std::chrono::steady_clock::time_point> ringSince_;  // 1/12-octave bucket -> first seen
};

// ------------------------------------------------------------------------------------------------
class TransferController : public PlotSource {
    Q_OBJECT
    Q_PROPERTY(QVariantList engines READ engines NOTIFY enginesChanged)
    Q_PROPERTY(int selected READ selected WRITE setSelected NOTIFY enginesChanged)
    Q_PROPERTY(QVariantMap status READ status NOTIFY statusChanged)
    Q_PROPERTY(double coherenceBlank MEMBER coherenceBlank_ NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList alerts READ alerts NOTIFY alertsChanged)
    Q_PROPERTY(bool unwrapPhase READ unwrapPhase WRITE setUnwrapPhase NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList presets READ presets NOTIFY presetsChanged)
public:
    explicit TransferController(AppController* app);
    // Measurement presets (field audit R2-D4): built-in jobs plus the user's own, global. A preset sets the
    // analysis (FFT/MTW, averaging, smoothing, delay finder, tracking), never the channels or the delay.
    QVariantList presets() const;
    Q_INVOKABLE QString applyPreset(int engineId, const QString& name);
    Q_INVOKABLE QString savePreset(int engineId, const QString& name);
    Q_INVOKABLE void deletePreset(const QString& name);
    QVector<PlotCurve> curves(int kind) const override;
    QVariantList engines() const;
    QVariantList alerts() const { return alerts_; }
    bool unwrapPhase() const;
    void setUnwrapPhase(bool on);
    void refreshCurves() { emit curvesChanged(); }
    int selected() const { return selected_; }
    void setSelected(int id);
    QVariantMap status() const { return status_; }
    void tick();
    std::vector<std::shared_ptr<engine::TransferEngine>>& list() { return engines_; }
    std::vector<std::shared_ptr<engine::LiveAverageEngine>>& averages() { return averages_; }
    std::shared_ptr<engine::TransferEngine> add(const QString& name, const engine::TransferConfig& cfg, const QString& color);
    QString colorOf(int id) const;
    void clear();

    Q_INVOKABLE int addEngine(int reference, int measurement);
    Q_INVOKABLE void removeEngine(int id);
    Q_INVOKABLE QVariantMap config(int id) const;
    Q_INVOKABLE void setConfig(int id, const QVariantMap& cfg);
    Q_INVOKABLE void setEngineName(int id, const QString& name);
    Q_INVOKABLE void setEngineVisible(int id, bool v);
    Q_INVOKABLE void setEngineActive(int id, bool v);
    Q_INVOKABLE void resetAverages(int id);
    Q_INVOKABLE void findDelay(int id);
    Q_INVOKABLE void setTracking(int id, bool on);
    Q_INVOKABLE void setDelay(int id, double ms);
    Q_INVOKABLE void nudgeDelay(int id, double ms);
    Q_INVOKABLE QVariantList delayHistory(int id) const;
    Q_INVOKABLE QVariantList delayComparison() const;  // every engine's delay relative to the selected engine
    Q_INVOKABLE QString capture(int id);
    Q_INVOKABLE QString captureAll();
    Q_INVOKABLE int addLiveAverage(const QVariantList& sourceIds, const QString& type);

signals:
    void enginesChanged();
    void statusChanged();
    void settingsChanged();
    void alertsChanged();
    void presetsChanged();

private:
    // phaseRef: unwrapped view only; the curve is matched to it, or becomes it when it is still empty.
    QVector<PlotCurve> engineCurves(const engine::TransferResult& r, int kind, const QString& name, const QColor& col, bool dim,
                                    dsp::PhaseCurve* phaseRef) const;
    // "" when live, else a short state: "paused", "no data", "reference lost", "measurement lost"
    [[nodiscard]] QString signalState(int id, bool active, const engine::TransferResult* r) const;
    AppController* app_;
    std::vector<std::shared_ptr<engine::TransferEngine>> engines_;
    std::vector<std::shared_ptr<engine::LiveAverageEngine>> averages_;
    std::map<int, QString> colors_;
    std::map<int, bool> visible_;
    std::map<int, Freshness> seen_;
    std::map<int, std::chrono::steady_clock::time_point> lowCoherenceSince_;  // live engine with weak coherence
    int selected_ = -1;
    double coherenceBlank_ = 0.0;
    QVariantMap status_;
    QVariantList alerts_;
    QStringList engineStates_;  // states last shown in the engine list
};

// ------------------------------------------------------------------------------------------------
class SplController : public PlotSource {
    Q_OBJECT
    Q_PROPERTY(QVariantList meters READ meters NOTIFY metersChanged)
    Q_PROPERTY(bool logging READ logging NOTIFY loggingChanged)
    Q_PROPERTY(QVariantList logs READ logs NOTIFY logsChanged)
    Q_PROPERTY(QString webUrl READ webUrl NOTIFY loggingChanged)
    Q_PROPERTY(QVariantMap viewedLog READ viewedLog NOTIFY viewedLogChanged)
public:
    explicit SplController(AppController* app);
    // Stored-log viewer (field audit R2-D5): the interval chart shows a stored log instead of the live one.
    QVariantMap viewedLog() const { return viewedLog_; }
    Q_INVOKABLE void viewLog(qint64 id);  // -1 = back to live
    QVector<PlotCurve> curves(int kind) const override;
    QVariantList meters() const { return meters_; }
    bool logging() const { return !activeLogs_.empty(); }
    QVariantList logs() const;
    QString webUrl() const;
    void tick();
    struct Meter {
        std::shared_ptr<engine::SplEngine> engine;
        QString label, color = "#4FC3F7";
        double warning = 95.0, alarm = 100.0;
        QString metric = "LAeq";  // metric compared with the thresholds
        bool alarmState = false, warningState = false;
        std::deque<QPointF> history;  // (minutes ago, LAF) sampled at 2 Hz
        std::deque<QPointF> intervals;  // (seconds since start, LAeq) per log interval
        double t0 = -1;
    };
    std::vector<Meter>& list() { return meters2_; }
    void clear();
    QVariantMap readingsMap(const Meter& m) const;

    Q_INVOKABLE int addMeter(int channel);
    Q_INVOKABLE void removeMeter(int id);
    Q_INVOKABLE void configure(int id, const QVariantMap& cfg);
    Q_INVOKABLE QVariantMap config(int id) const;
    Q_INVOKABLE void resetMeter(int id);
    Q_INVOKABLE QString startLogging(const QString& name);
    Q_INVOKABLE void stopLogging();
    Q_INVOKABLE void addNote(const QString& text);
    Q_INVOKABLE QVariantMap verifyLog(qint64 id);
    Q_INVOKABLE QString exportLog(qint64 id, const QString& format, const QUrl& file);
    Q_INVOKABLE QVariantList logSeries(qint64 id) const;

signals:
    void metersChanged();
    void loggingChanged();
    void logsChanged();
    void viewedLogChanged();

private:
    AppController* app_;
    QVariantMap viewedLog_;
    std::vector<QPointF> viewedLaeq_, viewedLafMax_;  // (minutes from the log start, level); NaN = gap
    std::vector<Meter> meters2_;
    QVariantList meters_;
    std::map<int, std::int64_t> activeLogs_;  // engine id -> log id
    mutable std::mutex intervalMutex_;
    std::vector<engine::SplIntervalRecord> pendingIntervals_;
};

// ------------------------------------------------------------------------------------------------
class GeneratorController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap status READ status NOTIFY statusChanged)
    Q_PROPERTY(QStringList signalTypes READ signalTypes CONSTANT)
    Q_PROPERTY(QVariantList presets READ presets NOTIFY presetsChanged)
    Q_PROPERTY(double safetyLimit READ safetyLimit NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap lineCheck READ lineCheck NOTIFY lineCheckChanged)
public:
    explicit GeneratorController(AppController* app);
    // Loudspeaker line check: the generator plays on each listed output channel (0-based) in turn.
    Q_INVOKABLE QString startLineCheck(const QVariantList& channels, double secondsPerChannel);
    Q_INVOKABLE void stopLineCheck();
    QVariantMap lineCheck() const { return lineCheckState_; }
    // Generator settings to store in a session: the original routing while a line check runs.
    [[nodiscard]] std::optional<engine::GeneratorSettings> settingsForSession() const;
    QVariantMap settings() const;
    QVariantMap status() const { return status_; }
    QStringList signalTypes() const;
    QVariantList presets() const;
    double safetyLimit() const;
    void tick();
    void ensureGenerator();
    int id() const { return id_; }
    std::vector<data::GeneratorPreset>& presetList() { return presets_; }
    void reset();
    // Presets are global (kept between sessions, in the user settings); sessions carry a copy and add theirs.
    void loadGlobalPresets();
    void mergePresets(const std::vector<data::GeneratorPreset>& more);
    void saveGlobalPresets() const;

    Q_INVOKABLE QString apply(const QVariantMap& settings);
    Q_INVOKABLE QString enable();
    Q_INVOKABLE void disable();
    Q_INVOKABLE QString setLevel(double dbfs, bool confirm);
    Q_INVOKABLE QString stepLevel(double delta, bool confirm);
    Q_INVOKABLE void recallPreset(int index);
    Q_INVOKABLE void storePreset(int index, const QString& name);
    Q_INVOKABLE QString setSafetyLimit(double dbfs, bool confirmed);

signals:
    void settingsChanged();
    void statusChanged();
    void presetsChanged();
    void lineCheckChanged();

private:
    AppController* app_;
    int id_ = 0;
    std::vector<data::GeneratorPreset> presets_;
    QVariantMap status_;
    std::unique_ptr<engine::LineCheck> lineCheck_;
    QVariantMap lineCheckState_;
};

// ------------------------------------------------------------------------------------------------
class ImpulseController : public PlotSource {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(double progress READ progress NOTIFY stateChanged)
    Q_PROPERTY(QString stage READ stage NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap analysis READ analysis NOTIFY analysisChanged)
    Q_PROPERTY(QVariantList bandTable READ bandTable NOTIFY analysisChanged)
    Q_PROPERTY(QString histogramParameter MEMBER histogramParameter_ NOTIFY analysisChanged)
    Q_PROPERTY(double fdwCycles MEMBER fdwCycles_ NOTIFY analysisChanged)
    Q_PROPERTY(bool fdw MEMBER fdw_ NOTIFY analysisChanged)
public:
    explicit ImpulseController(AppController* app);
    QVector<PlotCurve> curves(int kind) const override;
    bool running() const { return job_ && job_->running(); }
    double progress() const { return job_ ? job_->progress() : 0.0; }
    QString stage() const { return job_ ? QString::fromStdString(job_->stage()) : QString(); }
    QVariantMap analysis() const { return analysisMap_; }
    QVariantList bandTable() const { return bandTable_; }
    void tick();
    engine::SpectrographBlock spectrogramRows(quint64 after, int maxRows) const;

    Q_INVOKABLE QString measure(const QVariantMap& cfg);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE QString importWav(const QUrl& file);
    Q_INVOKABLE QString exportWav(const QUrl& file);
    Q_INVOKABLE QString saveAsTrace(const QString& name);
    Q_INVOKABLE QString loadTrace(const QString& id);
    Q_INVOKABLE void reanalyze(const QVariantMap& options);
    Q_INVOKABLE QVariantMap spectrogramInfo() const;
    Q_INVOKABLE QString exportTable(const QUrl& file);

signals:
    void stateChanged();
    void analysisChanged();

private:
    void setIr(std::vector<double> ir, double fs, std::size_t zero, QString name, QString description);
    AppController* app_;
    std::unique_ptr<engine::IrMeasurement> job_;
    bool wasRunning_ = false;
    std::vector<double> ir_;
    double fs_ = 0.0;
    std::size_t zero_ = 0;
    QString name_, description_;
    dsp::IrAnalysisConfig cfg_;
    dsp::IrAnalysis analysis_;
    QVariantMap analysisMap_;
    QVariantList bandTable_;
    QString histogramParameter_ = "T30";
    double fdwCycles_ = 6.0;
    bool fdw_ = false;
    dsp::Spectrogram spectrogram_;
    quint64 generation_ = 0;
};

// ------------------------------------------------------------------------------------------------
class RemoteController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(int port READ port NOTIFY stateChanged)
    Q_PROPERTY(bool lanAccess READ lanAccess NOTIFY stateChanged)
    Q_PROPERTY(QString token READ token NOTIFY stateChanged)
    Q_PROPERTY(QStringList urls READ urls NOTIFY stateChanged)
    Q_PROPERTY(int clients READ clients NOTIFY stateChanged)
public:
    explicit RemoteController(AppController* app);
    ~RemoteController() override;
    bool running() const { return tcp_ != nullptr; }
    int port() const { return port_; }
    bool lanAccess() const { return lan_; }
    QString token() const { return token_; }
    QStringList urls() const;
    int clients() const { return static_cast<int>(sockets_.size()); }
    void tick();

    Q_INVOKABLE QString start(int port, bool lanAccess, bool requireToken);
    Q_INVOKABLE void stop();

signals:
    void stateChanged();

private:
    QByteArray statusJson() const;
    bool authorized(const QHttpServerRequest& r) const;
    AppController* app_;
    std::unique_ptr<QHttpServer> server_;
    QTcpServer* tcp_ = nullptr;
    std::vector<QWebSocket*> sockets_;
    int port_ = 8765;
    bool lan_ = false;
    QString token_;
    bool requireToken_ = false;
};

// ------------------------------------------------------------------------------------------------
class AppController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString sessionName READ sessionName NOTIFY sessionChanged)
    Q_PROPERTY(QString sessionPath READ sessionPath NOTIFY sessionChanged)
    Q_PROPERTY(bool recoveryAvailable READ recoveryAvailable NOTIFY sessionChanged)
    Q_PROPERTY(double sampleRate READ sampleRate NOTIFY statusChanged)
    Q_PROPERTY(QVariantMap status READ status NOTIFY statusChanged)
    Q_PROPERTY(QVariantList channels READ channels NOTIFY channelsChanged)
    Q_PROPERTY(QVariantList streams READ streams NOTIFY statusChanged)
    Q_PROPERTY(QVariantList events READ events NOTIFY eventsChanged)
    Q_PROPERTY(bool emergencyStopped READ emergencyStopped NOTIFY statusChanged)
    Q_PROPERTY(QString fftBackend READ fftBackend NOTIFY settingsChanged)
    Q_PROPERTY(double speedOfSound MEMBER speedOfSound_ NOTIFY settingsChanged)
    Q_PROPERTY(QObject* rta READ rta CONSTANT)
    Q_PROPERTY(QObject* tf READ tf CONSTANT)
    Q_PROPERTY(QObject* spl READ spl CONSTANT)
    Q_PROPERTY(QObject* gen READ gen CONSTANT)
    Q_PROPERTY(QObject* ir READ ir CONSTANT)
    Q_PROPERTY(QObject* traces READ traces CONSTANT)
    Q_PROPERTY(QObject* remote READ remote CONSTANT)
    Q_PROPERTY(QVariantMap automation READ automation NOTIFY automationChanged)
    Q_PROPERTY(bool restoreOnStart READ restoreOnStart WRITE setRestoreOnStart NOTIFY settingsChanged)

public:
    // testMode (command-line test aids): keeps its recovery copy apart from the user's real workspace.
    explicit AppController(QObject* parent = nullptr, bool testMode = false);
    ~AppController() override;

    // Workspace persistence: the last workspace (devices, engines, traces, calibrations; generators always off)
    // is restored on a normal start. Returns an empty string or an error/warning text.
    QString restoreLastWorkspace();
    bool restoreOnStart() const;
    void setRestoreOnStart(bool on);
    bool testMode() const { return testMode_; }

    engine::AudioEngine& engine() { return *engine_; }
    data::DataLibrary& library() { return *library_; }
    data::SplLogger& splLogger() { return *logger_; }
    TraceController* tracesController() { return traces_.get(); }
    RtaController* rtaController() { return rta_.get(); }
    TransferController* tfController() { return tf_.get(); }
    SplController* splController() { return spl_.get(); }
    GeneratorController* genController() { return gen_.get(); }
    // User guide: extracted from the executable to the data folder; openGuide also opens it in the browser.
    QString extractGuide(QString* error = nullptr) const;
    Q_INVOKABLE QString openGuide();

    QObject* rta() const { return rta_.get(); }
    QObject* tf() const { return tf_.get(); }
    QObject* spl() const { return spl_.get(); }
    QObject* gen() const { return gen_.get(); }
    QObject* ir() const { return ir_.get(); }
    QObject* traces() const { return traces_.get(); }
    QObject* remote() const { return remote_.get(); }

    QString sessionName() const { return QString::fromStdString(session_.name); }
    QString sessionPath() const { return sessionPath_; }
    bool recoveryAvailable() const { return recoveryAvailable_; }
    double sampleRate() const { return engine_->sampleRate(); }
    QVariantMap status() const { return status_; }
    QVariantList channels() const { return channels_; }
    QVariantList streams() const { return streams_; }
    QVariantList events() const { return events_; }
    bool emergencyStopped() const { return engine_->emergencyStopped(); }
    QString fftBackend() const;
    QString channelLabel(engine::ChannelId id) const;
    QString channelKey(engine::ChannelId id) const;
    engine::ChannelId channelByKey(const QString& key) const;
    void logEvent(const QString& kind, const QString& text);
    QColor nextColor();

    // Session
    Q_INVOKABLE void newSession();
    Q_INVOKABLE QString openSession(const QUrl& folder);
    Q_INVOKABLE QString saveSession();
    Q_INVOKABLE QString saveSessionAs(const QUrl& folder);
    Q_INVOKABLE QString recover();
    Q_INVOKABLE void discardRecovery();
    Q_INVOKABLE void setSessionName(const QString& name);
    Q_INVOKABLE QVariantList librarySearch(const QString& text, const QString& kind) const;

    // Devices
    Q_INVOKABLE QVariantList devices(bool detailed);
    Q_INVOKABLE QString openInput(const QString& id, double rate, int buffer, bool exclusive, bool allowResampling);
    Q_INVOKABLE void closeInput(const QString& id);
    Q_INVOKABLE QString openOutput(const QString& id, double rate, int buffer, bool exclusive, bool allowResampling);
    Q_INVOKABLE void closeOutput(const QString& id);
    Q_INVOKABLE QString setSampleRate(double rate);
    Q_INVOKABLE QVariantList outputDevicesOpen() const;
    Q_INVOKABLE QVariantMap meter(int channel) const;
    Q_INVOKABLE void renameChannel(int channel, const QString& name);
    Q_INVOKABLE void resetClips();

    // Calibration
    Q_INVOKABLE QVariantMap measureLevel(int channel, double seconds);
    Q_INVOKABLE QString applyCalibrator(int channel, double referenceDb, double referenceHz, double measuredDbfs, const QVariantMap& info);
    Q_INVOKABLE QString applySensitivity(int channel, double mvPerPa, double fullScaleDbu, double gainDb, const QVariantMap& info);
    Q_INVOKABLE QString applyManual(int channel, double offsetDb, const QVariantMap& info);
    Q_INVOKABLE void clearCalibration(int channel);
    Q_INVOKABLE QVariantMap verifyCalibration(int channel, double referenceDb, double seconds, double toleranceDb);
    Q_INVOKABLE QVariantList calibrationHistory(int channel) const;

    // Settings / safety
    Q_INVOKABLE void emergencyStop();
    Q_INVOKABLE bool setFftBackend(const QString& name);
    Q_INVOKABLE QStringList fftBackends() const;
    Q_INVOKABLE void clearEvents();

    // Automation and timers
    QVariantMap automation() const { return automation_; }
    Q_INVOKABLE QString startAutoCapture(int intervalSeconds, int count, bool rta, bool tf);
    Q_INVOKABLE void stopAutoCapture();
    Q_INVOKABLE QString scheduleSplLog(const QString& name, double startInMinutes, double durationMinutes);
    Q_INVOKABLE void cancelSplSchedule();

    // For screenshots / automation
    Q_INVOKABLE QString version() const { return "0.1.0"; }

signals:
    void automationChanged();
    void sessionChanged();
    void statusChanged();
    void channelsChanged();
    void eventsChanged();
    void settingsChanged();
    void tick();
    void devicesChanged();  // a device was added, removed, lost or recovered (hot-plug)

private:
    void onTick();
    void refreshChannels();
    data::SessionDocument collectSession() const;
    QString applySession(const data::SessionDocument& s);

    std::unique_ptr<engine::AudioEngine> engine_;
    std::unique_ptr<data::DataLibrary> library_;
    std::unique_ptr<data::SplLogger> logger_;
    std::unique_ptr<data::RecoveryManager> recovery_;
    std::unique_ptr<TraceController> traces_;
    std::unique_ptr<RtaController> rta_;
    std::unique_ptr<TransferController> tf_;
    std::unique_ptr<SplController> spl_;
    std::unique_ptr<GeneratorController> gen_;
    std::unique_ptr<ImpulseController> ir_;
    std::unique_ptr<RemoteController> remote_;
    QTimer timer_;
    int tickCount_ = 0;
    data::SessionDocument session_;
    QString sessionPath_;
    bool recoveryAvailable_ = false;
    bool testMode_ = false;
    QVariantMap status_;
    QVariantList channels_, streams_, events_;
    std::mutex eventMutex_;
    std::future<std::string> autosaveJob_;  // background workspace write (empty string = success)
    std::vector<std::pair<QString, QString>> pendingEvents_;
    double speedOfSound_ = 343.2;
    int colorIndex_ = 0;
    void runAutomation();
    struct AutoCapture {
        bool active = false, rta = true, tf = true;
        int interval = 60, remaining = 0, done = 0;  // remaining < 0: unlimited
        double next = 0.0;
    } autoCapture_;
    struct SplSchedule {
        bool active = false, started = false;
        QString name;
        double startAt = 0.0, stopAt = 0.0;  // engine time (s); stopAt 0 = until cancelled
    } splSchedule_;
    QVariantMap automation_;
};

}  // namespace aether::app
