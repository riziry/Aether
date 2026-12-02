// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QPointF>
#include <QPointer>
#include <QQuickItem>
#include <QVariantList>
#include <QVector>

namespace aether::app {

struct PlotCurve {
    enum class Style { Line, Bars, Steps };
    QString name;
    QColor color;
    float width = 1.5f;
    Style style = Style::Line;
    QVector<QPointF> points;  // y = NaN breaks the line
    bool dashed = false;
    // Bars: band edges in x (pairs lower/upper) parallel to points
    QVector<QPointF> barEdges;
    // Optional tolerance band drawn as two thin lines
    QVector<QPointF> upper, lower;
};

// Anything that feeds a PlotView: the measurement controllers implement it.
class PlotSource : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    virtual QVector<PlotCurve> curves(int kind) const = 0;
signals:
    void curvesChanged();
};

// Scene-graph plot: axes, grid, curves, cursor. Labels are rendered by QML from xTicks/yTicks.
class PlotView : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject* source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(int kind READ kind WRITE setKind NOTIFY kindChanged)
    Q_PROPERTY(bool logX READ logX WRITE setLogX NOTIFY rangeChanged)
    Q_PROPERTY(double xMin READ xMin WRITE setXMin NOTIFY rangeChanged)
    Q_PROPERTY(double xMax READ xMax WRITE setXMax NOTIFY rangeChanged)
    Q_PROPERTY(double yMin READ yMin WRITE setYMin NOTIFY rangeChanged)
    Q_PROPERTY(double yMax READ yMax WRITE setYMax NOTIFY rangeChanged)
    Q_PROPERTY(QString xUnit MEMBER xUnit_ NOTIFY rangeChanged)
    Q_PROPERTY(QString yUnit MEMBER yUnit_ NOTIFY rangeChanged)
    Q_PROPERTY(QVariantList xTicks READ xTicks NOTIFY ticksChanged)
    Q_PROPERTY(QVariantList yTicks READ yTicks NOTIFY ticksChanged)
    Q_PROPERTY(QString cursorText READ cursorText NOTIFY cursorChanged)
    Q_PROPERTY(double cursorX READ cursorX NOTIFY cursorChanged)
    Q_PROPERTY(double cursorY READ cursorY NOTIFY cursorChanged)
    Q_PROPERTY(bool cursorVisible READ cursorVisible NOTIFY cursorChanged)
    Q_PROPERTY(QColor gridColor MEMBER gridColor_ NOTIFY rangeChanged)
    Q_PROPERTY(QColor backgroundColor MEMBER background_ NOTIFY rangeChanged)

public:
    enum Kind {
        Magnitude = 0, Phase, Coherence, GroupDelay, ImpulseLinear, ImpulseLog, ImpulseEtc, ImpulseEdc, ImpulseFrequency,
        Histogram, SplHistory, Spectrum, BandSpectrum
    };
    Q_ENUM(Kind)

    explicit PlotView(QQuickItem* parent = nullptr);

    QObject* source() const { return source_; }
    void setSource(QObject* s);
    int kind() const { return kind_; }
    void setKind(int k);
    bool logX() const { return logX_; }
    void setLogX(bool v);
    double xMin() const { return xMin_; }
    double xMax() const { return xMax_; }
    double yMin() const { return yMin_; }
    double yMax() const { return yMax_; }
    void setXMin(double v);
    void setXMax(double v);
    void setYMin(double v);
    void setYMax(double v);
    QVariantList xTicks() const { return xTicks_; }
    QVariantList yTicks() const { return yTicks_; }
    QString cursorText() const { return cursorText_; }
    double cursorX() const { return cursorX_; }
    double cursorY() const { return cursorY_; }
    bool cursorVisible() const { return cursorVisible_; }

    Q_INVOKABLE void resetView();
    Q_INVOKABLE void setRanges(double x0, double x1, double y0, double y1);
    // plot coordinates <-> item pixels
    Q_INVOKABLE double mapX(double x) const;
    Q_INVOKABLE double mapY(double y) const;
    Q_INVOKABLE double valueX(double px) const;
    Q_INVOKABLE double valueY(double py) const;

signals:
    void sourceChanged();
    void kindChanged();
    void rangeChanged();
    void ticksChanged();
    void cursorChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;
    void geometryChange(const QRectF& n, const QRectF& o) override;
    void wheelEvent(QWheelEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void hoverMoveEvent(QHoverEvent* e) override;
    void hoverLeaveEvent(QHoverEvent* e) override;

private:
    void rebuildTicks();
    void updateCursor(QPointF pos);
    void refresh();

    QPointer<PlotSource> source_;
    int kind_ = Magnitude;
    bool logX_ = true;
    double xMin_ = 20.0, xMax_ = 20000.0, yMin_ = -60.0, yMax_ = 20.0;
    double defX0_ = 20.0, defX1_ = 20000.0, defY0_ = -60.0, defY1_ = 20.0;
    bool defaultsSet_ = false;
    QString xUnit_ = "Hz", yUnit_ = "dB";
    QVariantList xTicks_, yTicks_;
    QString cursorText_;
    double cursorX_ = 0, cursorY_ = 0;
    bool cursorVisible_ = false;
    QPointF lastHover_;
    QColor gridColor_ = QColor(255, 255, 255, 28);
    QColor background_ = QColor(18, 20, 24);
    QPointF dragStart_;
    double dragX0_ = 0, dragX1_ = 0, dragY0_ = 0, dragY1_ = 0;
    bool dragging_ = false;
    QVector<PlotCurve> curves_;
};

}  // namespace aether::app
