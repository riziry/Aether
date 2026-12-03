// SPDX-License-Identifier: GPL-3.0-or-later
#include "controllers.hpp"

#include "aether/audio/audio_file.hpp"
#include "aether/data/json_io.hpp"
#include "aether/dsp/octave.hpp"

#include <QDateTime>
#include <QSettings>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QUrl>

#include <cmath>
#include <format>
#include <fstream>

namespace aether::app {

namespace {
QString q(const std::string& s) { return QString::fromStdString(s); }
std::string localPath(const QUrl& u) { return (u.isLocalFile() ? u.toLocalFile() : u.toString()).toStdString(); }
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

double metricValue(const dsp::SplLevels& l, const QString& m) {
    if (m == "LAF") return l.laf;
    if (m == "LAS") return l.las;
    if (m == "LCeq") return l.lceq;
    if (m == "LCpeak") return l.lcpk;
    if (m == "LZeq") return l.lzeq;
    return l.laeq;
}
}  // namespace

// ================================================================================================
// SPL
// ================================================================================================
SplController::SplController(AppController* app) : PlotSource(app), app_(app) {}

void SplController::clear() {
    stopLogging();
    for (auto& m : meters2_) app_->engine().removeEngine(m.engine->id());
    meters2_.clear();
    meters_.clear();
    emit metersChanged();
}

int SplController::addMeter(int channel) {
    engine::SplMeterConfig cfg;
    cfg.channel = channel;
    Meter m;
    m.engine = app_->engine().addSplEngine("SPL " + app_->channelLabel(channel).toStdString(), cfg);
    m.label = app_->channelLabel(channel);
    m.color = app_->nextColor().name();
    const int id = m.engine->id();
    m.engine->setIntervalHandler([this](const engine::SplIntervalRecord& r) {
        std::lock_guard lock(intervalMutex_);
        pendingIntervals_.push_back(r);
    });
    meters2_.push_back(std::move(m));
    tick();
    return id;
}

void SplController::removeMeter(int id) {
    if (activeLogs_.contains(id)) {
        app_->splLogger().stop(activeLogs_[id]);
        activeLogs_.erase(id);
        emit loggingChanged();
    }
    app_->engine().removeEngine(id);
    std::erase_if(meters2_, [id](const Meter& m) { return m.engine->id() == id; });
    tick();
}

QVariantMap SplController::config(int id) const {
    for (const auto& m : meters2_)
        if (m.engine->id() == id) {
            QVariantMap r = jsonToVariant(data::toJson(m.engine->config())).toMap();
            r["label"] = m.label;
            r["color"] = m.color;
            r["warning"] = m.warning;
            r["alarm"] = m.alarm;
            r["metric"] = m.metric;
            return r;
        }
    return {};
}

void SplController::configure(int id, const QVariantMap& cfg) {
    for (auto& m : meters2_) {
        if (m.engine->id() != id) continue;
        engine::SplMeterConfig c = m.engine->config();
        data::fromJson(variantToJson(cfg), c);
        m.engine->setConfig(c);
        if (cfg.contains("label")) m.label = cfg["label"].toString();
        if (cfg.contains("color")) m.color = cfg["color"].toString();
        if (cfg.contains("warning")) m.warning = cfg["warning"].toDouble();
        if (cfg.contains("alarm")) m.alarm = cfg["alarm"].toDouble();
        if (cfg.contains("metric")) m.metric = cfg["metric"].toString();
    }
    tick();
}

void SplController::resetMeter(int id) {
    for (auto& m : meters2_)
        if (m.engine->id() == id) {
            m.engine->requestReset();
            m.history.clear();
        }
}

QVariantMap SplController::readingsMap(const Meter& m) const {
    QVariantMap r;
    r["id"] = m.engine->id();
    r["label"] = m.label;
    r["color"] = m.color;
    r["warning"] = m.warning;
    r["alarm"] = m.alarm;
    r["metric"] = m.metric;
    r["channel"] = m.engine->config().channel;
    r["channelName"] = app_->channelLabel(m.engine->config().channel);
    r["leqWindow"] = m.engine->config().leqWindowSeconds;
    r["logging"] = activeLogs_.contains(m.engine->id());
    // Calibration provenance: how and when this input was calibrated (shown on the meter).
    if (auto ch = app_->engine().channel(m.engine->config().channel); ch && ch->calibration.valid) {
        r["calMethod"] = q(ch->calibration.method);
        const auto t = QDateTime::fromString(q(ch->calibration.timestampUtc), Qt::ISODate);
        r["calDate"] = t.isValid() ? t.toLocalTime().toString("dd MMM yyyy HH:mm") : q(ch->calibration.timestampUtc);
        r["calReference"] = ch->calibration.referenceLevelDb;
    }
    auto s = m.engine->readings();
    if (!s) {
        r["stale"] = true;
        r["inputConnected"] = false;
        return r;
    }
    // Signal integrity: frozen levels must not look live.
    r["stale"] = s->stale;
    r["inputConnected"] = s->inputConnected;
    r["dataAge"] = s->dataAgeSeconds;
    const auto& l = s->levels;
    r["calibrated"] = s->calibrated;
    r["unit"] = s->calibrated ? "dB SPL" : "dBFS";
    r["compensation"] = s->compensationDb;
    r["compensationNote"] = q(m.engine->config().compensationNote);
    auto put = [&](const char* k, double v) { r[k] = std::isfinite(v) ? v : -999.0; };
    put("LAF", l.laf);
    put("LAS", l.las);
    put("LCF", l.lcf);
    put("LCS", l.lcs);
    put("LZF", l.lzf);
    put("LZS", l.lzs);
    put("LApk", l.lapk);
    put("LCpk", l.lcpk);
    put("LZpk", l.lzpk);
    put("LAFmax", l.lafMax);
    put("LAFmin", l.lafMin);
    put("LASmax", l.lasMax);
    put("LCpkMax", l.lcpkMax);
    put("LZpkMax", l.lzpkMax);
    put("LAeq", l.laeq);
    put("LCeq", l.lceq);
    put("LZeq", l.lzeq);
    put("LAeqTotal", l.laeqTotal);
    put("LCeqTotal", l.lceqTotal);
    put("CminusA", l.cMinusA);
    put("L10", l.l10);
    put("L50", l.l50);
    put("L90", l.l90);
    put("oshaDose", l.oshaDosePercent);
    put("oshaTwa", l.oshaTwa);
    put("oshaProjected", l.oshaProjectedPercent);
    put("nioshDose", l.nioshDosePercent);
    put("nioshTwa", l.nioshTwa);
    put("nioshProjected", l.nioshProjectedPercent);
    r["elapsed"] = l.elapsedSeconds;
    r["windowSeconds"] = l.windowSeconds;
    QVariantList oc, ol;
    for (std::size_t b = 0; b < l.octaveCenters.size(); ++b) {
        oc << q(dsp::frequencyLabel(l.octaveCenters[b]));
        ol << l.octaveLeq[b];
    }
    r["octaveLabels"] = oc;
    r["octaveLeq"] = ol;
    const double v = metricValue(l, m.metric);
    r["metricValue"] = v;
    r["state"] = v >= m.alarm ? "alarm" : v >= m.warning ? "warning" : "ok";
    return r;
}

void SplController::tick() {
    // queued log intervals (from the analysis thread)
    std::vector<engine::SplIntervalRecord> recs;
    {
        std::lock_guard lock(intervalMutex_);
        recs.swap(pendingIntervals_);
    }
    for (const auto& r : recs) {
        Meter* meter = nullptr;
        for (auto& m : meters2_)
            if (m.engine->id() == r.engineId) meter = &m;
        const auto log = activeLogs_.find(r.engineId);
        using Kind = engine::SplIntervalRecord::Kind;
        if (r.kind == Kind::GapStart || r.kind == Kind::GapEnd) {
            // Outages go into the (hash-chained) log so a report can never look complete when it is not.
            const QString label = meter ? meter->label : QString("meter %1").arg(r.engineId);
            if (r.kind == Kind::GapStart) {
                if (meter && meter->t0 >= 0) meter->intervals.emplace_back(r.endTimeSeconds - meter->t0, kNaN);  // break the chart
                app_->logEvent("SPL", label + ": input lost — no audio, levels are not being measured");
                if (log != activeLogs_.end())
                    app_->splLogger().event(log->second, "input-lost", (label + ": input lost, no audio; not measuring").toStdString(), 0.0);
            } else {
                app_->logEvent("SPL", label + QString(": input restored after %1 s without audio").arg(r.gapSeconds, 0, 'f', 1));
                if (log != activeLogs_.end())
                    app_->splLogger().event(log->second, "input-restored",
                                            (label + QString(": input restored after %1 s without audio").arg(r.gapSeconds, 0, 'f', 1)).toStdString(),
                                            r.gapSeconds);
            }
            continue;
        }
        if (meter) {
            if (meter->t0 < 0) meter->t0 = r.endTimeSeconds;
            meter->intervals.emplace_back(r.endTimeSeconds - meter->t0, r.interval.laeq);
            while (meter->intervals.size() > 20000) meter->intervals.pop_front();
        }
        if (log != activeLogs_.end()) app_->splLogger().push(log->second, r);
    }
    const double now = app_->engine().timeSeconds();
    QVariantList list;
    for (auto& m : meters2_) {
        QVariantMap r = readingsMap(m);
        if (r["stale"].toBool()) {
            // Frozen values: no threshold events, and a break in the history chart.
            if (!m.history.empty() && !std::isnan(m.history.back().y())) m.history.emplace_back(now, kNaN);
            list << r;
            continue;
        }
        if (r.contains("metricValue")) {
            const double v = r["metricValue"].toDouble();
            const bool alarm = v >= m.alarm, warn = v >= m.warning;
            if (alarm && !m.alarmState)
                if (auto it = activeLogs_.find(m.engine->id()); it != activeLogs_.end())
                    app_->splLogger().event(it->second, "alarm", (m.metric + " above alarm threshold").toStdString(), v);
            if (warn && !m.warningState && !alarm)
                if (auto it = activeLogs_.find(m.engine->id()); it != activeLogs_.end())
                    app_->splLogger().event(it->second, "warning", (m.metric + " above warning threshold").toStdString(), v);
            m.alarmState = alarm;
            m.warningState = warn;
            if (m.history.empty() || now - m.history.back().x() >= 0.5) {
                m.history.emplace_back(now, r["LAF"].toDouble());
                while (!m.history.empty() && now - m.history.front().x() > 600.0) m.history.pop_front();
            }
        }
        list << r;
    }
    meters_ = list;
    emit metersChanged();
    emit curvesChanged();
}

void SplController::viewLog(qint64 id) {
    viewedLog_.clear();
    viewedLaeq_.clear();
    viewedLafMax_.clear();
    if (id >= 0) {
        app_->splLogger().flush();
        const auto info = app_->library().splLog(id);
        if (info) {
            const auto entries = app_->library().splEntries(id);
            const auto integrity = app_->library().verifySplLog(id);
            QDateTime start;
            double sumA = 0, secs = 0, maxF = -1e9, maxPk = -1e9, gapSecs = 0, minutes = 0;
            int records = 0, gaps = 0;
            QVariantList events;
            for (const auto& e : entries) {
                const auto t = QDateTime::fromString(q(e.timeUtc), Qt::ISODate);
                if (!start.isValid() && t.isValid()) start = t;
                const double m = start.isValid() && t.isValid() ? static_cast<double>(start.msecsTo(t)) / 60000.0 : minutes;
                if (e.type == "record") {
                    viewedLaeq_.emplace_back(m, e.laeq);
                    viewedLafMax_.emplace_back(m, e.lafMax);
                    sumA += e.seconds * std::pow(10.0, e.laeq / 10.0);
                    secs += e.seconds;
                    maxF = std::max(maxF, e.lafMax);
                    maxPk = std::max(maxPk, e.lcpk);
                    ++records;
                    minutes = m;
                    continue;
                }
                if (e.type == "input-lost") {
                    ++gaps;
                    viewedLaeq_.emplace_back(m, std::numeric_limits<double>::quiet_NaN());  // break the line at outages
                    viewedLafMax_.emplace_back(m, std::numeric_limits<double>::quiet_NaN());
                }
                if (e.type == "input-restored") gapSecs += e.level;
                QVariantMap ev;
                ev["time"] = t.isValid() ? t.toLocalTime().toString("dd MMM HH:mm:ss") : q(e.timeUtc);
                ev["type"] = q(e.type);
                ev["text"] = q(e.text);
                ev["level"] = e.level;
                events << ev;
            }
            const QString unit = info->calibrated ? "dB SPL" : "dBFS";
            viewedLog_["id"] = static_cast<double>(id);
            viewedLog_["name"] = q(info->name);
            viewedLog_["started"] = QDateTime::fromString(q(info->startedUtc), Qt::ISODate).toLocalTime().toString("dd MMM yyyy HH:mm");
            viewedLog_["stopped"] = info->stoppedUtc.empty() ? QString("running") : QDateTime::fromString(q(info->stoppedUtc), Qt::ISODate).toLocalTime().toString("HH:mm");
            viewedLog_["records"] = records;
            viewedLog_["durationMinutes"] = std::max(1.0, minutes);
            viewedLog_["unit"] = unit;
            viewedLog_["summary"] =
                secs > 0 ? QString("LAeq %1 · LAFmax %2 · LCpeak %3 %4 over %5 min of measured audio")
                               .arg(10.0 * std::log10(sumA / secs), 0, 'f', 1)
                               .arg(maxF, 0, 'f', 1)
                               .arg(maxPk, 0, 'f', 1)
                               .arg(unit)
                               .arg(secs / 60.0, 0, 'f', 1)
                         : QString("no interval records");
            viewedLog_["coverage"] = gaps == 0 ? QString("no input outages recorded")
                                               : QString("%1 input outage(s), %2 s without audio").arg(gaps).arg(gapSecs, 0, 'f', 1);
            viewedLog_["integrity"] = QString(integrity.ok ? "hash chain verified" : "INTEGRITY FAILED: ") + (integrity.ok ? QString() : q(integrity.message));
            viewedLog_["integrityOk"] = integrity.ok;
            viewedLog_["events"] = events;
        }
    }
    emit viewedLogChanged();
    emit curvesChanged();
}

QVector<PlotCurve> SplController::curves(int kind) const {
    QVector<PlotCurve> out;
    if (kind == PlotView::Histogram && !viewedLog_.isEmpty()) {  // a stored log is being viewed
        PlotCurve a, f;
        a.name = "LAeq per interval";
        a.color = QColor("#4FC3F7");
        a.width = 1.4f;
        f.name = "LAFmax per interval";
        f.color = QColor("#FF8A65");
        f.width = 1.0f;
        for (const auto& p : viewedLaeq_) a.points << p;
        for (const auto& p : viewedLafMax_) f.points << p;
        out << a << f;
        return out;
    }
    const double now = app_->engine().timeSeconds();
    for (const auto& m : meters2_) {
        PlotCurve c;
        c.name = m.label + (kind == PlotView::Histogram ? " LAeq/interval" : " LAF");
        c.color = QColor(m.color);
        c.width = 1.4f;
        if (kind == PlotView::Histogram) {
            for (const auto& p : m.intervals) c.points << QPointF(p.x() / 60.0, p.y());
        } else {
            for (const auto& p : m.history) c.points << QPointF((p.x() - now) / 60.0, p.y());
        }
        out << c;
    }
    return out;
}

QString SplController::webUrl() const {
    auto* r = qobject_cast<RemoteController*>(app_->remote());
    return r && r->running() && !r->urls().isEmpty() ? r->urls().front() : QString();
}

QString SplController::startLogging(const QString& name) {
    if (meters2_.empty()) return "add a meter first";
    for (auto& m : meters2_) {
        if (activeLogs_.contains(m.engine->id())) continue;
        auto cfg = m.engine->config();
        if (cfg.logIntervalSeconds <= 0.0) {
            cfg.logIntervalSeconds = 1.0;
            m.engine->setConfig(cfg);
        }
        auto s = m.engine->readings();
        data::SplLogInfo info;
        info.name = (name.isEmpty() ? QString("SPL log") : name).toStdString() + " - " + m.label.toStdString();
        info.intervalSeconds = cfg.logIntervalSeconds;
        info.channel = app_->channelKey(cfg.channel).toStdString() + " (" + m.label.toStdString() + ")";
        info.calibrated = s && s->calibrated;
        info.calibrationOffsetDb = s ? s->calibrationOffsetDb : 0.0;
        info.compensationDb = s ? s->compensationDb : 0.0;
        info.compensationNote = cfg.compensationNote;
        if (s) info.octaveCenters = s->levels.octaveCenters;
        const auto id = app_->splLogger().start(info);
        if (!id) return "could not create the log: " + q(app_->library().lastError());
        activeLogs_[m.engine->id()] = id;
    }
    app_->logEvent("SPL", "logging started");
    emit loggingChanged();
    emit logsChanged();
    return {};
}

void SplController::stopLogging() {
    for (auto& [eid, lid] : activeLogs_) app_->splLogger().stop(lid);
    if (!activeLogs_.empty()) app_->logEvent("SPL", "logging stopped");
    activeLogs_.clear();
    emit loggingChanged();
    emit logsChanged();
}

void SplController::addNote(const QString& text) {
    for (auto& [eid, lid] : activeLogs_) app_->splLogger().event(lid, "note", text.toStdString());
}

QVariantList SplController::logs() const {
    QVariantList r;
    for (const auto& l : app_->library().splLogs()) {
        QVariantMap m;
        m["id"] = static_cast<double>(l.id);
        m["name"] = q(l.name);
        m["started"] = q(l.startedUtc);  // ISO 8601 UTC (also served by the REST API)
        m["stopped"] = q(l.stoppedUtc);
        // for display: local time, like every other time in the UI
        auto local = [](const std::string& utc, const char* fmt) {
            const auto t = QDateTime::fromString(q(utc), Qt::ISODate);
            return t.isValid() ? t.toLocalTime().toString(fmt) : q(utc);
        };
        m["startedLocal"] = local(l.startedUtc, "dd MMM yyyy HH:mm:ss");
        m["stoppedLocal"] = l.stoppedUtc.empty() ? QString() : local(l.stoppedUtc, "HH:mm:ss");
        m["calibrated"] = l.calibrated;
        m["compensation"] = l.compensationDb;
        r << m;
    }
    return r;
}

QVariantMap SplController::verifyLog(qint64 id) {
    app_->splLogger().flush();
    const auto rep = app_->library().verifySplLog(id);
    QVariantMap r;
    r["ok"] = rep.ok;
    r["message"] = q(rep.message);
    r["entries"] = static_cast<int>(rep.entries);
    return r;
}

QVariantList SplController::logSeries(qint64 id) const {
    QVariantList r;
    for (const auto& e : app_->library().splEntries(id))
        if (e.type == "record") {
            QVariantMap m;
            m["t"] = q(e.timeUtc);
            m["laeq"] = e.laeq;
            m["lceq"] = e.lceq;
            m["lafmax"] = e.lafMax;
            r << m;
        }
    return r;
}

QString SplController::exportLog(qint64 id, const QString& format, const QUrl& file) {
    app_->splLogger().flush();
    const std::string path = localPath(file);
    std::string err;
    if (format == "csv") return app_->library().exportSplLogCsv(id, path, &err) ? QString() : q(err);
    if (format == "json") return app_->library().exportSplLogJson(id, path, &err) ? QString() : q(err);
    // PDF report
    const auto info = app_->library().splLog(id);
    if (!info) return "log not found";
    const auto entries = app_->library().splEntries(id);
    const auto integrity = app_->library().verifySplLog(id);
    QPdfWriter pdf(q(path));
    pdf.setPageSize(QPageSize(QPageSize::A4));
    pdf.setResolution(150);
    pdf.setTitle(q(info->name));
    pdf.setCreator("AETHER");
    QPainter p(&pdf);
    if (!p.isActive()) return "cannot write the PDF";
    const int W = pdf.width();
    int y = 40;
    QFont title("Segoe UI", 16, QFont::Bold), body("Segoe UI", 9), mono("Consolas", 8);
    p.setFont(title);
    p.drawText(0, y, "AETHER SPL log report");
    y += 50;
    p.setFont(body);
    const QString unit = info->calibrated ? "dB SPL" : "dBFS (uncalibrated)";
    double sumA = 0, sumC = 0, secs = 0, maxF = -1e9, maxPk = -1e9, gapSecs = 0;
    int records = 0, alarms = 0, notes = 0, gaps = 0, partial = 0;
    for (const auto& e : entries) {
        if (e.type == "record") {
            sumA += e.seconds * std::pow(10.0, e.laeq / 10.0);
            sumC += e.seconds * std::pow(10.0, e.lceq / 10.0);
            secs += e.seconds;
            maxF = std::max(maxF, e.lafMax);
            maxPk = std::max(maxPk, e.lcpk);
            ++records;
            if (!e.text.empty()) ++partial;
        } else if (e.type == "alarm" || e.type == "warning") {
            ++alarms;
        } else if (e.type == "note") {
            ++notes;
        } else if (e.type == "input-lost") {
            ++gaps;
        } else if (e.type == "input-restored") {
            gapSecs += e.level;
        }
    }
    const QStringList lines = {
        "Log: " + q(info->name),
        "Started: " + q(info->startedUtc) + "    Stopped: " + q(info->stoppedUtc),
        "Input: " + q(info->channel),
        "Levels: " + unit + (info->calibrated ? QString("  (calibration offset %1 dB; software calibration, not a certified sound level meter)").arg(info->calibrationOffsetDb, 0, 'f', 2) : QString()),
        QString("Location compensation: %1 dB %2").arg(info->compensationDb, 0, 'f', 1).arg(q(info->compensationNote)),
        QString("Integrity: %1 (%2)").arg(integrity.ok ? "verified" : "FAILED").arg(q(integrity.message)),
        QString("Measured audio %1 min, %2 intervals of %3 s, %4 alarms/warnings, %5 notes").arg(secs / 60.0, 0, 'f', 1).arg(records).arg(info->intervalSeconds).arg(alarms).arg(notes),
        gaps == 0 ? QString("Coverage: no input outages recorded")
                  : QString("COVERAGE: %1 input outage(s), %2 s without audio, %3 partial interval(s) — levels above cover measured audio only")
                        .arg(gaps).arg(gapSecs, 0, 'f', 1).arg(partial),
        secs > 0 ? QString("LAeq %1   LCeq %2   LAFmax %3   LCpeak max %4  (%5)")
                       .arg(10 * std::log10(sumA / secs), 0, 'f', 1).arg(10 * std::log10(sumC / secs), 0, 'f', 1).arg(maxF, 0, 'f', 1).arg(maxPk, 0, 'f', 1).arg(unit)
                 : QString("no records")};
    for (const auto& l : lines) {
        p.drawText(0, y, l);
        y += 28;
    }
    // chart of LAeq per interval
    y += 20;
    const QRect chart(60, y, W - 80, 420);
    p.setPen(QColor(180, 180, 180));
    p.drawRect(chart);
    double lo = 1e9, hi = -1e9;
    for (const auto& e : entries)
        if (e.type == "record") {
            lo = std::min(lo, e.laeq);
            hi = std::max(hi, std::max(e.laeq, e.lafMax));
        }
    if (records > 1 && hi > lo) {
        lo = std::floor(lo / 10.0) * 10.0;
        hi = std::ceil(hi / 10.0) * 10.0;
        for (double v = lo; v <= hi; v += 10.0) {
            const int yy = chart.bottom() - static_cast<int>((v - lo) / (hi - lo) * chart.height());
            p.setPen(QColor(220, 220, 220));
            p.drawLine(chart.left(), yy, chart.right(), yy);
            p.setPen(Qt::black);
            p.drawText(chart.left() - 55, yy + 8, QString::number(v));
        }
        auto plot = [&](auto get, QColor col) {
            QPainterPath curve;
            int i = 0;
            for (const auto& e : entries) {
                if (e.type != "record") continue;
                const double x = chart.left() + chart.width() * static_cast<double>(i) / (records - 1);
                const double yy = chart.bottom() - (get(e) - lo) / (hi - lo) * chart.height();
                if (i++ == 0) curve.moveTo(x, yy);
                else curve.lineTo(x, yy);
            }
            p.setPen(QPen(col, 2));
            p.drawPath(curve);
        };
        plot([](const data::SplLogEntry& e) { return e.lafMax; }, QColor(240, 150, 60));
        plot([](const data::SplLogEntry& e) { return e.laeq; }, QColor(30, 110, 200));
        p.setPen(Qt::black);
        p.drawText(chart.left(), chart.bottom() + 30, "blue: LAeq per interval   orange: LAFmax per interval");
    }
    y = chart.bottom() + 70;
    p.setFont(mono);
    p.drawText(0, y, "seq  time (UTC)            type     LAeq   LCeq  LAFmax  LCpk   text");
    y += 22;
    for (const auto& e : entries) {
        if (y > pdf.height() - 40) {
            pdf.newPage();
            y = 40;
        }
        if (e.type == "record" && records > 60 && e.seq % std::max(1, records / 60) != 0) continue;
        p.drawText(0, y, QString::fromStdString(std::format("{:4} {:20} {:8} {:6.1f} {:6.1f} {:6.1f} {:6.1f}  {}", e.seq, e.timeUtc, e.type, e.laeq, e.lceq,
                                                            e.lafMax, e.lcpk, e.text)));
        y += 20;
    }
    p.end();
    return {};
}

// ================================================================================================
// Generator
// ================================================================================================
GeneratorController::GeneratorController(AppController* app) : QObject(app), app_(app), presets_(data::defaultGeneratorPresets()) {}

void GeneratorController::reset() {
    stopLineCheck();
    lineCheck_.reset();
    if (id_) app_->engine().removeGenerator(id_);
    id_ = 0;
    ensureGenerator();
    emit settingsChanged();
}

void GeneratorController::ensureGenerator() {
    if (id_) {
        // bind to the first open output if none selected yet
        auto s = app_->engine().generatorSettings(id_);
        if (s && s->outputDeviceId.empty()) {
            const auto outs = app_->engine().outputs();
            if (!outs.empty()) {
                s->outputDeviceId = outs.front().config.deviceId;
                if (s->routes.empty()) s->routes = {{0, 0.0, true}};
                std::string err;
                app_->engine().updateGenerator(id_, *s, &err);
                emit settingsChanged();
            }
        }
        return;
    }
    engine::GeneratorSettings g;
    g.name = "Generator";
    g.signal.type = dsp::SignalType::PinkNoise;
    g.signal.levelDbfs = engine::kDefaultGeneratorLevelDbfs;
    const auto outs = app_->engine().outputs();
    if (!outs.empty()) {
        g.outputDeviceId = outs.front().config.deviceId;
        g.routes = {{0, 0.0, true}};
    }
    id_ = app_->engine().addGenerator(g);
    emit settingsChanged();
}

QVariantMap GeneratorController::settings() const {
    auto s = app_->engine().generatorSettings(id_);
    if (!s) return {};
    return jsonToVariant(data::toJson(*s)).toMap();
}

QStringList GeneratorController::signalTypes() const {
    QStringList r;
    for (auto t : dsp::allSignalTypes()) r << q(std::string(dsp::signalTypeName(t)));
    return r;
}

QVariantList GeneratorController::presets() const {
    QVariantList r;
    for (const auto& p : presets_) {
        QVariantMap m;
        m["name"] = q(p.name);
        m["type"] = q(std::string(dsp::signalTypeName(p.settings.signal.type)));
        m["level"] = p.settings.signal.levelDbfs;
        r << m;
    }
    return r;
}

double GeneratorController::safetyLimit() const { return app_->engine().safetyLimitDbfs(); }

QString GeneratorController::apply(const QVariantMap& m) {
    ensureGenerator();
    auto s = app_->engine().generatorSettings(id_).value_or(engine::GeneratorSettings{});
    data::fromJson(variantToJson(m), s);
    // fromJson caps levels to the default safety limit; respect a raised limit for explicit edits
    if (m.contains("signal")) s.signal.levelDbfs = std::min(m["signal"].toMap().value("levelDbfs", s.signal.levelDbfs).toDouble(), safetyLimit());
    std::string err;
    const bool ok = app_->engine().updateGenerator(id_, s, &err);
    emit settingsChanged();
    return ok ? QString() : q(err);
}

QString GeneratorController::enable() {
    std::string err;
    if (!app_->engine().enableGenerator(id_, &err)) return q(err);
    app_->logEvent("Generator", "enabled");
    tick();
    return {};
}

void GeneratorController::disable() {
    app_->engine().disableGenerator(id_);
    tick();
}

QString GeneratorController::setLevel(double dbfs, bool confirm) {
    std::string err;
    if (!app_->engine().setGeneratorLevel(id_, dbfs, confirm, &err)) return q(err);
    emit settingsChanged();
    tick();
    return {};
}

QString GeneratorController::stepLevel(double delta, bool confirm) {
    auto s = app_->engine().generatorSettings(id_);
    if (!s) return "no generator";
    return setLevel(std::round((s->signal.levelDbfs + delta) * 10.0) / 10.0, confirm);
}

void GeneratorController::recallPreset(int index) {
    if (index < 0 || index >= static_cast<int>(presets_.size())) return;
    auto cur = app_->engine().generatorSettings(id_).value_or(engine::GeneratorSettings{});
    auto s = presets_[static_cast<std::size_t>(index)].settings;
    // A preset changes the signal, never the routing, and never turns the output on.
    s.outputDeviceId = cur.outputDeviceId;
    s.routes = cur.routes;
    if (s.routes.empty()) s.routes = {{0, 0.0, true}};
    const bool wasOn = app_->engine().generatorStatus(id_).enabled;
    if (wasOn) app_->engine().disableGenerator(id_);
    std::string err;
    app_->engine().updateGenerator(id_, s, &err);
    emit settingsChanged();
}

void GeneratorController::storePreset(int index, const QString& name) {
    auto s = app_->engine().generatorSettings(id_);
    if (!s) return;
    data::GeneratorPreset p{name.toStdString(), *s};
    if (index >= 0 && index < static_cast<int>(presets_.size()))
        presets_[static_cast<std::size_t>(index)] = p;
    else
        presets_.push_back(p);
    saveGlobalPresets();
    emit presetsChanged();
}

void GeneratorController::saveGlobalPresets() const {
    if (app_->testMode()) return;  // test aids never touch the user's settings
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& p : presets_) arr.push_back({{"name", p.name}, {"settings", data::toJson(p.settings)}});
    QSettings().setValue("generator/presets", q(arr.dump()));
}

void GeneratorController::loadGlobalPresets() {
    const QString text = QSettings().value("generator/presets").toString();
    if (text.isEmpty()) return;  // keep the built-in defaults until the user stores one
    try {
        const auto arr = nlohmann::json::parse(text.toStdString());
        std::vector<data::GeneratorPreset> list;
        for (const auto& e : arr) {
            data::GeneratorPreset p;
            p.name = e.value("name", std::string("preset"));
            if (auto it = e.find("settings"); it != e.end()) data::fromJson(*it, p.settings);
            list.push_back(std::move(p));
        }
        if (!list.empty()) presets_ = std::move(list);
    } catch (const std::exception&) {
        // a damaged entry leaves the defaults in place
    }
    emit presetsChanged();
}

void GeneratorController::mergePresets(const std::vector<data::GeneratorPreset>& more) {
    bool added = false;
    for (const auto& p : more)
        if (std::none_of(presets_.begin(), presets_.end(), [&](const auto& x) { return x.name == p.name; })) {
            presets_.push_back(p);
            added = true;
        }
    if (added) saveGlobalPresets();
    emit presetsChanged();
}

QString GeneratorController::setSafetyLimit(double dbfs, bool confirmed) {
    if (dbfs > engine::kDefaultSafetyLimitDbfs && !confirmed) return "raising the limit above -6 dBFS needs confirmation";
    app_->engine().setSafetyLimitDbfs(dbfs);
    emit settingsChanged();
    return {};
}

void GeneratorController::tick() {
    const auto st = app_->engine().generatorStatus(id_);
    QVariantMap m;
    m["enabled"] = st.enabled;
    m["emergency"] = st.emergencyStopped;
    m["level"] = st.levelDbfs;
    m["estimatedPeak"] = st.estimatedPeakDbfs;
    m["headroomWarning"] = st.headroomWarning;
    m["clipCount"] = static_cast<double>(st.outputClipCount);
    m["clipping"] = st.clipping;
    m["outputPeak"] = st.outputPeakDbfs;
    m["finished"] = st.finished;
    m["deviceName"] = q(st.deviceName);
    m["deviceOpen"] = st.deviceOpen;
    QVariantList ch;
    for (int c : st.channels) ch << c;
    m["channels"] = ch;
    m["referenceChannel"] = st.referenceChannel;
    m["error"] = q(st.error);
    if (m != status_) {
        status_ = m;
        emit statusChanged();
    }
    // Line check: advance, and publish its state (the outcome is also logged once).
    if (lineCheck_) {
        const bool wasRunning = lineCheck_->running();
        lineCheck_->tick();
        const auto ls = lineCheck_->state();
        QVariantMap l;
        l["running"] = ls.running;
        l["step"] = ls.step + 1;
        l["steps"] = ls.steps;
        l["channel"] = ls.channel;
        l["remaining"] = std::ceil(ls.remainingSeconds);
        l["message"] = q(ls.message);
        if (wasRunning && !ls.running) {
            app_->logEvent("Line check", q(ls.message));
            emit settingsChanged();  // routing restored
        }
        if (l != lineCheckState_) {
            lineCheckState_ = l;
            emit lineCheckChanged();
        }
    }
}

// ================================================================================================
// Impulse response
// ================================================================================================
ImpulseController::ImpulseController(AppController* app) : PlotSource(app), app_(app) {
    cfg_.bandFraction = 1;
}

QString ImpulseController::measure(const QVariantMap& m) {
    if (running()) return "a measurement is already running";
    engine::IrMeasurementConfig c;
    const QString method = m.value("method", "dual").toString();
    c.method = method == "sweep" ? engine::IrMethod::Sweep : method == "prn" ? engine::IrMethod::PeriodicNoise : engine::IrMethod::DualChannel;
    c.reference = m.value("reference", -1).toInt();
    c.measurement = m.value("measurement", -1).toInt();
    c.irLength = static_cast<std::size_t>(m.value("length", 131072).toInt());
    c.averages = m.value("averages", 4).toInt();
    c.delayMs = m.value("delayMs", 0.0).toDouble();
    c.outputDeviceId = m.value("output").toString().toStdString();
    for (const auto& v : m.value("outputChannels").toList()) c.outputChannels.push_back(v.toInt());
    c.levelDbfs = std::min(m.value("level", -20.0).toDouble(), app_->engine().safetyLimitDbfs());
    c.sweepSeconds = m.value("sweepSeconds", 5.0).toDouble();
    c.sweepStartHz = m.value("sweepStart", 20.0).toDouble();
    c.sweepEndHz = m.value("sweepEnd", 20000.0).toDouble();
    c.tailSeconds = m.value("tail", 2.0).toDouble();
    if (c.measurement < 0) return "select the measurement channel";
    if (c.method == engine::IrMethod::DualChannel && c.reference < 0) return "select the reference channel";
    job_ = std::make_unique<engine::IrMeasurement>(app_->engine(), c);
    job_->start();
    wasRunning_ = true;
    emit stateChanged();
    return {};
}

void ImpulseController::cancel() {
    if (job_) job_->cancel();
}

void ImpulseController::tick() {
    if (!job_) return;
    if (job_->running()) {
        emit stateChanged();
        return;
    }
    if (!wasRunning_) return;
    wasRunning_ = false;
    emit stateChanged();
    auto r = job_->result();
    if (!r || !r->ok) {
        app_->logEvent("Impulse response", r ? q(r->error) : QString("failed"));
        return;
    }
    setIr(r->ir, r->sampleRate, r->zeroIndex, "IR " + QDateTime::currentDateTime().toString("HH:mm:ss"), q(r->description) + (r->includesSystemLatency ? " (includes system latency)" : ""));
}

void ImpulseController::setIr(std::vector<double> ir, double fs, std::size_t zero, QString name, QString description) {
    ir_ = std::move(ir);
    fs_ = fs;
    zero_ = zero;
    name_ = std::move(name);
    description_ = std::move(description);
    reanalyze({});
}

void ImpulseController::reanalyze(const QVariantMap& o) {
    if (o.contains("bands")) cfg_.bandFraction = o["bands"].toInt();
    cfg_.fMin = cfg_.bandFraction == 3 ? 50.0 : 63.0;
    cfg_.fMax = cfg_.bandFraction == 3 ? 10000.0 : 8000.0;
    cfg_.speedOfSound = app_->property("speedOfSound").toDouble();
    if (o.contains("earlyLateMs")) cfg_.earlyLateSplitMs = o["earlyLateMs"].toDouble();
    if (o.contains("threshold")) cfg_.reflectionThresholdDb = o["threshold"].toDouble();
    if (o.contains("speechDb")) {
        const double sp = o["speechDb"].toDouble();
        cfg_.sti.applyMaskingAndThreshold = sp > 0.0;
        cfg_.sti.speechLevelDb = dsp::speechOctaveLevels(sp);
        const auto noise = o.value("noiseDb").toList();
        cfg_.sti.applyNoise = noise.size() == 7;
        for (int k = 0; k < noise.size() && k < 7; ++k) cfg_.sti.noiseLevelDb[static_cast<std::size_t>(k)] = noise[k].toDouble();
    }
    if (ir_.empty() || fs_ <= 0.0) return;
    analysis_ = dsp::analyzeImpulseResponse(ir_, fs_, cfg_, zero_);
    // Spectrogram over the useful part of the IR (onset - 20 ms .. truncation + 50 %), 1024-point frames.
    {
        const auto t0 = analysis_.onsetIndex > static_cast<std::size_t>(0.02 * fs_) ? analysis_.onsetIndex - static_cast<std::size_t>(0.02 * fs_) : 0;
        const auto len = std::min(ir_.size() - t0, static_cast<std::size_t>(std::max(0.2, 1.5 * analysis_.broadbandZ.truncationSeconds) * fs_));
        spectrogram_ = dsp::computeSpectrogram(std::span<const double>(ir_).subspan(t0, len), fs_, 1024, std::max<std::size_t>(32, len / 400));
        ++generation_;
    }
    QVariantMap a;
    a["name"] = name_;
    a["description"] = description_;
    a["valid"] = analysis_.valid;
    a["length"] = static_cast<int>(ir_.size());
    a["sampleRate"] = fs_;
    a["durationMs"] = 1000.0 * static_cast<double>(ir_.size()) / fs_;
    a["onsetMs"] = analysis_.onsetMs;
    a["peakMs"] = analysis_.peakMs;
    a["distanceM"] = analysis_.distanceM;
    a["sti"] = analysis_.sti.valid ? analysis_.sti.sti : -1.0;
    a["stipa"] = analysis_.sti.valid ? analysis_.sti.stipa : -1.0;
    a["cis"] = analysis_.sti.cis;
    a["alcons"] = analysis_.sti.alconsPercent;
    a["stiRating"] = q(std::string(dsp::stiQualification(analysis_.sti.sti)));
    a["stiCorrections"] = analysis_.sti.maskingApplied ? "masking + threshold" + QString(analysis_.sti.noiseApplied ? " + noise" : "") : "none (noiseless IR)";
    QVariantList refl;
    for (const auto& r : analysis_.reflections) {
        QVariantMap m;
        m["timeMs"] = r.timeMs;
        m["levelDb"] = r.levelDb;
        m["pathM"] = r.pathDifferenceM;
        refl << m;
    }
    a["reflections"] = refl;
    analysisMap_ = a;
    bandTable_.clear();
    auto row = [&](const dsp::BandParameters& b) {
        QVariantMap m;
        auto put = [&](const char* k, double v) { m[k] = std::isfinite(v) ? QVariant(v) : QVariant(); };
        m["band"] = q(b.label);
        put("EDT", b.edt.seconds);
        put("T20", b.t20.seconds);
        put("T30", b.t30.seconds);
        put("RT60", b.rt);
        put("C35", b.c35);
        put("C50", b.c50);
        put("C80", b.c80);
        put("Cte", b.cte);
        put("D50", std::isfinite(b.d50) ? b.d50 * 100.0 : kNaN);
        put("Ts", b.tsMs);
        put("INR", b.inrDb);
        put("Curvature", b.curvaturePercent);
        put("rT30", b.t30.correlation);
        m["lundeby"] = b.lundebyConverged;
        // ISO 3382 dynamic-range flags (value shown but marked)
        m["EDT_flag"] = b.edt.valid && !b.edtRangeOk;
        m["T20_flag"] = b.t20.valid && !b.t20RangeOk;
        m["T30_flag"] = b.t30.valid && !b.t30RangeOk;
        m["RT60_flag"] = std::isfinite(b.rt) && !b.rtRangeOk;
        m["RT60_source"] = q(b.rtSource);
        bandTable_ << m;
    };
    row(analysis_.broadbandZ);
    row(analysis_.broadbandA);
    for (const auto& b : analysis_.bands) row(b);
    emit analysisChanged();
    emit curvesChanged();
}

// The IR spectrogram as display rows on a log-frequency grid. Each analysis is a new "generation": its rows
// are numbered from generation * 1e6, so the view appends the whole new spectrogram once.
engine::SpectrographBlock ImpulseController::spectrogramRows(quint64 after, int maxRows) const {
    engine::SpectrographBlock b;
    const quint64 base = generation_ * 1000000ull;
    if (spectrogram_.times.empty() || after >= base + spectrogram_.times.size()) return b;
    const std::size_t cols = 512;
    const double fMin = 20.0, fMax = fs_ / 2.0;
    const double df = fs_ / static_cast<double>((spectrogram_.bins - 1) * 2);
    b.columns = cols;
    b.fMin = fMin;
    b.fMax = fMax;
    b.rowSeconds = spectrogram_.times.size() > 1 ? spectrogram_.times[1] - spectrogram_.times[0] : 0.0;
    const std::size_t first = after > base ? static_cast<std::size_t>(after - base) : 0;
    const std::size_t count = std::min<std::size_t>(spectrogram_.times.size() - first, static_cast<std::size_t>(std::max(1, maxRows)));
    b.firstRow = base + first;
    // Oldest first, as the engine spectrograph does; the view shows the newest (latest time) at the top.
    for (std::size_t r = first; r < first + count; ++r) {
        const float* row = spectrogram_.db.data() + r * spectrogram_.bins;
        for (std::size_t c = 0; c < cols; ++c) {
            const double lo = fMin * std::pow(fMax / fMin, static_cast<double>(c) / cols);
            const double hi = fMin * std::pow(fMax / fMin, static_cast<double>(c + 1) / cols);
            auto k0 = static_cast<std::size_t>(std::ceil(lo / df)), k1 = static_cast<std::size_t>(std::floor(hi / df));
            if (k1 < k0) k0 = k1 = static_cast<std::size_t>(std::lround(std::sqrt(lo * hi) / df));
            float m = -300.0f;
            for (std::size_t k = std::min(k0, spectrogram_.bins - 1); k <= std::min(k1, spectrogram_.bins - 1); ++k) m = std::max(m, row[k]);
            b.data.push_back(m);
        }
    }
    return b;
}

QVariantMap ImpulseController::spectrogramInfo() const {
    QVariantMap m;
    m["frames"] = static_cast<int>(spectrogram_.times.size());
    m["bins"] = static_cast<int>(spectrogram_.bins);
    return m;
}

QVector<PlotCurve> ImpulseController::curves(int kind) const {
    QVector<PlotCurve> out;
    if (ir_.empty() || !analysis_.valid) return out;
    const double toMs = 1000.0 / fs_;
    auto timeCurve = [&](const QString& name, const QColor& col, auto value, std::size_t n) {
        PlotCurve c;
        c.name = name;
        c.color = col;
        c.width = 1.2f;
        c.points.reserve(static_cast<int>(n));
        for (std::size_t i = 0; i < n; ++i) c.points << QPointF((static_cast<double>(i) - static_cast<double>(zero_)) * toMs, value(i));
        return c;
    };
    switch (kind) {
        case PlotView::ImpulseLinear: {
            double pk = 1e-30;
            for (double v : ir_) pk = std::max(pk, std::abs(v));
            out << timeCurve(name_, QColor("#4FC3F7"), [&](std::size_t i) { return ir_[i] / pk; }, ir_.size());
            break;
        }
        case PlotView::ImpulseLog: {
            double pk = 1e-30;
            for (double v : ir_) pk = std::max(pk, std::abs(v));
            out << timeCurve(name_, QColor("#4FC3F7"), [&](std::size_t i) { return dsp::amplitudeToDb(ir_[i] / pk); }, ir_.size());
            break;
        }
        case PlotView::ImpulseEtc: {
            out << timeCurve("ETC", QColor("#FFD54F"), [&](std::size_t i) { return static_cast<double>(analysis_.etcDb[i]); }, analysis_.etcDb.size());
            PlotCurve marks;
            marks.name = "reflections";
            marks.color = QColor("#FF5252");
            marks.style = PlotCurve::Style::Bars;
            for (const auto& r : analysis_.reflections) {
                const double t = analysis_.peakMs + r.timeMs;
                marks.points << QPointF(t, r.levelDb);
                marks.barEdges << QPointF(t - 0.15, t + 0.15);
            }
            out << marks;
            break;
        }
        case PlotView::ImpulseEdc: {
            auto edc = [&](const dsp::BandParameters& b, const QColor& col) {
                PlotCurve c;
                c.name = "EDC " + q(b.label);
                c.color = col;
                c.width = 1.3f;
                for (std::size_t i = 0; i < b.edcDb.size(); ++i)
                    c.points << QPointF(analysis_.onsetMs + static_cast<double>(i) * b.edcStepSeconds * 1000.0, b.edcDb[i]);
                return c;
            };
            out << edc(analysis_.broadbandZ, QColor("#FFFFFF"));
            const char* cols[] = {"#4FC3F7", "#81C784", "#FFD54F", "#FF8A65", "#BA68C8", "#4DB6AC", "#F06292", "#90A4AE"};
            int k = 0;
            for (const auto& b : analysis_.bands)
                if (cfg_.bandFraction == 1) out << edc(b, QColor(cols[k++ % 8]));
            break;
        }
        case PlotView::ImpulseFrequency: {
            PlotCurve c;
            c.name = fdw_ ? QString("FDW %1 cycles").arg(fdwCycles_) : QString("FFT");
            c.color = QColor("#AED581");
            c.width = 1.3f;
            if (fdw_) {
                const auto r = dsp::frequencyDependentWindow(ir_, fs_, analysis_.peakIndex, fdwCycles_, 20.0, std::min(20000.0, fs_ / 2.2), 48);
                for (std::size_t i = 0; i < r.freq.size(); ++i) c.points << QPointF(r.freq[i], r.magnitudeDb[i]);
            } else {
                const auto r = dsp::irFrequencyResponse(ir_, fs_, zero_);
                for (std::size_t i = 0; i < r.freq.size(); ++i) c.points << QPointF(r.freq[i], r.magnitudeDb[i]);
            }
            out << c;
            break;
        }
        case PlotView::Histogram: {
            PlotCurve c;
            c.name = histogramParameter_;
            c.color = QColor("#7986CB");
            c.style = PlotCurve::Style::Bars;
            const double half = std::pow(10.0, 0.3 / (2.0 * std::max(1, cfg_.bandFraction)));
            for (const auto& b : analysis_.bands) {
                double v = kNaN;
                if (histogramParameter_ == "EDT") v = b.edt.seconds;
                else if (histogramParameter_ == "T20") v = b.t20.seconds;
                else if (histogramParameter_ == "T30") v = b.t30.seconds;
                else if (histogramParameter_ == "C50") v = b.c50;
                else if (histogramParameter_ == "C80") v = b.c80;
                else if (histogramParameter_ == "D50") v = b.d50 * 100.0;
                else if (histogramParameter_ == "Ts") v = b.tsMs;
                c.points << QPointF(b.center, std::isfinite(v) ? v : kNaN);
                c.barEdges << QPointF(b.center / half, b.center * half);
            }
            out << c;
            break;
        }
        default: break;
    }
    return out;
}

QString ImpulseController::importWav(const QUrl& file) {
    std::string err;
    auto d = audio::readAudioFile(localPath(file), &err);
    if (!d) return q(err);
    setIr(d->channelDouble(0), d->sampleRate, 0, QUrl(file).fileName(), "Imported WAV impulse response");
    return {};
}

QString ImpulseController::exportWav(const QUrl& file) {
    if (ir_.empty()) return "no impulse response";
    audio::AudioData d;
    d.sampleRate = fs_;
    d.channels = 1;
    d.samples.assign(ir_.begin(), ir_.end());
    std::string err;
    return audio::writeWavFile(localPath(file), d, audio::SampleFormat::Float32, &err) ? QString() : q(err);
}

QString ImpulseController::saveAsTrace(const QString& name) {
    if (ir_.empty()) return "no impulse response";
    data::Trace t;
    t.id = data::newId();
    t.name = (name.isEmpty() ? name_ : name).toStdString();
    t.kind = data::TraceKind::Impulse;
    t.createdUtc = data::nowUtc();
    t.source = description_.toStdString();
    t.sampleRate = fs_;
    t.ir.assign(ir_.begin(), ir_.end());
    t.irZeroIndex = zero_;
    app_->tracesController()->add(std::move(t));
    return {};
}

QString ImpulseController::loadTrace(const QString& id) {
    for (const auto& t : app_->tracesController()->all())
        if (q(t.id) == id && t.kind == data::TraceKind::Impulse) {
            setIr(std::vector<double>(t.ir.begin(), t.ir.end()), t.sampleRate, t.irZeroIndex, q(t.name), q(t.source));
            return {};
        }
    return "impulse trace not found";
}

QString ImpulseController::exportTable(const QUrl& file) {
    std::ofstream o(localPath(file));
    if (!o) return "cannot write file";
    // *_range_ok: the ISO 3382 dynamic-range rule (evaluation range >= 10 dB above the noise) is met.
    o << "band,EDT_s,T20_s,T30_s,RT60_s,C35_dB,C50_dB,C80_dB,D50_pct,Ts_ms,INR_dB,EDT_range_ok,T20_range_ok,T30_range_ok,RT60_source,RT60_range_ok\n";
    for (const auto& v : bandTable_) {
        const auto m = v.toMap();
        o << m["band"].toString().toStdString();
        for (const char* k : {"EDT", "T20", "T30", "RT60", "C35", "C50", "C80", "D50", "Ts", "INR"})
            o << "," << (m[k].isValid() ? QString::number(m[k].toDouble(), 'f', 3).toStdString() : "");
        auto ok = [&](const char* k) { return std::string(m[QString(k) + "_flag"].toBool() ? "no" : "yes"); };
        o << "," << ok("EDT") << "," << ok("T20") << "," << ok("T30") << "," << m["RT60_source"].toString().toStdString() << "," << ok("RT60");
        o << "\n";
    }
    if (analysis_.sti.valid)
        o << std::format("STI,{:.3f}\nSTIPA,{:.3f}\nCIS,{:.3f}\nALcons_pct,{:.2f}\n", analysis_.sti.sti, analysis_.sti.stipa, analysis_.sti.cis,
                         analysis_.sti.alconsPercent);
    return {};
}

}  // namespace aether::app

namespace aether::app {

QString GeneratorController::startLineCheck(const QVariantList& channels, double secondsPerChannel) {
    ensureGenerator();
    std::vector<int> ch;
    for (const auto& v : channels) ch.push_back(v.toInt());
    if (!lineCheck_) lineCheck_ = std::make_unique<engine::LineCheck>(app_->engine());
    std::string err;
    if (!lineCheck_->start(id_, ch, secondsPerChannel, &err)) return q(err);
    app_->logEvent("Line check", QString("started: %1 output(s), %2 s each, at the generator level").arg(ch.size()).arg(secondsPerChannel, 0, 'f', 1));
    tick();
    return {};
}

void GeneratorController::stopLineCheck() {
    if (lineCheck_ && lineCheck_->running()) {
        lineCheck_->stop("stopped by the user");
        app_->logEvent("Line check", "stopped by the user; routing restored, generator off");
        emit settingsChanged();
        tick();
    }
}

std::optional<engine::GeneratorSettings> GeneratorController::settingsForSession() const {
    if (lineCheck_ && lineCheck_->running()) return lineCheck_->original();
    return app_->engine().generatorSettings(id_);
}

}  // namespace aether::app