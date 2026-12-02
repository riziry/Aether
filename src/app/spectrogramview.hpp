// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "plotview.hpp"

#include <QImage>
#include <QQuickItem>

#include <array>

namespace aether::app {

// Scrolling frequency-versus-time display. Rows come from the source (newest at the top); amplitude is
// mapped through a colour palette between minDb and maxDb.
class SpectrogramView : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject* source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(double minDb MEMBER minDb_ WRITE setMinDb NOTIFY settingsChanged)
    Q_PROPERTY(double maxDb MEMBER maxDb_ WRITE setMaxDb NOTIFY settingsChanged)
    Q_PROPERTY(int palette MEMBER palette_ WRITE setPalette NOTIFY settingsChanged)
    Q_PROPERTY(int historyRows MEMBER rows_ WRITE setHistoryRows NOTIFY settingsChanged)
    Q_PROPERTY(bool paused MEMBER paused_ NOTIFY settingsChanged)
    Q_PROPERTY(double fMin READ fMin NOTIFY layoutChanged)
    Q_PROPERTY(double fMax READ fMax NOTIFY layoutChanged)
    Q_PROPERTY(double secondsShown READ secondsShown NOTIFY layoutChanged)
    Q_PROPERTY(QStringList paletteNames READ paletteNames CONSTANT)

public:
    explicit SpectrogramView(QQuickItem* parent = nullptr);
    QObject* source() const { return source_; }
    void setSource(QObject* s);
    void setMinDb(double v);
    void setMaxDb(double v);
    void setPalette(int p);
    void setHistoryRows(int r);
    double fMin() const { return fMin_; }
    double fMax() const { return fMax_; }
    double secondsShown() const { return rowSeconds_ * rows_; }
    QStringList paletteNames() const { return {"Classic", "Viridis", "Inferno", "Grayscale"}; }
    Q_INVOKABLE void clear();
    Q_INVOKABLE double frequencyAt(double px) const;

signals:
    void sourceChanged();
    void settingsChanged();
    void layoutChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;

private:
    void pull();
    void buildLut();
    void redrawAll();
    QPointer<PlotSource> source_;
    double minDb_ = -100.0, maxDb_ = 0.0;
    int palette_ = 0;
    int rows_ = 600;
    bool paused_ = false;
    QImage image_;
    std::array<QRgb, 256> lut_{};
    std::vector<std::vector<float>> history_;  // raw rows (dB) for re-colouring, newest last
    quint64 lastRow_ = 0;
    int head_ = 0;     // image line of the newest row
    int filled_ = 0;
    int columns_ = 0;
    double fMin_ = 20.0, fMax_ = 24000.0, rowSeconds_ = 0.02;
    bool dirty_ = true;
};

}  // namespace aether::app
