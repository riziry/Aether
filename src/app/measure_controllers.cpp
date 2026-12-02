// SPDX-License-Identifier: GPL-3.0-or-later
#include "controllers.hpp"

#include "aether/data/json_io.hpp"

#include <QUrl>

#include <cmath>

namespace aether::app {

namespace {
QString q(const std::string& s) { return QString::fromStdString(s); }
std::string localPath(const QUrl& u) { return (u.isLocalFile() ? u.toLocalFile() : u.toString()).toStdString(); }
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
}  // namespace

// ================================================================================================
// Traces and targets
// ================================================================================================
TraceController::TraceController(AppController* app) : QObject(app), app_(app) {}

data::Trace* TraceController::find(const QString& id) {
    for (auto& t : traces_)
        if (q(t.id) == id) return &t;
    return nullptr;
}

QVariantList TraceController::traces() const {
    QVariantList r;
    for (const auto& t : traces_) {
        QVariantMap m;
        m["id"] = q(t.id);
        m["name"] = q(t.name);
        m["kind"] = q(std::string(data::traceKindName(t.kind)));
        m["color"] = q(t.color);
        m["visible"] = t.visible;
        m["folder"] = q(t.folder);
        m["created"] = q(t.createdUtc);
        m["source"] = q(t.source);
        m["notes"] = q(t.notes);
        m["points"] = static_cast<int>(t.kind == data::TraceKind::Impulse ? t.ir.size() : t.freq.size());
        r << m;
    }
    return r;
}

QVariantList TraceController::targets() const {
    QVariantList r;
    for (const auto& t : targets_) {
        QVariantMap m;
        m["id"] = q(t.id);
        m["name"] = q(t.name);
        m["visible"] = t.visible;
        m["offset"] = t.offsetDb;
        m["up"] = t.toleranceUpperDb;
        m["down"] = t.toleranceLowerDb;
        m["builtin"] = t.builtin;
        m["notes"] = q(t.notes);
        m["color"] = q(t.color);
        r << m;
    }
    return r;
}

void TraceController::add(data::Trace t) {
    if (t.color.empty() || t.color == "#4FC3F7") t.color = app_->nextColor().name().toStdString();
    traces_.push_back(std::move(t));
    emit tracesChanged();
}

void TraceController::setAll(std::vector<data::Trace> t, std::vector<data::TargetCurve> targets) {
    traces_ = std::move(t);
    targets_ = std::move(targets);
    emit tracesChanged();
    emit targetsChanged();
}

QVector<PlotCurve> TraceController::traceCurves(data::TraceKind kind, int plotKind) const {
    QVector<PlotCurve> r;
    for (const auto& t : traces_) {
        if (!t.visible || t.kind != kind) continue;
        PlotCurve c;
        c.name = q(t.name);
        c.color = QColor(q(t.color));
        c.width = 1.3f;
        c.dashed = false;
        const std::vector<float>* ys = nullptr;
        switch (plotKind) {
            case PlotView::Magnitude:
            case PlotView::Spectrum: ys = &t.magnitudeDb; break;
            case PlotView::Phase: ys = &t.phaseDeg; break;
            case PlotView::Coherence: ys = &t.coherence; break;
            case PlotView::GroupDelay: ys = &t.groupDelayMs; break;
            default: break;
        }
        if (!ys || ys->size() != t.freq.size()) continue;
        c.points.reserve(static_cast<int>(t.freq.size()));
        for (std::size_t i = 0; i < t.freq.size(); ++i) {
            double y = (*ys)[i];
            if (plotKind == PlotView::Coherence) y *= 100.0;
            if (plotKind == PlotView::Phase && i > 0 && std::abs(y - (*ys)[i - 1]) > 180.0) c.points << QPointF(t.freq[i], kNaN);
            c.points << QPointF(t.freq[i], y);
        }
        r << c;
    }
    return r;
}

QVector<PlotCurve> TraceController::targetCurves() const {
    QVector<PlotCurve> r;
    for (const auto& t : targets_) {
        if (!t.visible || t.points.empty()) continue;
        PlotCurve c;
        c.name = q(t.name);
        c.color = QColor(q(t.color));
        c.width = 1.2f;
        c.dashed = true;
        for (double f = 10.0; f <= 40000.0; f *= std::pow(2.0, 1.0 / 12.0)) {
            const double v = t.at(f);
            c.points << QPointF(f, v);
            if (t.toleranceUpperDb > 0.0 || t.toleranceLowerDb > 0.0) {
                c.upper << QPointF(f, v + t.toleranceUpperDb);
                c.lower << QPointF(f, v - t.toleranceLowerDb);
            }
        }
        r << c;
    }
    return r;
}

void TraceController::setVisible(const QString& id, bool v) {
    if (auto* t = find(id)) t->visible = v;
    emit tracesChanged();
}
void TraceController::rename(const QString& id, const QString& name) {
    if (auto* t = find(id)) t->name = name.toStdString();
    emit tracesChanged();
}
void TraceController::setColor(const QString& id, const QString& color) {
    if (auto* t = find(id)) t->color = color.toStdString();
    emit tracesChanged();
}
void TraceController::setFolder(const QString& id, const QString& folder) {
    if (auto* t = find(id)) t->folder = folder.toStdString();
    emit tracesChanged();
}
void TraceController::setNotes(const QString& id, const QString& notes) {
    if (auto* t = find(id)) t->notes = notes.toStdString();
    emit tracesChanged();
}
void TraceController::remove(const QString& id) {
    std::erase_if(traces_, [&](const data::Trace& t) { return q(t.id) == id; });
    emit tracesChanged();
}
void TraceController::duplicate(const QString& id) {
    if (auto* t = find(id)) {
        data::Trace c = *t;
        c.id = data::newId();
        c.name += " copy";
        c.color = app_->nextColor().name().toStdString();
        traces_.push_back(std::move(c));
        emit tracesChanged();
    }
}
void TraceController::move(const QString& id, int delta) {
    for (std::size_t i = 0; i < traces_.size(); ++i)
        if (q(traces_[i].id) == id) {
            const auto j = static_cast<std::ptrdiff_t>(i) + delta;
            if (j < 0 || j >= static_cast<std::ptrdiff_t>(traces_.size())) return;
            std::swap(traces_[i], traces_[static_cast<std::size_t>(j)]);
            emit tracesChanged();
            return;
        }
}

QString TraceController::average(const QStringList& ids, const QString& type, const QString& name) {
    std::vector<const data::Trace*> list;
    for (const auto& id : ids)
        if (auto* t = find(id)) list.push_back(t);
    auto ty = dsp::traceAverageFromName(type.toStdString());
    if (!ty) return "unknown averaging type";
    std::string err;
    auto avg = data::averageTraces(list, *ty, name.isEmpty() ? std::string("Average") : name.toStdString(), &err);
    if (!avg) return q(err);
    add(std::move(*avg));
    return {};
}

QString TraceController::exportText(const QString& id, const QUrl& file) {
    auto* t = find(id);
    if (!t) return "trace not found";
    std::string err;
    return data::exportTraceText(*t, localPath(file), &err) ? QString() : q(err);
}

QString TraceController::importText(const QUrl& file) {
    std::string err;
    auto t = data::importTraceText(localPath(file), &err);
    if (!t) return q(err);
    add(std::move(*t));
    return {};
}

QVariantMap TraceController::info(const QString& id) const {
    QVariantMap m;
    for (const auto& t : traces_) {
        if (q(t.id) != id) continue;
        m["name"] = q(t.name);
        m["kind"] = q(std::string(data::traceKindName(t.kind)));
        m["created"] = q(t.createdUtc);
        m["source"] = q(t.source);
        m["channels"] = q(t.channels);
        m["sampleRate"] = t.sampleRate;
        m["fftSize"] = static_cast<int>(t.fftSize);
        m["delayMs"] = t.delayMs;
        m["calibrated"] = t.calibrated;
        m["offsetDb"] = t.offsetDb;
        m["notes"] = q(t.notes);
        m["settings"] = q(t.settings.dump(1));
    }
    return m;
}

void TraceController::setTargetVisible(const QString& id, bool v) {
    for (auto& t : targets_)
        if (q(t.id) == id) t.visible = v;
    emit targetsChanged();
}
void TraceController::setTargetOffset(const QString& id, double db) {
    for (auto& t : targets_)
        if (q(t.id) == id) t.offsetDb = db;
    emit targetsChanged();
}
void TraceController::setTargetTolerance(const QString& id, double up, double down) {
    for (auto& t : targets_)
        if (q(t.id) == id) {
            t.toleranceUpperDb = up;
            t.toleranceLowerDb = down;
        }
    emit targetsChanged();
}
double TraceController::fitTarget(const QString& targetId, const QString& traceId) {
    auto* tr = find(traceId);
    for (auto& t : targets_)
        if (q(t.id) == targetId && tr) {
            t.offsetDb = data::fitTargetOffset(t, tr->freq, tr->magnitudeDb);
            emit targetsChanged();
            return t.offsetDb;
        }
    return 0.0;
}
QString TraceController::compliance(const QString& targetId, const QString& traceId) const {
    const data::Trace* tr = nullptr;
    for (const auto& t : traces_)
        if (q(t.id) == traceId) tr = &t;
    for (const auto& t : targets_)
        if (q(t.id) == targetId && tr)
            return QString("%1 % of points inside the tolerance window").arg(100.0 * data::toleranceCompliance(t, tr->freq, tr->magnitudeDb), 0, 'f', 1);
    return "select a target and a trace";
}
QString TraceController::importTarget(const QUrl& file) {
    std::string err;
    auto t = data::importTargetText(localPath(file), &err);
    if (!t) return q(err);
    targets_.push_back(std::move(*t));
    emit targetsChanged();
    return {};
}
QString TraceController::exportTarget(const QString& id, const QUrl& file) {
    for (const auto& t : targets_)
        if (q(t.id) == id) {
            std::string err;
            return data::exportTargetText(t, localPath(file), &err) ? QString() : q(err);
        }
    return "target not found";
}
QString TraceController::targetFromTrace(const QString& traceId, const QString& name) {
    auto* tr = find(traceId);
    if (!tr || tr->freq.empty()) return "trace not found";
    data::TargetCurve t;
    t.id = data::newId();
    t.name = name.isEmpty() ? tr->name + " target" : name.toStdString();
    for (double f = 20.0; f <= 20000.0; f *= std::pow(2.0, 1.0 / 6.0)) {
        auto it = std::lower_bound(tr->freq.begin(), tr->freq.end(), f);
        if (it == tr->freq.end()) break;
        t.points.emplace_back(f, tr->magnitudeDb[static_cast<std::size_t>(it - tr->freq.begin())]);
    }
    t.toleranceUpperDb = t.toleranceLowerDb = 3.0;
    t.visible = true;
    targets_.push_back(std::move(t));
    emit targetsChanged();
    return {};
}
void TraceController::removeTarget(const QString& id) {
    std::erase_if(targets_, [&](const data::TargetCurve& t) { return q(t.id) == id && !t.builtin; });
    emit targetsChanged();
}

// ================================================================================================
// RTA
// ================================================================================================
RtaController::RtaController(AppController* app) : PlotSource(app), app_(app) {}

std::shared_ptr<engine::SpectrumEngine> RtaController::add(const QString& name, const engine::SpectrumConfig& cfg, const QString& color) {
    auto e = app_->engine().addSpectrumEngine(name.toStdString(), cfg);
    engines_.push_back(e);
    colors_[e->id()] = color.isEmpty() ? app_->nextColor().name() : color;
    visible_[e->id()] = true;
    if (selected_ < 0) selected_ = e->id();
    emit enginesChanged();
    return e;
}

void RtaController::clear() {
    for (auto& e : engines_) app_->engine().removeEngine(e->id());
    engines_.clear();
    selected_ = -1;
    emit enginesChanged();
}

QString RtaController::colorOf(int id) const {
    auto it = colors_.find(id);
    return it == colors_.end() ? "#4FC3F7" : it->second;
}
void RtaController::setColorOf(int id, const QString& c) {
    colors_[id] = c;
    emit enginesChanged();
}

int RtaController::addEngine(int channel) {
    engine::SpectrumConfig c;
    c.channel = channel;
    return add(QString("RTA %1").arg(engines_.size() + 1) + " - " + app_->channelLabel(channel), c, {})->id();
}

void RtaController::removeEngine(int id) {
    app_->engine().removeEngine(id);
    std::erase_if(engines_, [id](const auto& e) { return e->id() == id; });
    if (selected_ == id) selected_ = engines_.empty() ? -1 : engines_.front()->id();
    emit enginesChanged();
    emit curvesChanged();
}

void RtaController::setSelected(int id) {
    selected_ = id;
    emit enginesChanged();
}

QVariantList RtaController::engines() const {
    QVariantList r;
    for (const auto& e : engines_) {
        QVariantMap m;
        const auto c = e->config();
        m["id"] = e->id();
        m["name"] = q(e->name());
        m["color"] = colorOf(e->id());
        m["visible"] = visible_.contains(e->id()) ? visible_.at(e->id()) : true;
        m["active"] = e->active();
        m["channel"] = c.channel;
        m["channelName"] = app_->channelLabel(c.channel);
        r << m;
    }
    return r;
}

QVariantMap RtaController::config(int id) const {
    for (const auto& e : engines_)
        if (e->id() == id) return jsonToVariant(data::toJson(e->config())).toMap();
    return {};
}

void RtaController::setConfig(int id, const QVariantMap& cfg) {
    for (auto& e : engines_)
        if (e->id() == id) {
            engine::SpectrumConfig c = e->config();
            data::fromJson(variantToJson(cfg), c);
            e->setConfig(c);
        }
    emit enginesChanged();
}

void RtaController::setEngineName(int id, const QString& name) {
    for (auto& e : engines_)
        if (e->id() == id) e->setName(name.toStdString());
    emit enginesChanged();
}
void RtaController::setEngineVisible(int id, bool v) {
    visible_[id] = v;
    emit enginesChanged();
    emit curvesChanged();
}
void RtaController::setEngineActive(int id, bool v) {
    for (auto& e : engines_)
        if (e->id() == id) e->setActive(v);
    emit enginesChanged();
}
void RtaController::resetAverages(int id) {
    for (auto& e : engines_)
        if (e->id() == id) e->requestReset();
}
void RtaController::clearPeak(int id) {
    for (auto& e : engines_)
        if (e->id() == id) e->clearPeakHold();
}

QString RtaController::capture(int id) {
    for (auto& e : engines_) {
        if (e->id() != id) continue;
        auto r = e->result();
        if (!r) return "no data yet";
        auto t = data::traceFromSpectrum(*r, e->name() + " " + data::nowUtc().substr(11, 8), e->name());
        t.channels = app_->channelLabel(e->config().channel).toStdString();
        t.settings = data::toJson(e->config());
        t.averaging = std::string(dsp::averageModeName(e->config().averaging));
        app_->tracesController()->add(std::move(t));
        return {};
    }
    return "engine not found";
}

QString RtaController::captureAll() {
    QString err;
    for (auto& e : engines_) err += capture(e->id());
    return err;
}

engine::SpectrographBlock RtaController::spectrogramRows(quint64 after, int maxRows) const {
    for (const auto& e : engines_)
        if (e->id() == selected_) return e->spectrograph(after, static_cast<std::size_t>(maxRows));
    return {};
}

void RtaController::tick() {
    bool changed = false;
    for (const auto& e : engines_) {
        const auto s = e->resultSequence();
        if (s != seen_[e->id()]) {
            seen_[e->id()] = s;
            changed = true;
        }
    }
    if (changed) {
        QVariantMap r;
        for (const auto& e : engines_) {
            if (e->id() != selected_) continue;
            if (auto res = e->result()) {
                r["calibrated"] = res->calibrated;
                r["unit"] = res->calibrated ? "dB SPL" : "dBFS";
                r["levelZ"] = res->levelZ;
                r["levelA"] = res->levelA;
                r["levelC"] = res->levelC;
                r["levelWeighted"] = res->levelWeighted;
                r["frames"] = static_cast<int>(res->frames);
                r["fft"] = static_cast<int>(res->fftSize);
                r["resolution"] = res->sampleRate / static_cast<double>(res->fftSize);
                if (res->harmonics.valid) {
                    r["thdPercent"] = res->harmonics.thdPercent();
                    r["thdnPercent"] = res->harmonics.thdnPercent();
                    r["fundamental"] = res->harmonics.fundamentalHz;
                    QVariantList h;
                    for (std::size_t i = 0; i < res->harmonics.harmonicDbRel.size(); ++i) h << res->harmonics.harmonicDbRel[i];
                    r["harmonics"] = h;
                }
            }
        }
        readout_ = r;
        emit readoutChanged();
        emit curvesChanged();
    }
}

QVector<PlotCurve> RtaController::curves(int kind) const {
    QVector<PlotCurve> out;
    for (const auto& e : engines_) {
        if (visible_.contains(e->id()) && !visible_.at(e->id())) continue;
        auto r = e->result();
        if (!r) continue;
        const QColor col(colorOf(e->id()));
        if (!r->bandDb.empty() && kind != PlotView::Spectrum) {
            PlotCurve c;
            c.name = q(e->name());
            c.color = col;
            c.style = PlotCurve::Style::Bars;
            const double half = std::pow(10.0, 0.3 / (2.0 * std::max(1, e->config().bandFraction)));
            for (std::size_t i = 0; i < r->bandDb.size(); ++i) {
                c.points << QPointF(r->bandCenters[i], r->bandDb[i]);
                c.barEdges << QPointF(r->bandCenters[i] / half, r->bandCenters[i] * half);
            }
            out << c;
            continue;
        }
        PlotCurve c;
        c.name = q(e->name());
        c.color = col;
        c.width = 1.4f;
        c.points.reserve(static_cast<int>(r->freq.size()));
        for (std::size_t i = 0; i < r->freq.size(); ++i) c.points << QPointF(r->freq[i], r->lineDb[i]);
        out << c;
        if (!r->peakDb.empty()) {
            PlotCurve p;
            p.name = q(e->name()) + " peak";
            p.color = col.lighter(150);
            p.color.setAlphaF(0.7f);
            p.width = 1.0f;
            for (std::size_t i = 0; i < r->freq.size() && i < r->peakDb.size(); ++i) p.points << QPointF(r->freq[i], r->peakDb[i]);
            out << p;
        }
    }
    out += app_->tracesController()->traceCurves(data::TraceKind::Spectrum, PlotView::Magnitude);
    out += app_->tracesController()->targetCurves();
    return out;
}

// ================================================================================================
// Transfer function
// ================================================================================================
TransferController::TransferController(AppController* app) : PlotSource(app), app_(app) {}

std::shared_ptr<engine::TransferEngine> TransferController::add(const QString& name, const engine::TransferConfig& cfg, const QString& color) {
    auto e = app_->engine().addTransferEngine(name.toStdString(), cfg);
    engines_.push_back(e);
    colors_[e->id()] = color.isEmpty() ? app_->nextColor().name() : color;
    visible_[e->id()] = true;
    if (selected_ < 0) selected_ = e->id();
    emit enginesChanged();
    return e;
}

void TransferController::clear() {
    for (auto& e : averages_) app_->engine().removeEngine(e->id());
    for (auto& e : engines_) app_->engine().removeEngine(e->id());
    averages_.clear();
    engines_.clear();
    selected_ = -1;
    emit enginesChanged();
}

QString TransferController::colorOf(int id) const {
    auto it = colors_.find(id);
    return it == colors_.end() ? "#FF8A65" : it->second;
}

int TransferController::addEngine(int reference, int measurement) {
    engine::TransferConfig c;
    c.reference = reference;
    c.measurement = measurement;
    return add(QString("TF %1 - %2").arg(engines_.size() + 1).arg(app_->channelLabel(measurement)), c, {})->id();
}

int TransferController::addLiveAverage(const QVariantList& ids, const QString& type) {
    engine::LiveAverageConfig cfg;
    for (const auto& v : ids)
        for (auto& e : engines_)
            if (e->id() == v.toInt()) cfg.sources.push_back(e);
    cfg.type = dsp::traceAverageFromName(type.toStdString()).value_or(dsp::TraceAverageType::Polar);
    if (cfg.sources.size() < 2) return -1;
    auto e = app_->engine().addLiveAverageEngine("Live average", cfg);
    averages_.push_back(e);
    colors_[e->id()] = "#FFFFFF";
    visible_[e->id()] = true;
    emit enginesChanged();
    return e->id();
}

void TransferController::removeEngine(int id) {
    app_->engine().removeEngine(id);
    std::erase_if(engines_, [id](const auto& e) { return e->id() == id; });
    std::erase_if(averages_, [id](const auto& e) { return e->id() == id; });
    // live averages referencing a removed engine are rebuilt without it
    for (auto& a : averages_) {
        auto cfg = a->config();
        std::erase_if(cfg.sources, [id](const auto& s) { return s->id() == id; });
        a->setConfig(cfg);
    }
    if (selected_ == id) selected_ = engines_.empty() ? -1 : engines_.front()->id();
    emit enginesChanged();
    emit curvesChanged();
}

void TransferController::setSelected(int id) {
    selected_ = id;
    emit enginesChanged();
}

QVariantList TransferController::engines() const {
    QVariantList r;
    for (const auto& e : engines_) {
        QVariantMap m;
        const auto c = e->config();
        m["id"] = e->id();
        m["name"] = q(e->name());
        m["color"] = colorOf(e->id());
        m["visible"] = visible_.contains(e->id()) ? visible_.at(e->id()) : true;
        m["active"] = e->active();
        m["reference"] = c.reference;
        m["measurement"] = c.measurement;
        m["referenceName"] = app_->channelLabel(c.reference);
        m["measurementName"] = app_->channelLabel(c.measurement);
        m["delayMs"] = c.delayMs;
        m["liveAverage"] = false;
        r << m;
    }
    for (const auto& e : averages_) {
        QVariantMap m;
        m["id"] = e->id();
        m["name"] = q(e->name());
        m["color"] = colorOf(e->id());
        m["visible"] = visible_.contains(e->id()) ? visible_.at(e->id()) : true;
        m["active"] = e->active();
        m["liveAverage"] = true;
        m["referenceName"] = QString("%1 engines").arg(e->config().sources.size());
        m["measurementName"] = q(std::string(dsp::traceAverageName(e->config().type)));
        r << m;
    }
    return r;
}

QVariantMap TransferController::config(int id) const {
    for (const auto& e : engines_)
        if (e->id() == id) return jsonToVariant(data::toJson(e->config())).toMap();
    return {};
}

void TransferController::setConfig(int id, const QVariantMap& cfg) {
    for (auto& e : engines_)
        if (e->id() == id) {
            engine::TransferConfig c = e->config();
            data::fromJson(variantToJson(cfg), c);
            e->setConfig(c);
        }
    emit enginesChanged();
}

void TransferController::setEngineName(int id, const QString& name) {
    for (auto& e : engines_)
        if (e->id() == id) e->setName(name.toStdString());
    emit enginesChanged();
}
void TransferController::setEngineVisible(int id, bool v) {
    visible_[id] = v;
    emit enginesChanged();
    emit curvesChanged();
}
void TransferController::setEngineActive(int id, bool v) {
    for (auto& e : engines_)
        if (e->id() == id) e->setActive(v);
    for (auto& e : averages_)
        if (e->id() == id) e->setActive(v);
    emit enginesChanged();
}
void TransferController::resetAverages(int id) {
    for (auto& e : engines_)
        if (e->id() == id) e->requestReset();
}
void TransferController::findDelay(int id) {
    for (auto& e : engines_)
        if (e->id() == id) e->findDelay();
}
void TransferController::setTracking(int id, bool on) {
    for (auto& e : engines_)
        if (e->id() == id) e->setTracking(on);
}
void TransferController::setDelay(int id, double ms) {
    for (auto& e : engines_)
        if (e->id() == id) e->setDelayMs(ms);
    emit enginesChanged();
}
void TransferController::nudgeDelay(int id, double ms) {
    for (auto& e : engines_)
        if (e->id() == id) e->setDelayMs(e->delayMs() + ms);
    emit enginesChanged();
}

QVariantList TransferController::delayHistory(int id) const {
    QVariantList r;
    for (const auto& e : engines_) {
        if (e->id() != id) continue;
        for (const auto& h : e->delayStatus().history) {
            QVariantMap m;
            m["time"] = h.timeSeconds;
            m["delayMs"] = h.estimate.delaySeconds * 1000.0;
            m["confidence"] = h.estimate.confidence;
            m["inverted"] = h.estimate.inverted;
            r << m;
        }
    }
    return r;
}

QVariantList TransferController::delayComparison() const {
    QVariantList r;
    double ref = 0.0;
    for (const auto& e : engines_)
        if (e->id() == selected_) ref = e->delayMs();
    for (const auto& e : engines_) {
        QVariantMap m;
        m["name"] = q(e->name());
        m["delayMs"] = e->delayMs();
        m["relativeMs"] = e->delayMs() - ref;
        m["distanceM"] = e->delayMs() / 1000.0 * app_->property("speedOfSound").toDouble();
        r << m;
    }
    return r;
}

QString TransferController::capture(int id) {
    auto grab = [&](const std::shared_ptr<const engine::TransferResult>& r, const std::string& name, const std::string& channels,
                    const nlohmann::json& settings) -> QString {
        if (!r) return "no data yet";
        auto t = data::traceFromTransfer(*r, name + " " + data::nowUtc().substr(11, 8), name);
        t.channels = channels;
        t.settings = settings;
        app_->tracesController()->add(std::move(t));
        return {};
    };
    for (auto& e : engines_)
        if (e->id() == id)
            return grab(e->result(), e->name(),
                        ("Ref: " + app_->channelLabel(e->config().reference) + ", Meas: " + app_->channelLabel(e->config().measurement)).toStdString(),
                        data::toJson(e->config()));
    for (auto& e : averages_)
        if (e->id() == id) return grab(e->result(), e->name(), "live average", {});
    return "engine not found";
}

QString TransferController::captureAll() {
    QString err;
    for (auto& e : engines_) err += capture(e->id());
    return err;
}

void TransferController::tick() {
    bool changed = false;
    for (const auto& e : engines_)
        if (const auto s = e->resultSequence(); s != seen_[e->id()]) {
            seen_[e->id()] = s;
            changed = true;
        }
    for (const auto& e : averages_)
        if (const auto s = e->resultSequence(); s != seen_[e->id()]) {
            seen_[e->id()] = s;
            changed = true;
        }
    QVariantMap st;
    for (const auto& e : engines_) {
        if (e->id() != selected_) continue;
        const auto ds = e->delayStatus();
        st["delayMs"] = e->delayMs();
        st["searching"] = ds.searching;
        st["tracking"] = ds.tracking;
        st["stable"] = ds.stable;
        if (ds.last) {
            st["foundMs"] = ds.last->delaySeconds * 1000.0;
            st["confidence"] = ds.last->confidence;
            st["inverted"] = ds.last->inverted;
            st["peakToNoise"] = ds.last->peakToNoiseDb;
        }
        if (auto r = e->result()) {
            st["frames"] = static_cast<int>(r->frames);
            st["referenceDbfs"] = r->referenceDbfs;
            st["measurementDbfs"] = r->measurementDbfs;
            double cs = 0.0;
            int n = 0;
            for (std::size_t i = 0; i < r->freq.size(); ++i)
                if (r->freq[i] >= 100.0 && r->freq[i] <= 10000.0) {
                    cs += r->coherence[i];
                    ++n;
                }
            st["meanCoherence"] = n ? cs / n : 0.0;
        }
    }
    if (st != status_) {
        status_ = st;
        emit statusChanged();
    }
    if (changed) emit curvesChanged();
}

QVector<PlotCurve> TransferController::engineCurves(const engine::TransferResult& r, int kind, const QString& name, const QColor& col) const {
    QVector<PlotCurve> out;
    PlotCurve c;
    c.name = name;
    c.color = col;
    c.width = 1.5f;
    if (kind == PlotView::ImpulseLinear) {
        for (std::size_t i = 0; i < r.ir.size(); ++i) c.points << QPointF(r.irTimeMs[i], r.ir[i]);
        out << c;
        return out;
    }
    const std::size_t n = r.freq.size();
    c.points.reserve(static_cast<int>(n));
    for (std::size_t i = 0; i < n; ++i) {
        const bool blank = coherenceBlank_ > 0.0 && r.coherence[i] < coherenceBlank_;
        double y;
        switch (kind) {
            case PlotView::Phase: y = r.phaseDeg[i]; break;
            case PlotView::Coherence: y = r.coherence[i] * 100.0; break;
            case PlotView::GroupDelay: y = r.groupDelayMs[i]; break;
            default: y = r.magnitudeDb[i]; break;
        }
        if (blank && kind != PlotView::Coherence) y = kNaN;
        if (kind == PlotView::Phase && i > 0 && !std::isnan(y) && std::abs(y - r.phaseDeg[i - 1]) > 180.0) c.points << QPointF(r.freq[i], kNaN);
        c.points << QPointF(r.freq[i], y);
    }
    out << c;
    return out;
}

QVector<PlotCurve> TransferController::curves(int kind) const {
    QVector<PlotCurve> out;
    auto addEngine = [&](int id, const std::string& name, const std::shared_ptr<const engine::TransferResult>& r) {
        if (!r || (visible_.contains(id) && !visible_.at(id))) return;
        out += engineCurves(*r, kind, q(name), QColor(colorOf(id)));
    };
    for (const auto& e : engines_) addEngine(e->id(), e->name(), e->result());
    for (const auto& e : averages_) addEngine(e->id(), e->name(), e->result());
    if (kind != PlotView::ImpulseLinear) out += app_->tracesController()->traceCurves(data::TraceKind::Transfer, kind);
    if (kind == PlotView::Magnitude) out += app_->tracesController()->targetCurves();
    return out;
}

}  // namespace aether::app
