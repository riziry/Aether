// SPDX-License-Identifier: GPL-3.0-or-later
#include "controllers.hpp"

#include "aether/data/json_io.hpp"
#include "aether/dsp/align.hpp"
#include "aether/dsp/assist.hpp"
#include "aether/dsp/transfer.hpp"

#include <QDateTime>
#include <QSettings>
#include <QUrl>

#include <cmath>
#include <limits>

namespace aether::app {

namespace {
QString q(const std::string& s) { return QString::fromStdString(s); }
std::string localPath(const QUrl& u) { return (u.isLocalFile() ? u.toLocalFile() : u.toString()).toStdString(); }
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
// Capture names carry the local wall-clock time the user sees (stored timestamps stay UTC).
std::string localClock() { return QDateTime::currentDateTime().toString("HH:mm:ss").toStdString(); }
QColor dimmed(QColor c) {
    c.setAlphaF(0.4f);
    return c;
}
}  // namespace

double meanCoherence(const engine::TransferResult& r, double lo, double hi) {
    double s = 0.0;
    int n = 0;
    for (std::size_t i = 0; i < r.freq.size() && i < r.coherence.size(); ++i)
        if (r.freq[i] >= lo && r.freq[i] <= hi) {
            s += r.coherence[i];
            ++n;
        }
    return n ? s / n : 0.0;
}

QVariantMap makeAlert(int engineId, const QString& level, const QString& text) {
    QVariantMap m;
    m["engine"] = engineId;
    m["level"] = level;
    m["text"] = text;
    return m;
}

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
        m["delayMs"] = t.delayMs;
        m["alignDelayMs"] = t.alignDelayMs;
        m["alignGainDb"] = t.alignGainDb;
        m["alignInvert"] = t.alignInvert;
        r << m;
    }
    return r;
}

// --- alignment (field audit R2-D1) ------------------------------------------------------------------------
namespace {
constexpr const char* kDifferenceSource = "difference (A/B)";  // Trace::source of a difference trace

dsp::SourceResponse sourceOf(const data::Trace& t) {
    return {t.freq, t.magnitudeDb, t.phaseDeg, t.delayMs, t.alignDelayMs, t.alignGainDb, t.alignInvert};
}

// Writes a complex response (absolute time base) into a trace, re-compensated by `delayMs` so it overlays
// traces captured with that compensation.
void fillFromComplex(data::Trace& t, const std::vector<double>& grid, const std::vector<dsp::Complex>& h, double delayMs) {
    t.freq.clear();
    t.magnitudeDb.clear();
    t.phaseDeg.clear();
    for (std::size_t i = 0; i < grid.size(); ++i) {
        if (std::abs(h[i]) == 0.0) continue;
        const auto v = h[i] * std::polar(1.0, dsp::kTwoPi * grid[i] * delayMs * 1e-3);
        t.freq.push_back(grid[i]);
        t.magnitudeDb.push_back(static_cast<float>(dsp::amplitudeToDb(std::abs(v))));
        t.phaseDeg.push_back(static_cast<float>(dsp::radToDeg(std::arg(v))));
    }
    std::vector<dsp::Complex> hc(t.freq.size());
    for (std::size_t i = 0; i < hc.size(); ++i) hc[i] = std::polar(dsp::dbToAmplitude(t.magnitudeDb[i]), dsp::degToRad(t.phaseDeg[i]));
    const auto gd = dsp::groupDelay(t.freq, hc);
    t.groupDelayMs.assign(gd.size(), 0.0f);
    for (std::size_t i = 0; i < gd.size(); ++i) t.groupDelayMs[i] = static_cast<float>(gd[i] * 1000.0);
}
}  // namespace

void TraceController::setAlignment(const QString& id, double delayMs, double gainDb, bool invert) {
    if (auto* t = find(id)) {
        t->alignDelayMs = delayMs;
        t->alignGainDb = gainDb;
        t->alignInvert = invert;
        emit tracesChanged();
        app_->tfController()->refreshCurves();
    }
}

QVariantMap TraceController::align(const QString& idA, const QString& idB, double fLo, double fHi, double maxDelayMs, bool allowInvert) {
    QVariantMap m;
    const auto* a = find(idA);
    const auto* b = find(idB);
    if (!a || !b || a == b || a->kind != data::TraceKind::Transfer || b->kind != data::TraceKind::Transfer) {
        m["ok"] = false;
        m["text"] = "Choose two different transfer-function traces.";
        return m;
    }
    // Alignment is searched for B with its offsets cleared, A as it is drawn (including its offsets).
    data::Trace bClear = *b;
    bClear.alignDelayMs = 0.0;
    bClear.alignInvert = false;
    const auto& grid = a->freq;
    const auto ra = dsp::responseOnGrid(sourceOf(*a), grid);
    const auto rb = dsp::responseOnGrid(sourceOf(bClear), grid);
    const auto r = dsp::findAlignment(grid, ra, rb, fLo, fHi, maxDelayMs, allowInvert);
    m["ok"] = r.valid;
    if (!r.valid) {
        m["text"] = q(r.message);
        return m;
    }
    m["delayMs"] = r.delayMs;
    m["invert"] = r.invert;
    m["efficiency"] = r.efficiencyPercent;
    m["gainDb"] = r.gainOverLouderDb;
    m["alternativeMs"] = r.alternativeDelayMs;
    m["alternativeInvert"] = r.alternativeInvert;
    m["alternativeEfficiency"] = r.alternativeEfficiencyPercent;
    m["phaseDiff"] = r.phaseDifferenceDeg;
    const QString nameA = q(a->name), nameB = q(b->name);
    QString how = r.delayMs >= 0.0 ? QString("Delay %1 by %2 ms").arg(nameB).arg(r.delayMs, 0, 'f', 2)
                                   : QString("Delay %1 by %2 ms (or take %2 ms off %3)").arg(nameA).arg(-r.delayMs, 0, 'f', 2).arg(nameB);
    if (r.invert) how += QString(" and invert the polarity of %1").arg(nameB);
    m["text"] = QString("%1. Sum %2 % of an ideal in-phase sum over %3-%4 Hz (%5 dB over the louder source alone). "
                        "Next-best solution: %6 ms%7 (%8 %). %9")
                    .arg(how)
                    .arg(r.efficiencyPercent, 0, 'f', 0)
                    .arg(fLo, 0, 'f', 0)
                    .arg(fHi, 0, 'f', 0)
                    .arg(r.gainOverLouderDb, 0, 'f', 1)
                    .arg(r.alternativeDelayMs, 0, 'f', 2)
                    .arg(r.alternativeInvert ? ", inverted" : "")
                    .arg(r.alternativeEfficiencyPercent, 0, 'f', 0)
                    .arg(a->delayMs != b->delayMs
                             ? QString("Captures used different delay compensation (%1 / %2 ms); compared on the common time base.")
                                   .arg(a->delayMs, 0, 'f', 3)
                                   .arg(b->delayMs, 0, 'f', 3)
                             : QString());
    return m;
}

QString TraceController::combine(const QString& idA, const QString& idB, bool difference) {
    const auto* a = find(idA);
    const auto* b = find(idB);
    if (!a || !b || a == b || a->kind != data::TraceKind::Transfer || b->kind != data::TraceKind::Transfer)
        return "Choose two different transfer-function traces.";
    const auto& grid = a->freq;
    const auto ra = dsp::responseOnGrid(sourceOf(*a), grid);
    const auto rb = dsp::responseOnGrid(sourceOf(*b), grid);
    data::Trace t;
    t.id = data::newId();
    t.kind = data::TraceKind::Transfer;
    t.createdUtc = data::nowUtc();
    t.sampleRate = a->sampleRate;
    t.delayMs = a->delayMs;
    t.color = difference ? "#FFD54F" : "#FFFFFF";
    std::vector<dsp::Complex> h(grid.size());
    std::vector<float> cohAll(grid.size(), 0.0f);
    auto cohAt = [](const data::Trace& s, double f) {
        if (s.coherence.size() != s.freq.size() || s.freq.empty()) return 1.0;
        auto it = std::lower_bound(s.freq.begin(), s.freq.end(), f);
        const auto k = static_cast<std::size_t>(std::min<std::ptrdiff_t>(it - s.freq.begin(), static_cast<std::ptrdiff_t>(s.freq.size()) - 1));
        return static_cast<double>(s.coherence[k]);
    };
    for (std::size_t i = 0; i < grid.size(); ++i) {
        if (std::abs(ra[i]) == 0.0 || std::abs(rb[i]) == 0.0) continue;
        // sum: the acoustic summation of both sources; difference: A relative to B (level and phase difference)
        h[i] = difference ? ra[i] / rb[i] : ra[i] + rb[i];
        cohAll[i] = static_cast<float>(dsp::combinedCoherence(ra[i], rb[i], cohAt(*a, grid[i]), cohAt(*b, grid[i]), difference));
    }
    fillFromComplex(t, grid, h, difference ? 0.0 : a->delayMs);
    if (difference) t.delayMs = 0.0;
    t.coherence.clear();
    for (std::size_t i = 0; i < grid.size(); ++i)
        if (std::abs(h[i]) != 0.0) t.coherence.push_back(cohAll[i]);
    auto off = [](const data::Trace& s) {
        QString o;
        if (s.alignDelayMs != 0.0) o += QString(" %1%2 ms").arg(s.alignDelayMs > 0 ? "+" : "").arg(s.alignDelayMs, 0, 'f', 2);
        if (s.alignGainDb != 0.0) o += QString(" %1%2 dB").arg(s.alignGainDb > 0 ? "+" : "").arg(s.alignGainDb, 0, 'f', 1);
        if (s.alignInvert) o += " inv";
        return o;
    };
    t.name = (difference ? "Δ " : "Σ ") + a->name + off(*a).toStdString() + (difference ? " / " : " + ") + b->name + off(*b).toStdString();
    t.source = difference ? kDifferenceSource : "predicted sum";
    t.notes = difference ? "Level and phase of A relative to B on the common time base, offsets applied."
                         : "Predicted acoustic sum of A and B on the common time base, offsets applied. Verify by measuring both together.";
    add(std::move(t));
    return {};
}

QVariantMap TraceController::suggestEq(const QString& traceId, const QString& targetId, int maxBands, double maxBoostDb) {
    QVariantMap m;
    m["ok"] = false;
    const auto* t = find(traceId);
    const data::TargetCurve* target = nullptr;
    for (const auto& c : targets_)
        if (q(c.id) == targetId) target = &c;
    if (!t || t->kind != data::TraceKind::Transfer || t->freq.size() < 8 || t->magnitudeDb.size() != t->freq.size()) {
        m["text"] = "Choose a transfer-function trace.";
        return m;
    }
    if (!target || target->points.empty()) {
        m["text"] = "Choose a target curve.";
        return m;
    }
    // Deviation from the target, 1/6-octave smoothed (EQ follows the trend, not every comb-filter ripple), with
    // the target first moved to the trace's level: EQ shapes the response, the level is set elsewhere.
    const std::size_t n = t->freq.size();
    std::vector<double> pre(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) pre[i + 1] = pre[i] + t->magnitudeDb[i];
    const double half = std::pow(2.0, 1.0 / 12.0);
    const double offset = data::fitTargetOffset(*target, t->freq, t->magnitudeDb);
    std::vector<double> dev(n);
    for (std::size_t i = 0, lo = 0, hi = 0; i < n; ++i) {
        while (lo < i && t->freq[lo] < t->freq[i] / half) ++lo;
        while (hi < n && t->freq[hi] <= t->freq[i] * half) ++hi;
        dev[i] = (pre[hi] - pre[lo]) / static_cast<double>(hi - lo) - (target->at(t->freq[i]) + offset);
    }
    dsp::EqOptions o;
    o.maxBands = std::clamp(maxBands, 1, 16);
    o.maxBoostDb = std::clamp(maxBoostDb, 0.0, 6.0);
    o.fLo = std::max(60.0, t->freq.front());
    o.fHi = std::min(16000.0, t->freq.back());
    const auto s = dsp::suggestEq(t->freq, dev, o);
    // The predicted result: magnitude plus the bands' response, phase plus their (minimum) phase.
    data::Trace p = *t;
    p.id = data::newId();
    p.name = t->name + " + suggested EQ";
    p.color = "#81C784";
    p.createdUtc = data::nowUtc();
    p.source = "predicted EQ";
    for (std::size_t i = 0; i < n; ++i) {
        double ph = 0.0;
        for (const auto& b : s.bands) {
            const double a = std::pow(10.0, b.gainDb / 40.0), x = t->freq[i] / b.frequencyHz;
            const dsp::Complex h = dsp::Complex(1.0 - x * x, x * a / b.q) / dsp::Complex(1.0 - x * x, x / (a * b.q));
            ph += std::arg(h);
        }
        p.magnitudeDb[i] = static_cast<float>(p.magnitudeDb[i] + s.correctionDb[i]);
        if (i < p.phaseDeg.size()) p.phaseDeg[i] = static_cast<float>(dsp::radToDeg(dsp::wrapPhase(dsp::degToRad(p.phaseDeg[i]) + ph)));
    }
    QVariantList bands;
    QString list;
    for (const auto& b : s.bands) {
        bands << QVariantMap{{"frequency", b.frequencyHz}, {"gain", b.gainDb}, {"q", b.q}};
        list += QString("%1 Hz %2%3 dB Q %4\n")
                    .arg(b.frequencyHz >= 1000.0 ? QString::number(b.frequencyHz, 'f', 0) : QString::number(b.frequencyHz, 'f', 1))
                    .arg(b.gainDb > 0 ? "+" : "")
                    .arg(b.gainDb, 0, 'f', 1)
                    .arg(b.q, 0, 'f', 2);
    }
    QStringList skipped;
    for (double f : s.skippedDipsHz) skipped << QString("%1 Hz").arg(f, 0, 'f', 0);
    p.notes = QString("Predicted with %1 suggested EQ band(s) against \"%2\". Not a measurement: apply the EQ, then measure again.\n%3")
                  .arg(s.bands.size())
                  .arg(q(target->name))
                  .arg(list)
                  .toStdString();
    add(std::move(p));
    m["ok"] = true;
    m["bands"] = bands;
    m["rmsBefore"] = s.rmsBeforeDb;
    m["rmsAfter"] = s.rmsAfterDb;
    m["text"] = QString("%1 band(s), deviation %2 → %3 dB rms (%4 Hz–%5 kHz, target aligned by %6 dB).\n%7%8")
                    .arg(s.bands.size())
                    .arg(s.rmsBeforeDb, 0, 'f', 1)
                    .arg(s.rmsAfterDb, 0, 'f', 1)
                    .arg(o.fLo, 0, 'f', 0)
                    .arg(o.fHi / 1000.0, 0, 'f', 0)
                    .arg(offset, 0, 'f', 1)
                    .arg(list)
                    .arg(skipped.isEmpty() ? QString()
                                           : QString("Left alone (narrow dips, likely cancellation; move the mic or fix the cause): %1").arg(skipped.join(", ")));
    return m;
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

// A source's phase means nothing where it has no energy: it is hidden 40 dB below the trace's own peak. In
// the unwrapped view, points with coherence below 30 % are left out as well: unwrapping through noise adds
// random whole turns to the rest of the curve (see dsp::unwrapForDisplay).
constexpr float kPhaseHideDb = 40.0f;
constexpr float kUnwrapMinCoherence = 0.3f;

// levelRule: hide 40 dB below the peak; useCoherence: hide below minCoherence (where coherence is known).
static std::vector<bool> phaseShown(std::span<const float> magnitudeDb, std::span<const float> coherence, bool useCoherence, float minCoherence,
                                    bool levelRule = true) {
    float peakDb = -1e9f;
    for (float m : magnitudeDb) peakDb = std::max(peakDb, m);
    std::vector<bool> shown(magnitudeDb.size());
    for (std::size_t i = 0; i < shown.size(); ++i)
        shown[i] = (!levelRule || magnitudeDb[i] >= peakDb - kPhaseHideDb) &&
                   (!useCoherence || coherence.size() != shown.size() || coherence[i] >= minCoherence);
    return shown;
}

// Where a trace's phase (and group delay) is drawn. A difference trace (A/B) is a ratio, not a source: its level
// says nothing about where it is valid (it peaks where B has no output), so it is drawn where its coherence,
// derived from both inputs, is at least 30 % - where both sources have signal.
static bool isRatio(const data::Trace& t) { return t.source == kDifferenceSource; }

static std::vector<bool> tracePhaseShown(const data::Trace& t, bool unwrapped) {
    const bool ratio = isRatio(t);
    return phaseShown(t.magnitudeDb, t.coherence, unwrapped || ratio, kUnwrapMinCoherence, !ratio);
}

// A difference trace has no capture time base (the delays cancel in A/B), so it never serves as the time base
// and is never moved onto one.
const data::Trace* TraceController::timeBaseTrace() const {
    for (const auto& t : traces_)
        if (t.visible && t.kind == data::TraceKind::Transfer && !isRatio(t)) return &t;
    return nullptr;
}

void TraceController::setCommonTimeBase(bool on) {
    commonTimeBase_ = on;
    emit tracesChanged();
    app_->tfController()->refreshCurves();
}

QString TraceController::timeBaseNote() const {
    const auto* ref = timeBaseTrace();
    if (!ref) return {};
    bool differ = false;
    for (const auto& t : traces_)
        if (t.visible && t.kind == data::TraceKind::Transfer && !isRatio(t) && t.delayMs != ref->delayMs) differ = true;
    if (!differ) return {};
    return commonTimeBase_ ? QString("Phase shown on the time base of \"%1\" (%2 ms); the traces were captured with different delays.")
                                 .arg(q(ref->name))
                                 .arg(ref->delayMs, 0, 'f', 3)
                           : QString("Traces captured with different delays are drawn as captured: their phases are not comparable.");
}

std::vector<double> TraceController::drawnValues(const data::Trace& t, int plotKind) const {
    const std::vector<float>* ys = nullptr;
    switch (plotKind) {
        case PlotView::Magnitude:
        case PlotView::Spectrum: ys = &t.magnitudeDb; break;
        case PlotView::Phase: ys = &t.phaseDeg; break;
        case PlotView::Coherence: ys = &t.coherence; break;
        case PlotView::GroupDelay: ys = &t.groupDelayMs; break;
        default: break;
    }
    if (!ys || ys->size() != t.freq.size() || t.magnitudeDb.size() != t.freq.size()) return {};
    const auto* base = t.kind == data::TraceKind::Transfer && commonTimeBase_ && !isRatio(t) ? timeBaseTrace() : nullptr;
    const bool offset = t.kind == data::TraceKind::Transfer && (t.alignDelayMs != 0.0 || t.alignGainDb != 0.0 || t.alignInvert);
    // Extra delay drawn into phase and group delay: alignment offset plus, on a common time base, the
    // difference between this trace's capture delay and the base trace's.
    const double extraMs = t.kind == data::TraceKind::Transfer ? t.alignDelayMs + (base ? t.delayMs - base->delayMs : 0.0) : 0.0;
    std::vector<double> y(t.freq.size());
    for (std::size_t i = 0; i < t.freq.size(); ++i) {
        double v = (*ys)[i];
        if (offset && plotKind == PlotView::Magnitude) v += t.alignGainDb;
        if (plotKind == PlotView::GroupDelay) v += extraMs;
        if (plotKind == PlotView::Phase && (extraMs != 0.0 || t.alignInvert))
            v = dsp::radToDeg(dsp::wrapPhase(dsp::degToRad(v) - dsp::kTwoPi * t.freq[i] * extraMs * 1e-3 + (t.alignInvert ? dsp::kPi : 0.0)));
        if (plotKind == PlotView::Coherence) v *= 100.0;
        y[i] = v;
    }
    return y;
}

dsp::PhaseCurve TraceController::phaseReference() const {
    dsp::PhaseCurve ref;
    const auto* t = timeBaseTrace();
    if (!t) return ref;
    const auto y = drawnValues(*t, PlotView::Phase);
    if (y.empty()) return ref;
    ref.freq = t->freq;
    ref.deg = dsp::unwrapForDisplay(t->freq, y, tracePhaseShown(*t, true));
    return ref;
}

QVector<PlotCurve> TraceController::traceCurves(data::TraceKind kind, int plotKind) const {
    QVector<PlotCurve> r;
    // Unwrapped view: the time-base trace is anchored at 1 kHz, the others are matched to it by whole turns.
    const bool unwrapped = kind == data::TraceKind::Transfer && plotKind == PlotView::Phase && unwrapPhase;
    const data::Trace* refTrace = unwrapped ? timeBaseTrace() : nullptr;
    const dsp::PhaseCurve ref = refTrace ? phaseReference() : dsp::PhaseCurve{};
    for (const auto& t : traces_) {
        if (!t.visible || t.kind != kind) continue;
        auto y = drawnValues(t, plotKind);
        if (y.empty()) continue;
        PlotCurve c;
        const bool offset = t.kind == data::TraceKind::Transfer && (t.alignDelayMs != 0.0 || t.alignGainDb != 0.0 || t.alignInvert);
        c.name = q(t.name) + (offset ? QString(" (offset)") : QString());
        c.color = QColor(q(t.color));
        c.width = 1.3f;
        c.dashed = false;
        const bool hideWeak = t.kind == data::TraceKind::Transfer && (plotKind == PlotView::Phase || plotKind == PlotView::GroupDelay);
        std::vector<bool> shown;
        if (hideWeak) shown = tracePhaseShown(t, unwrapped);
        // A difference trace is a relative phase: anchored on its own (within ±180° where shown), not matched to a source.
        if (unwrapped)
            y = &t == refTrace && ref.deg.size() == y.size() ? ref.deg
                                                             : dsp::unwrapForDisplay(t.freq, y, shown, 1000.0, refTrace && !isRatio(t) ? &ref : nullptr);
        c.points.reserve(static_cast<int>(t.freq.size()));
        for (std::size_t i = 0; i < t.freq.size(); ++i) {
            if (hideWeak && !shown[i]) {
                c.points << QPointF(t.freq[i], kNaN);
                continue;
            }
            if (plotKind == PlotView::Phase && !unwrapped && i > 0 && std::abs(y[i] - y[i - 1]) > 180.0) c.points << QPointF(t.freq[i], kNaN);
            c.points << QPointF(t.freq[i], y[i]);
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
        m["state"] = stateOf(*e);
        r << m;
    }
    return r;
}

void RtaController::setRingOut(bool on) {
    ringOut_ = on;
    ringSince_.clear();
    emit readoutChanged();
}

void RtaController::setRingThresholdDb(double db) {
    ringThresholdDb_ = std::clamp(db, 3.0, 40.0);
    emit readoutChanged();
}

QString RtaController::stateOf(const engine::SpectrumEngine& e) const { return !e.active() ? "paused" : isStale(e) ? "no data" : ""; }

bool RtaController::isStale(const engine::SpectrumEngine& e) const {
    if (!e.active()) return false;
    auto it = seen_.find(e.id());
    const bool silent = it == seen_.end() || it->second.stale();
    const auto ch = app_->engine().channel(e.config().channel);
    return silent || (ch && !ch->connected);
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
        auto t = data::traceFromSpectrum(*r, e->name() + " " + localClock(), e->name());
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
        if (s != seen_[e->id()].seq) {
            seen_[e->id()].update(s);
            changed = true;
        }
    }
    // Signal integrity: a running analyser without new spectra is showing frozen data.
    QVariantList alerts;
    for (const auto& e : engines_) {
        if (!isStale(*e)) continue;
        const auto ch = app_->engine().channel(e->config().channel);
        const QString why = ch && !ch->connected ? QString("its input device is disconnected (reconnecting)") : QString("no audio is arriving");
        alerts << makeAlert(e->id(), "alarm",
                            QString("NO DATA — %1: %2; the trace is frozen (%3 s old)").arg(q(e->name()), why).arg(seen_[e->id()].age(), 0, 'f', 0));
    }
    // The engine list shows each engine's state. Refresh it whenever a state changes, not only with the banners:
    // an engine created before the first tick (start-up, restore) would otherwise keep its initial "no data".
    QStringList states;
    for (const auto& e : engines_) states << stateOf(*e);
    if (alerts != alerts_ || states != engineStates_) {
        alerts_ = alerts;
        engineStates_ = states;
        emit alertsChanged();
        emit enginesChanged();
        changed = true;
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
                // The window length is the RTA's inherent time smear: a change takes this long to show fully.
                r["windowMs"] = 1000.0 * static_cast<double>(res->fftSize) / res->sampleRate;
                if (ringOut_ && !res->lineDb.empty()) {
                    // Ring-out: narrow peaks standing out from their surroundings, with how long each has been
                    // there (feedback is a peak that stays and grows, not one that comes and goes with the music).
                    const auto peaks = dsp::findRingingPeaks(res->freq, res->lineDb, ringThresholdDb_, 8);
                    const auto now = std::chrono::steady_clock::now();
                    std::map<long, std::chrono::steady_clock::time_point> still;
                    QVariantList list;
                    for (const auto& pk : peaks) {
                        const long bucket = std::lround(24.0 * std::log2(pk.frequencyHz / 1000.0));  // 1/24 octave
                        auto since = now;
                        for (long b = bucket - 1; b <= bucket + 1; ++b)
                            if (auto it = ringSince_.find(b); it != ringSince_.end()) since = std::min(since, it->second);
                        still[bucket] = since;
                        list << QVariantMap{{"frequency", pk.frequencyHz},
                                            {"note", q(pk.note)},
                                            {"prominence", pk.prominenceDb},
                                            {"level", pk.levelDb},
                                            {"seconds", std::chrono::duration<double>(now - since).count()}};
                    }
                    ringSince_ = std::move(still);
                    r["ringing"] = list;
                }
                if (res->harmonics.valid) {
                    r["thdPercent"] = res->harmonics.thdPercent();
                    r["thdnPercent"] = res->harmonics.thdnPercent();
                    r["fundamental"] = res->harmonics.fundamentalHz;
                    // Tone level from the power of the fundamental's whole main lobe: unlike a spectral line it
                    // does not depend on where the tone falls between bins (Hann: up to 1.4 dB low half a bin off).
                    r["toneLevel"] = dsp::meanSquareToDbfs(res->harmonics.fundamentalPower) + res->offsetDb;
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

// A narrowband spectrum as plot points, at most about 2 x 2000. Long FFTs have up to 65 536 bins, far more than
// the plot has pixels, and the curves are rebuilt up to 25 times a second. Per log-spaced column the lowest and
// highest bin are kept, in frequency order, so peaks and notches survive.
static void addReduced(PlotCurve& c, const std::vector<double>& f, const std::vector<float>& db) {
    constexpr int kColumns = 2000;
    const std::size_t n = std::min(f.size(), db.size());
    c.points.reserve(static_cast<int>(std::min<std::size_t>(n, 2 * kColumns + 2)));
    if (n <= 2 * static_cast<std::size_t>(kColumns)) {
        for (std::size_t i = 0; i < n; ++i) c.points << QPointF(f[i], db[i]);
        return;
    }
    const double lo = std::max(f.front(), 1e-3);
    const double step = std::log(std::max(f[n - 1], lo * 1.001) / lo) / kColumns;
    std::size_t i = 0;
    for (int col = 1; i < n; ++col) {
        const double edge = col >= kColumns ? std::numeric_limits<double>::infinity() : lo * std::exp(step * col);
        std::size_t j = i, iMin = i, iMax = i;
        while (j < n && (j == i || f[j] < edge)) {
            if (db[j] < db[iMin]) iMin = j;
            if (db[j] > db[iMax]) iMax = j;
            ++j;
        }
        const std::size_t a = std::min(iMin, iMax), b = std::max(iMin, iMax);
        c.points << QPointF(f[a], db[a]);
        if (b != a) c.points << QPointF(f[b], db[b]);
        i = j;
    }
}

QVector<PlotCurve> RtaController::curves(int kind) const {
    QVector<PlotCurve> out;
    for (const auto& e : engines_) {
        if (visible_.contains(e->id()) && !visible_.at(e->id())) continue;
        auto r = e->result();
        if (!r) continue;
        const bool stale = isStale(*e);
        const QColor col = stale ? dimmed(QColor(colorOf(e->id()))) : QColor(colorOf(e->id()));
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
        c.dashed = stale;
        addReduced(c, r->freq, r->lineDb);
        out << c;
        if (!r->peakDb.empty()) {
            PlotCurve p;
            p.name = q(e->name()) + " peak";
            p.color = col.lighter(150);
            p.color.setAlphaF(0.7f);
            p.width = 1.0f;
            addReduced(p, r->freq, r->peakDb);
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
        const auto res = e->result();
        m["state"] = signalState(e->id(), e->active(), res.get());
        m["crossClock"] = res && res->crossClock;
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
        const auto res = e->result();
        m["state"] = signalState(e->id(), e->active(), res.get());
        r << m;
    }
    return r;
}

QString TransferController::signalState(int id, bool active, const engine::TransferResult* r) const {
    if (!active) return "paused";
    auto it = seen_.find(id);
    if (!r || r->stale || it == seen_.end() || it->second.stale()) return "no data";
    if (r->freq.empty()) return "waiting for signal";  // audio arrives but nothing has passed the signal gate yet
    if (r->referenceLost) return "reference lost";
    if (r->measurementLost) return "measurement lost";
    return {};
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
        if (!r || r->freq.empty()) return "no data yet";
        auto t = data::traceFromTransfer(*r, name + " " + localClock(), name);
        t.channels = channels;
        t.settings = settings;
        // Quality check at capture time (field audit AUD-20): a capture is a decision record, so say when it is weak.
        QString warning;
        const double coh = meanCoherence(*r, 100.0, 10000.0);
        if (r->referenceLost || r->measurementLost || r->stale)
            warning = "Captured, but the measurement was not live (input lost) — this is the last valid data.";
        else if (coh < kLowCoherence)
            warning = QString("Captured, but coherence is low (%1 %, 100 Hz-10 kHz): check the delay (F), noise and level.").arg(coh * 100.0, 0, 'f', 0);
        if (!warning.isEmpty()) t.notes = (t.notes.empty() ? "" : t.notes + "\n") + warning.toStdString();
        app_->tracesController()->add(std::move(t));
        return warning;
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
        if (const auto s = e->resultSequence(); s != seen_[e->id()].seq) {
            seen_[e->id()].update(s);
            changed = true;
        }
    for (const auto& e : averages_)
        if (const auto s = e->resultSequence(); s != seen_[e->id()].seq) {
            seen_[e->id()].update(s);
            changed = true;
        }
    // Signal integrity banners: never let a frozen trace look live.
    QVariantList alerts;
    const auto now = std::chrono::steady_clock::now();
    auto alertFor = [&](int id, const std::string& name, bool active, const engine::TransferResult* r) {
        const QString state = signalState(id, active, r);
        if (state == "paused") {
            lowCoherenceSince_.erase(id);
            return;
        }
        if (state.isEmpty()) {
            // Live but weak (field audit AUD-20): coherence below 60 % for 3 s means the trace is not trustworthy;
            // the most common cause in the field is an uncompensated delay.
            const double coh = r ? meanCoherence(*r, 100.0, 10000.0) : 1.0;
            if (coh >= kLowCoherence) {
                lowCoherenceSince_.erase(id);
                return;
            }
            const auto since = lowCoherenceSince_.try_emplace(id, now).first->second;
            if (now - since < std::chrono::seconds(3)) return;
            // The commonest cause is a delay that does not match: say so when the finder disagrees with it.
            QString hint = "Find the delay (F), check noise, level and reverberation";
            for (const auto& e : engines_)
                if (e->id() == id)
                    if (const auto ds = e->delayStatus(); ds.last && ds.last->valid && std::abs(ds.last->delaySeconds * 1000.0 - e->delayMs()) > 0.5)
                        hint = QString("The delay finder last found %1 ms but %2 ms is applied: press F to find the delay again")
                                   .arg(ds.last->delaySeconds * 1000.0, 0, 'f', 3)
                                   .arg(e->delayMs(), 0, 'f', 3);
            alerts << makeAlert(id, "warn",
                                QString("LOW COHERENCE — %1: mean %2 % (100 Hz-10 kHz). %3 before trusting or capturing this trace.")
                                    .arg(q(name))
                                    .arg(coh * 100.0, 0, 'f', 0)
                                    .arg(hint));
            return;
        }
        const double age = r && r->lastFrameSeconds >= 0.0 ? r->publishedSeconds - r->lastFrameSeconds : seen_[id].age();
        QString text;
        if (state == "waiting for signal") {
            const QString which = r && r->referenceLost && r->measurementLost ? QString("reference and measurement are")
                                  : r && r->referenceLost                    ? QString("the reference is")
                                                                             : QString("the measurement is");
            alerts << makeAlert(id, "warn", QString("WAITING FOR SIGNAL — %1: %2 below the signal gate. Is the generator on and routed?").arg(q(name), which));
            return;
        }
        if (state == "no data")
            text = QString("NO DATA — %1: no audio is arriving (device lost or stalled); the trace is frozen").arg(q(name));
        else if (state == "reference lost")
            text = QString("REFERENCE LOST — %1: the reference input is silent; averaging is paused and the trace shows the last valid data (%2 s old)")
                       .arg(q(name))
                       .arg(age, 0, 'f', 0);
        else
            text = QString("MEASUREMENT LOST — %1: the measurement input is silent; averaging is paused and the trace shows the last valid data (%2 s old)")
                       .arg(q(name))
                       .arg(age, 0, 'f', 0);
        alerts << makeAlert(id, "alarm", text);
    };
    for (const auto& e : engines_) alertFor(e->id(), e->name(), e->active(), e->result().get());
    for (const auto& e : averages_) alertFor(e->id(), e->name(), e->active(), e->result().get());
    // Refresh the engine list whenever an engine's state changes (see RtaController::tick).
    QStringList states;
    for (const auto& e : engines_) states << signalState(e->id(), e->active(), e->result().get());
    for (const auto& e : averages_) states << signalState(e->id(), e->active(), e->result().get());
    if (alerts != alerts_ || states != engineStates_) {
        alerts_ = alerts;
        engineStates_ = states;
        emit alertsChanged();
        emit enginesChanged();
        changed = true;
    }
    QVariantMap st;
    for (const auto& e : engines_) {
        if (e->id() != selected_) continue;
        const auto ds = e->delayStatus();
        const auto cfg = e->config();
        st["delayMs"] = e->delayMs();
        st["searching"] = ds.searching;
        st["tracking"] = ds.tracking;
        st["stable"] = ds.stable;
        st["finderLowHz"] = cfg.delayFinderLowHz;
        st["finderHighHz"] = cfg.delayFinderHighHz;
        st["finderRangeMs"] = cfg.delaySearchMs;
        st["signalGateDbfs"] = cfg.signalGateDbfs;
        if (ds.last) {
            st["foundMs"] = ds.last->delaySeconds * 1000.0;
            st["confidence"] = ds.last->confidence;
            st["inverted"] = ds.last->inverted;
            st["peakToNoise"] = ds.last->peakToNoiseDb;
            st["foundValid"] = ds.last->valid;
            st["atSearchLimit"] = ds.last->atSearchLimit;
        }
        if (auto r = e->result()) {
            st["frames"] = static_cast<int>(r->frames);
            st["referenceDbfs"] = r->referenceDbfs;
            st["measurementDbfs"] = r->measurementDbfs;
            st["state"] = signalState(e->id(), e->active(), r.get());
            st["crossClock"] = r->crossClock;
            st["driftValid"] = r->driftValid;
            st["driftCompensated"] = r->driftCompensated;
            st["driftPpm"] = r->driftPpm;
            st["driftOffsetMs"] = r->driftOffsetMs;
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

QVector<PlotCurve> TransferController::engineCurves(const engine::TransferResult& r, int kind, const QString& name, const QColor& col, bool dim,
                                                   dsp::PhaseCurve* phaseRef) const {
    QVector<PlotCurve> out;
    PlotCurve c;
    c.name = name;
    c.color = dim ? dimmed(col) : col;
    c.width = 1.5f;
    c.dashed = dim;  // frozen data (reference/measurement lost, no data) is drawn faint and dashed
    if (kind == PlotView::ImpulseLinear) {
        for (std::size_t i = 0; i < r.ir.size(); ++i) c.points << QPointF(r.irTimeMs[i], r.ir[i]);
        out << c;
        return out;
    }
    const std::size_t n = r.freq.size();
    const bool unwrap = kind == PlotView::Phase && app_->tracesController()->unwrapPhase && r.magnitudeDb.size() == n && r.phaseDeg.size() == n;
    std::vector<double> phase;
    if (unwrap) {
        // Only points with signal take part (as for traces; a coherence blank threshold above 30 % applies too).
        const auto shown = phaseShown(r.magnitudeDb, r.coherence, true, static_cast<float>(std::max(0.3, coherenceBlank_)));
        const bool matched = phaseRef && !phaseRef->freq.empty();
        phase = dsp::unwrapForDisplay(r.freq, std::vector<double>(r.phaseDeg.begin(), r.phaseDeg.end()), shown, 1000.0, matched ? phaseRef : nullptr);
        if (phaseRef && !matched) *phaseRef = dsp::PhaseCurve{r.freq, phase};
    }
    c.points.reserve(static_cast<int>(n));
    for (std::size_t i = 0; i < n; ++i) {
        const bool blank = coherenceBlank_ > 0.0 && r.coherence[i] < coherenceBlank_;
        double y;
        switch (kind) {
            case PlotView::Phase: y = unwrap ? phase[i] : r.phaseDeg[i]; break;
            case PlotView::Coherence: y = r.coherence[i] * 100.0; break;
            case PlotView::GroupDelay: y = r.groupDelayMs[i]; break;
            default: y = r.magnitudeDb[i]; break;
        }
        if (blank && kind != PlotView::Coherence) y = kNaN;
        if (kind == PlotView::Phase && !unwrap && i > 0 && !std::isnan(y) && std::abs(y - r.phaseDeg[i - 1]) > 180.0) c.points << QPointF(r.freq[i], kNaN);
        c.points << QPointF(r.freq[i], y);
    }
    out << c;
    return out;
}

// --- measurement presets ---------------------------------------------------------------------------------
namespace {
struct TfPreset {
    const char* name;
    const char* description;
    const char* config;  // JSON subset of TransferConfig
};
// Built-in jobs. Sizes at 48 kHz; MTW scales with the sample rate.
constexpr TfPreset kTfPresets[] = {
    {"Mains: MTW, 1/24 oct", "Full-range system check and EQ",
     R"({"multiTimeWindow":true,"averaging":"FIFO","averageFrames":8,"smoothingFraction":24,"delayFinderLowHz":100,"delayFinderHighHz":10000,"delaySearchMs":1000,"trackDelay":false})"},
    {"Subwoofer: 64K FFT, 1/12 oct", "LF resolution for subs and crossover work; finder band 20-150 Hz",
     R"({"multiTimeWindow":false,"fftSize":65536,"averaging":"FIFO","averageFrames":8,"smoothingFraction":12,"delayFinderLowHz":20,"delayFinderHighHz":150,"delaySearchMs":1000,"trackDelay":false})"},
    {"Front fill: MTW, 1/12 oct", "Near-field fills; short search range",
     R"({"multiTimeWindow":true,"averaging":"FIFO","averageFrames":8,"smoothingFraction":12,"delayFinderLowHz":200,"delayFinderHighHz":10000,"delaySearchMs":300,"trackDelay":false})"},
    {"Delay tower: MTW, tracking", "Long throw; mid band finder, 2 s range, delay tracking on",
     R"({"multiTimeWindow":true,"averaging":"FIFO","averageFrames":16,"smoothingFraction":12,"delayFinderLowHz":500,"delayFinderHighHz":4000,"delaySearchMs":2000,"trackDelay":true})"},
    {"Room LF detail: 128K FFT", "Room modes (2.7 s window at 48 kHz)",
     R"({"multiTimeWindow":false,"fftSize":131072,"averaging":"FIFO","averageFrames":4,"smoothingFraction":24})"},
    {"Quick look: MTW, 1/6 oct", "Fast, smooth overview",
     R"({"multiTimeWindow":true,"averaging":"FIFO","averageFrames":4,"smoothingFraction":6})"},
};
constexpr const char* kPresetKeys[] = {"multiTimeWindow", "fftSize", "window", "overlap", "averaging", "averageFrames", "averageSeconds",
                                       "averagingType", "smoothingFraction", "minFrequency", "delayFinderLowHz", "delayFinderHighHz",
                                       "delaySearchMs", "trackDelay", "trackIntervalSeconds", "stopTrackingWhenStable", "signalGateDbfs",
                                       "compensateDrift"};

nlohmann::json userTfPresets() {
    const QString text = QSettings().value("transfer/presets").toString();
    if (text.isEmpty()) return nlohmann::json::array();
    try {
        auto j = nlohmann::json::parse(text.toStdString());
        return j.is_array() ? j : nlohmann::json::array();
    } catch (const std::exception&) {
        return nlohmann::json::array();
    }
}
}  // namespace

QVariantList TransferController::presets() const {
    QVariantList r;
    for (const auto& p : kTfPresets) r << QVariantMap{{"name", p.name}, {"description", p.description}, {"builtin", true}};
    for (const auto& p : userTfPresets())
        r << QVariantMap{{"name", q(p.value("name", std::string("preset")))}, {"description", "your preset"}, {"builtin", false}};
    return r;
}

QString TransferController::applyPreset(int engineId, const QString& name) {
    nlohmann::json cfg;
    for (const auto& p : kTfPresets)
        if (name == p.name) cfg = nlohmann::json::parse(p.config);
    if (cfg.is_null())
        for (const auto& p : userTfPresets())
            if (q(p.value("name", std::string())) == name) cfg = p.value("config", nlohmann::json::object());
    if (cfg.is_null()) return "preset not found";
    for (auto& e : engines_)
        if (e->id() == engineId) {
            engine::TransferConfig c = e->config();
            data::fromJson(cfg, c);
            e->setConfig(c);
            emit enginesChanged();
            return {};
        }
    return "select an engine first";
}

QString TransferController::savePreset(int engineId, const QString& name) {
    if (name.trimmed().isEmpty()) return "give the preset a name";
    for (const auto& p : kTfPresets)
        if (name == p.name) return "that name belongs to a built-in preset";
    for (const auto& e : engines_)
        if (e->id() == engineId) {
            const auto all = data::toJson(e->config());
            nlohmann::json cfg = nlohmann::json::object();
            for (const char* k : kPresetKeys)
                if (all.contains(k)) cfg[k] = all[k];
            auto list = userTfPresets();
            nlohmann::json out = nlohmann::json::array();
            for (const auto& p : list)
                if (q(p.value("name", std::string())) != name) out.push_back(p);
            out.push_back({{"name", name.toStdString()}, {"config", cfg}});
            if (!app_->testMode()) QSettings().setValue("transfer/presets", q(out.dump()));
            emit presetsChanged();
            return {};
        }
    return "select an engine first";
}

void TransferController::deletePreset(const QString& name) {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& p : userTfPresets())
        if (q(p.value("name", std::string())) != name) out.push_back(p);
    if (!app_->testMode()) QSettings().setValue("transfer/presets", q(out.dump()));
    emit presetsChanged();
}

bool TransferController::unwrapPhase() const { return app_->tracesController()->unwrapPhase; }

void TransferController::setUnwrapPhase(bool on) {
    app_->tracesController()->unwrapPhase = on;
    emit settingsChanged();
    emit curvesChanged();
}

QVector<PlotCurve> TransferController::curves(int kind) const {
    QVector<PlotCurve> out;
    // Unwrapped view: live curves are matched to the time-base trace or, without one, to the first live curve.
    dsp::PhaseCurve phaseRef;
    if (kind == PlotView::Phase && app_->tracesController()->unwrapPhase) phaseRef = app_->tracesController()->phaseReference();
    auto addEngine = [&](int id, const std::string& name, bool active, const std::shared_ptr<const engine::TransferResult>& r) {
        if (!r || (visible_.contains(id) && !visible_.at(id))) return;
        const QString state = signalState(id, active, r.get());
        out += engineCurves(*r, kind, q(name), QColor(colorOf(id)), !state.isEmpty() && state != "paused", &phaseRef);
    };
    for (const auto& e : engines_) addEngine(e->id(), e->name(), e->active(), e->result());
    for (const auto& e : averages_) addEngine(e->id(), e->name(), e->active(), e->result());
    if (kind != PlotView::ImpulseLinear) out += app_->tracesController()->traceCurves(data::TraceKind::Transfer, kind);
    if (kind == PlotView::Magnitude) out += app_->tracesController()->targetCurves();
    return out;
}

}  // namespace aether::app
