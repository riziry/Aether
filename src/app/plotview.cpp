// SPDX-License-Identifier: GPL-3.0-or-later
#include "plotview.hpp"

#include <QSGClipNode>
#include <QSGFlatColorMaterial>
#include <QSGGeometryNode>
#include <QSGSimpleRectNode>

#include <algorithm>
#include <cmath>

namespace aether::app {

namespace {

QString formatValue(double v, const QString& unit) {
    if (unit == "Hz") {
        if (v >= 1000.0) return QString::number(v / 1000.0, 'f', v >= 10000.0 ? 1 : 2) + " kHz";
        return QString::number(v, 'f', v >= 100.0 ? 0 : 1) + " Hz";
    }
    if (unit == "ms" || unit == "s") return QString::number(v, 'f', std::abs(v) < 10 ? 3 : 1) + " " + unit;
    if (unit.isEmpty()) return QString::number(v, 'f', 3);
    return QString::number(v, 'f', 2) + " " + unit;
}

QString freqLabel(double f) {
    if (f >= 1000.0) return QString::number(f / 1000.0) + "k";
    return QString::number(f);
}

double niceStep(double range, int target) {
    const double raw = range / std::max(1, target);
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    for (double m : {1.0, 2.0, 2.5, 5.0, 10.0})
        if (m * mag >= raw) return m * mag;
    return 10.0 * mag;
}

QSGGeometryNode* makeNode(QSGGeometry::DrawingMode mode, int vertices, const QColor& color) {
    auto* g = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), vertices);
    g->setDrawingMode(mode);
    g->setLineWidth(1.0f);
    auto* n = new QSGGeometryNode;
    n->setGeometry(g);
    n->setFlag(QSGNode::OwnsGeometry);
    auto* m = new QSGFlatColorMaterial;
    m->setColor(color);
    n->setMaterial(m);
    n->setFlag(QSGNode::OwnsMaterial);
    return n;
}

}  // namespace

PlotView::PlotView(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
    setAcceptedMouseButtons(Qt::LeftButton);
    setAcceptHoverEvents(true);
    rebuildTicks();
}

void PlotView::setSource(QObject* s) {
    auto* ps = qobject_cast<PlotSource*>(s);
    if (ps == source_) return;
    if (source_) disconnect(source_, nullptr, this, nullptr);
    source_ = ps;
    if (source_) connect(source_, &PlotSource::curvesChanged, this, &PlotView::refresh);
    emit sourceChanged();
    refresh();
}

void PlotView::setKind(int k) {
    if (k == kind_) return;
    kind_ = k;
    emit kindChanged();
    refresh();
}

void PlotView::setLogX(bool v) {
    if (v == logX_) return;
    logX_ = v;
    if (logX_ && xMin_ <= 0.0) xMin_ = 1.0;
    rebuildTicks();
    emit rangeChanged();
    update();
}

void PlotView::setXMin(double v) {
    xMin_ = logX_ ? std::max(v, 1e-3) : v;
    if (!defaultsSet_) defX0_ = xMin_;
    rebuildTicks();
    emit rangeChanged();
    update();
}
void PlotView::setXMax(double v) {
    xMax_ = v;
    if (!defaultsSet_) defX1_ = v;
    rebuildTicks();
    emit rangeChanged();
    update();
}
void PlotView::setYMin(double v) {
    yMin_ = v;
    if (!defaultsSet_) defY0_ = v;
    rebuildTicks();
    emit rangeChanged();
    update();
}
void PlotView::setYMax(double v) {
    yMax_ = v;
    if (!defaultsSet_) defY1_ = v;
    rebuildTicks();
    emit rangeChanged();
    update();
}

void PlotView::setRanges(double x0, double x1, double y0, double y1) {
    if (x1 <= x0 || y1 <= y0) return;
    xMin_ = logX_ ? std::max(x0, 1e-3) : x0;
    xMax_ = x1;
    yMin_ = y0;
    yMax_ = y1;
    defaultsSet_ = true;
    rebuildTicks();
    emit rangeChanged();
    update();
}

void PlotView::resetView() {
    xMin_ = defX0_;
    xMax_ = defX1_;
    yMin_ = defY0_;
    yMax_ = defY1_;
    rebuildTicks();
    emit rangeChanged();
    update();
}

double PlotView::mapX(double x) const {
    const double w = width();
    if (logX_) {
        if (x <= 0.0) return -1e6;
        return w * (std::log(x / xMin_) / std::log(xMax_ / xMin_));
    }
    return w * (x - xMin_) / (xMax_ - xMin_);
}
double PlotView::mapY(double y) const { return height() * (1.0 - (y - yMin_) / (yMax_ - yMin_)); }
double PlotView::valueX(double px) const {
    const double t = px / std::max(1.0, width());
    return logX_ ? xMin_ * std::pow(xMax_ / xMin_, t) : xMin_ + t * (xMax_ - xMin_);
}
double PlotView::valueY(double py) const { return yMin_ + (1.0 - py / std::max(1.0, height())) * (yMax_ - yMin_); }

void PlotView::refresh() {
    curves_ = source_ ? source_->curves(kind_) : QVector<PlotCurve>{};
    if (cursorVisible_) updateCursor(lastHover_);
    update();
}

void PlotView::rebuildTicks() {
    xTicks_.clear();
    yTicks_.clear();
    auto add = [](QVariantList& l, double pos, const QString& label, bool major, double px) {
        QVariantMap m;
        m["value"] = pos;
        m["label"] = label;
        m["major"] = major;
        m["px"] = px;  // pixel position: also makes the list change whenever the geometry does
        l.push_back(m);
    };
    if (logX_ && xMax_ > xMin_) {
        const int d0 = static_cast<int>(std::floor(std::log10(xMin_)));
        const int d1 = static_cast<int>(std::ceil(std::log10(xMax_)));
        const double decades = std::log10(xMax_ / xMin_);
        for (int d = d0; d <= d1; ++d)
            for (int m = 1; m <= 9; ++m) {
                const double v = m * std::pow(10.0, d);
                if (v < xMin_ * 0.999 || v > xMax_ * 1.001) continue;
                const bool labelled = m == 1 || ((m == 2 || m == 5) && decades < 4.5) || decades < 1.2;
                add(xTicks_, v, labelled ? freqLabel(v) : QString(), m == 1, mapX(v));
            }
    } else if (xMax_ > xMin_) {
        const double step = niceStep(xMax_ - xMin_, 8);
        for (double v = std::ceil(xMin_ / step) * step; v <= xMax_ + step * 1e-6; v += step)
            add(xTicks_, v, QString::number(std::abs(v) < step * 1e-6 ? 0.0 : v), true, mapX(v));
    }
    if (yMax_ > yMin_) {
        const double step = niceStep(yMax_ - yMin_, std::max(3, static_cast<int>(height() / 45.0)));
        for (double v = std::ceil(yMin_ / step) * step; v <= yMax_ + step * 1e-6; v += step)
            add(yTicks_, v, QString::number(std::abs(v) < step * 1e-6 ? 0.0 : v), true, mapY(v));
    }
    emit ticksChanged();
}

void PlotView::geometryChange(const QRectF& n, const QRectF& o) {
    QQuickItem::geometryChange(n, o);
    rebuildTicks();
    update();
}

void PlotView::wheelEvent(QWheelEvent* e) {
    const double steps = e->angleDelta().y() / 120.0;
    const double f = std::pow(1.25, -steps);
    const QPointF p = e->position();
    if (e->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier)) {
        const double y = valueY(p.y());
        yMin_ = y - (y - yMin_) * f;
        yMax_ = y + (yMax_ - y) * f;
    } else if (logX_) {
        const double x = valueX(p.x());
        xMin_ = std::max(1e-3, x / std::pow(x / xMin_, f));
        xMax_ = x * std::pow(xMax_ / x, f);
    } else {
        const double x = valueX(p.x());
        xMin_ = x - (x - xMin_) * f;
        xMax_ = x + (xMax_ - x) * f;
    }
    rebuildTicks();
    emit rangeChanged();
    update();
    e->accept();
}

void PlotView::mousePressEvent(QMouseEvent* e) {
    dragging_ = true;
    dragStart_ = e->position();
    dragX0_ = xMin_;
    dragX1_ = xMax_;
    dragY0_ = yMin_;
    dragY1_ = yMax_;
    e->accept();
}

void PlotView::mouseMoveEvent(QMouseEvent* e) {
    if (!dragging_) return;
    const QPointF d = e->position() - dragStart_;
    const double fx = d.x() / std::max(1.0, width());
    if (logX_) {
        const double k = std::pow(dragX1_ / dragX0_, -fx);
        xMin_ = std::max(1e-3, dragX0_ * k);
        xMax_ = dragX1_ * k;
    } else {
        const double dx = fx * (dragX1_ - dragX0_);
        xMin_ = dragX0_ - dx;
        xMax_ = dragX1_ - dx;
    }
    const double dy = d.y() / std::max(1.0, height()) * (dragY1_ - dragY0_);
    yMin_ = dragY0_ + dy;
    yMax_ = dragY1_ + dy;
    rebuildTicks();
    emit rangeChanged();
    updateCursor(e->position());
    update();
}

void PlotView::mouseReleaseEvent(QMouseEvent*) { dragging_ = false; }
void PlotView::mouseDoubleClickEvent(QMouseEvent*) { resetView(); }

void PlotView::hoverMoveEvent(QHoverEvent* e) { updateCursor(e->position()); }
void PlotView::hoverLeaveEvent(QHoverEvent*) {
    cursorVisible_ = false;
    emit cursorChanged();
    update();
}

void PlotView::updateCursor(QPointF pos) {
    lastHover_ = pos;
    cursorVisible_ = true;
    cursorX_ = valueX(pos.x());
    cursorY_ = valueY(pos.y());
    QStringList lines;
    lines << formatValue(cursorX_, xUnit_) + "   " + formatValue(cursorY_, yUnit_);
    int shown = 0;
    for (const auto& c : curves_) {
        if (c.points.isEmpty() || shown >= 6) continue;
        auto it = std::lower_bound(c.points.begin(), c.points.end(), cursorX_, [](const QPointF& p, double x) { return p.x() < x; });
        if (it == c.points.end()) --it;
        if (it != c.points.begin() && std::abs((it - 1)->x() - cursorX_) < std::abs(it->x() - cursorX_)) --it;
        if (std::isnan(it->y())) continue;
        lines << c.name + ": " + formatValue(it->y(), yUnit_) + (std::abs(it->x() - cursorX_) > 0 ? "  @ " + formatValue(it->x(), xUnit_) : "");
        ++shown;
    }
    cursorText_ = lines.join('\n');
    emit cursorChanged();
    update();
}

QSGNode* PlotView::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    delete old;  // rebuilt every frame: plots change continuously anyway
    const QRectF r = boundingRect();
    auto* root = new QSGNode;
    auto* bg = new QSGSimpleRectNode(r, background_);
    root->appendChildNode(bg);
    if (r.width() < 4 || r.height() < 4) return root;

    auto* clip = new QSGClipNode;
    clip->setIsRectangular(true);
    clip->setClipRect(r);
    root->appendChildNode(clip);

    // grid
    {
        int count = 0;
        for (const auto& t : xTicks_) (void)t, count += 2;
        for (const auto& t : yTicks_) (void)t, count += 2;
        if (count > 0) {
            auto* n = makeNode(QSGGeometry::DrawLines, count, gridColor_);
            auto* v = n->geometry()->vertexDataAsPoint2D();
            int i = 0;
            for (const auto& t : xTicks_) {
                const auto m = t.toMap();
                const float x = static_cast<float>(mapX(m["value"].toDouble()));
                v[i++].set(x, 0.0f);
                v[i++].set(x, static_cast<float>(r.height()));
            }
            for (const auto& t : yTicks_) {
                const float y = static_cast<float>(mapY(t.toMap()["value"].toDouble()));
                v[i++].set(0.0f, y);
                v[i++].set(static_cast<float>(r.width()), y);
            }
            clip->appendChildNode(n);
        }
        // zero line for dB / phase plots
        if (yMin_ < 0.0 && yMax_ > 0.0) {
            auto* z = makeNode(QSGGeometry::DrawLines, 2, gridColor_.lighter(180));
            auto* v = z->geometry()->vertexDataAsPoint2D();
            const float y = static_cast<float>(mapY(0.0));
            v[0].set(0.0f, y);
            v[1].set(static_cast<float>(r.width()), y);
            clip->appendChildNode(z);
        }
    }

    const double w = r.width();
    for (const auto& c : curves_) {
        if (c.points.isEmpty()) continue;
        if (c.style == PlotCurve::Style::Bars) {
            QVector<QPointF> tri;
            const double base = r.height();
            for (int i = 0; i < c.points.size(); ++i) {
                const double y = c.points[i].y();
                if (std::isnan(y)) continue;
                double x0, x1;
                if (i < c.barEdges.size()) {
                    x0 = mapX(c.barEdges[i].x());
                    x1 = mapX(c.barEdges[i].y());
                } else {
                    x0 = mapX(c.points[i].x()) - 3.0;
                    x1 = x0 + 6.0;
                }
                const double gap = std::min(2.0, (x1 - x0) * 0.15);
                x0 += gap;
                x1 -= gap;
                const double yy = std::clamp(mapY(y), -1.0, base);
                tri << QPointF(x0, base) << QPointF(x1, base) << QPointF(x0, yy) << QPointF(x0, yy) << QPointF(x1, base) << QPointF(x1, yy);
            }
            if (!tri.isEmpty()) {
                QColor fill = c.color;
                fill.setAlphaF(0.55f);
                auto* n = makeNode(QSGGeometry::DrawTriangles, static_cast<int>(tri.size()), fill);
                auto* v = n->geometry()->vertexDataAsPoint2D();
                for (int i = 0; i < tri.size(); ++i) v[i].set(static_cast<float>(tri[i].x()), static_cast<float>(tri[i].y()));
                clip->appendChildNode(n);
            }
            continue;
        }
        // Lines: map, decimate to min/max per pixel column, then build quads of the requested width.
        QVector<QPointF> seg;  // pairs
        auto emitPolyline = [&](const QVector<QPointF>& pts) {
            if (pts.size() < 2) return;
            if (pts.size() > 3 * w) {
                // decimation: per column min/max, connected in order
                QVector<QPointF> dec;
                int col = -1;
                double mn = 0, mx = 0, first = 0, last = 0;
                auto flush = [&] {
                    if (col < 0) return;
                    dec << QPointF(col, first) << QPointF(col, mn) << QPointF(col, mx) << QPointF(col, last);
                };
                for (const auto& p : pts) {
                    const int cx = static_cast<int>(std::floor(p.x()));
                    if (cx != col) {
                        flush();
                        col = cx;
                        mn = mx = first = last = p.y();
                    } else {
                        mn = std::min(mn, p.y());
                        mx = std::max(mx, p.y());
                        last = p.y();
                    }
                }
                flush();
                for (int i = 1; i < dec.size(); ++i) seg << dec[i - 1] << dec[i];
            } else {
                for (int i = 1; i < pts.size(); ++i) seg << pts[i - 1] << pts[i];
            }
        };
        QVector<QPointF> run;
        const double xLimit0 = -10.0, xLimit1 = w + 10.0;
        for (const auto& p : c.points) {
            if (std::isnan(p.y()) || std::isnan(p.x()) || (logX_ && p.x() <= 0.0)) {
                emitPolyline(run);
                run.clear();
                continue;
            }
            const double x = mapX(p.x());
            if (x < xLimit0 && !run.isEmpty() && run.back().x() < xLimit0) run.clear();
            run << QPointF(x, std::clamp(mapY(p.y()), -1e5, 1e5));
            if (x > xLimit1) {
                emitPolyline(run);
                run.clear();
                break;
            }
        }
        emitPolyline(run);
        auto addBand = [&](const QVector<QPointF>& band) {
            if (band.size() < 2) return;
            QColor col = c.color;
            col.setAlphaF(0.45f);
            auto* n = makeNode(QSGGeometry::DrawLines, static_cast<int>((band.size() - 1) * 2), col);
            auto* v = n->geometry()->vertexDataAsPoint2D();
            int k = 0;
            for (int i = 1; i < band.size(); ++i) {
                v[k++].set(static_cast<float>(mapX(band[i - 1].x())), static_cast<float>(mapY(band[i - 1].y())));
                v[k++].set(static_cast<float>(mapX(band[i].x())), static_cast<float>(mapY(band[i].y())));
            }
            clip->appendChildNode(n);
        };
        addBand(c.upper);
        addBand(c.lower);
        if (seg.isEmpty()) continue;
        if (c.dashed) {
            QVector<QPointF> d;
            for (int i = 0; i + 1 < seg.size(); i += 2)
                if ((i / 2) % 2 == 0) d << seg[i] << seg[i + 1];
            seg = d;
        }
        const float hw = std::max(0.5f, c.width * 0.5f);
        auto* n = makeNode(QSGGeometry::DrawTriangles, static_cast<int>(seg.size() / 2 * 6), c.color);
        auto* v = n->geometry()->vertexDataAsPoint2D();
        int k = 0;
        for (int i = 0; i + 1 < seg.size(); i += 2) {
            const QPointF a = seg[i], b = seg[i + 1];
            double dx = b.x() - a.x(), dy = b.y() - a.y();
            const double len = std::hypot(dx, dy);
            if (len < 1e-9) {
                dx = 1.0;
                dy = 0.0;
            } else {
                dx /= len;
                dy /= len;
            }
            // extend by half width so consecutive segments overlap at the joints
            const QPointF e(dx * hw, dy * hw), nrm(-dy * hw, dx * hw);
            const QPointF a0 = a - e + nrm, a1 = a - e - nrm, b0 = b + e + nrm, b1 = b + e - nrm;
            v[k++].set(static_cast<float>(a0.x()), static_cast<float>(a0.y()));
            v[k++].set(static_cast<float>(a1.x()), static_cast<float>(a1.y()));
            v[k++].set(static_cast<float>(b0.x()), static_cast<float>(b0.y()));
            v[k++].set(static_cast<float>(b0.x()), static_cast<float>(b0.y()));
            v[k++].set(static_cast<float>(a1.x()), static_cast<float>(a1.y()));
            v[k++].set(static_cast<float>(b1.x()), static_cast<float>(b1.y()));
        }
        clip->appendChildNode(n);
    }

    if (cursorVisible_) {
        auto* n = makeNode(QSGGeometry::DrawLines, 4, QColor(255, 255, 255, 90));
        auto* v = n->geometry()->vertexDataAsPoint2D();
        const float x = static_cast<float>(lastHover_.x()), y = static_cast<float>(lastHover_.y());
        v[0].set(x, 0.0f);
        v[1].set(x, static_cast<float>(r.height()));
        v[2].set(0.0f, y);
        v[3].set(static_cast<float>(r.width()), y);
        clip->appendChildNode(n);
    }
    return root;
}

}  // namespace aether::app
