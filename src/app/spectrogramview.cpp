// SPDX-License-Identifier: GPL-3.0-or-later
#include "spectrogramview.hpp"

#include "controllers.hpp"

#include <QQuickWindow>
#include <QSGImageNode>
#include <QSGSimpleRectNode>

#include <algorithm>
#include <cmath>

namespace aether::app {

namespace {
// Polynomial fits of matplotlib's viridis / inferno (Matt Zucker, public domain).
QRgb poly(double t, const double c[7][3]) {
    double rgb[3];
    for (int k = 0; k < 3; ++k) {
        double v = c[6][k];
        for (int i = 5; i >= 0; --i) v = c[i][k] + t * v;
        rgb[k] = std::clamp(v, 0.0, 1.0);
    }
    return qRgb(static_cast<int>(rgb[0] * 255), static_cast<int>(rgb[1] * 255), static_cast<int>(rgb[2] * 255));
}
constexpr double kViridis[7][3] = {{0.2777273272234177, 0.005407344544966578, 0.3340998053353061},
                                   {0.1050930431085774, 1.404613529898575, 1.384590162594685},
                                   {-0.3308618287255563, 0.214847559468213, 0.09509516302823659},
                                   {-4.634230498983486, -5.799100973351585, -19.33244095627987},
                                   {6.228269936347081, 14.17993336680509, 56.69055260068105},
                                   {4.776384997670288, -13.74514537774601, -65.35303263337234},
                                   {-5.435455855934631, 4.645852612178535, 26.3124352495832}};
constexpr double kInferno[7][3] = {{0.0002189403691192265, 0.001651004631001012, -0.01948089843709184},
                                   {0.1065134194856116, 0.5639564367884091, 3.932712388889277},
                                   {11.60249308247187, -3.972853965665698, -15.9423941062914},
                                   {-41.70399613139459, 17.43639888205313, 44.35414519872813},
                                   {77.162935699427, -33.40235894210092, -81.80730925738993},
                                   {-71.31942824499214, 32.62606426397723, 73.20951985803202},
                                   {25.13112622477341, -12.24266895238567, -23.07032500287172}};
QRgb classic(double t) {
    // black -> blue -> cyan -> green -> yellow -> red -> white
    static const double stops[][4] = {{0.0, 0, 0, 0},     {0.18, 0, 0, 160},   {0.36, 0, 170, 220}, {0.52, 0, 200, 60},
                                      {0.70, 240, 230, 0}, {0.88, 240, 40, 0}, {1.0, 255, 255, 255}};
    for (int i = 1; i < 7; ++i)
        if (t <= stops[i][0]) {
            const double a = (t - stops[i - 1][0]) / (stops[i][0] - stops[i - 1][0]);
            auto mix = [&](int k) { return static_cast<int>(stops[i - 1][k] + a * (stops[i][k] - stops[i - 1][k])); };
            return qRgb(mix(1), mix(2), mix(3));
        }
    return qRgb(255, 255, 255);
}
}  // namespace

SpectrogramView::SpectrogramView(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
    buildLut();
}

void SpectrogramView::setSource(QObject* s) {
    auto* ps = qobject_cast<PlotSource*>(s);
    if (ps == source_) return;
    if (source_) disconnect(source_, nullptr, this, nullptr);
    source_ = ps;
    clear();
    if (source_) connect(source_, &PlotSource::curvesChanged, this, [this] {
            if (!paused_) pull();
        });
    emit sourceChanged();
}

void SpectrogramView::setMinDb(double v) {
    minDb_ = v;
    buildLut();
    redrawAll();
    emit settingsChanged();
}
void SpectrogramView::setMaxDb(double v) {
    maxDb_ = v;
    buildLut();
    redrawAll();
    emit settingsChanged();
}
void SpectrogramView::setPalette(int p) {
    palette_ = std::clamp(p, 0, 3);
    buildLut();
    redrawAll();
    emit settingsChanged();
}
void SpectrogramView::setHistoryRows(int r) {
    rows_ = std::clamp(r, 50, 4000);
    clear();
    emit settingsChanged();
    emit layoutChanged();
}

void SpectrogramView::buildLut() {
    for (int i = 0; i < 256; ++i) {
        const double t = i / 255.0;
        switch (palette_) {
            case 1: lut_[static_cast<std::size_t>(i)] = poly(t, kViridis); break;
            case 2: lut_[static_cast<std::size_t>(i)] = poly(t, kInferno); break;
            case 3: lut_[static_cast<std::size_t>(i)] = qRgb(i, i, i); break;
            default: lut_[static_cast<std::size_t>(i)] = classic(t); break;
        }
    }
}

void SpectrogramView::clear() {
    history_.clear();
    image_ = QImage();
    head_ = filled_ = 0;
    columns_ = 0;
    dirty_ = true;
    update();
}

double SpectrogramView::frequencyAt(double px) const {
    return fMin_ * std::pow(fMax_ / fMin_, std::clamp(px / std::max(1.0, width()), 0.0, 1.0));
}

void SpectrogramView::redrawAll() {
    if (image_.isNull() || history_.empty()) return;
    image_.fill(lut_[0]);
    const int n = static_cast<int>(history_.size());
    const double scale = 255.0 / std::max(1e-6, maxDb_ - minDb_);
    for (int r = 0; r < n; ++r) {
        // newest row = history_.back() lives at line head_
        const int line = (head_ + (n - 1 - r)) % rows_;
        auto* px = reinterpret_cast<QRgb*>(image_.scanLine(line));
        const auto& row = history_[static_cast<std::size_t>(r)];
        for (int c = 0; c < columns_; ++c)
            px[c] = lut_[static_cast<std::size_t>(std::clamp(static_cast<int>((row[static_cast<std::size_t>(c)] - minDb_) * scale), 0, 255))];
    }
    dirty_ = true;
    update();
}

void SpectrogramView::pull() {
    engine::SpectrographBlock block;
    if (auto* rta = qobject_cast<RtaController*>(source_.data())) block = rta->spectrogramRows(lastRow_, rows_);
    else if (auto* ir = qobject_cast<ImpulseController*>(source_.data())) block = ir->spectrogramRows(lastRow_, rows_);
    else return;
    if (block.columns == 0 || block.data.empty()) return;
    const int cols = static_cast<int>(block.columns);
    if (cols != columns_ || image_.isNull() || block.fMin != fMin_ || block.fMax != fMax_) {
        columns_ = cols;
        fMin_ = block.fMin;
        fMax_ = block.fMax;
        image_ = QImage(cols, rows_, QImage::Format_RGB32);
        image_.fill(lut_[0]);
        history_.clear();
        head_ = 0;
        filled_ = 0;
        emit layoutChanged();
    }
    if (rowSeconds_ != block.rowSeconds) {
        rowSeconds_ = block.rowSeconds;
        emit layoutChanged();
    }
    const std::size_t nRows = block.data.size() / block.columns;
    const double scale = 255.0 / std::max(1e-6, maxDb_ - minDb_);
    for (std::size_t r = 0; r < nRows; ++r) {
        const float* src = block.data.data() + r * block.columns;
        head_ = (head_ - 1 + rows_) % rows_;  // newest row moves up
        auto* px = reinterpret_cast<QRgb*>(image_.scanLine(head_));
        for (int c = 0; c < cols; ++c)
            px[c] = lut_[static_cast<std::size_t>(std::clamp(static_cast<int>((src[c] - minDb_) * scale), 0, 255))];
        history_.emplace_back(src, src + cols);
        if (static_cast<int>(history_.size()) > rows_) history_.erase(history_.begin());
        filled_ = std::min(filled_ + 1, rows_);
    }
    lastRow_ = block.firstRow + nRows;
    dirty_ = true;
    update();
}

QSGNode* SpectrogramView::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    delete old;
    auto* root = new QSGSimpleRectNode(boundingRect(), QColor(lut_[0]));
    if (image_.isNull() || !window() || width() < 2 || height() < 2) return root;
    QSGTexture* tex = window()->createTextureFromImage(image_);
    // Lines [head_, rows_) are the newest rows, shown at the top; [0, head_) continue below.
    const double h = height();
    const double topRows = rows_ - head_;
    auto addPart = [&](int line0, int lines, double y0) {
        if (lines <= 0) return;
        auto* n = window()->createImageNode();
        n->setTexture(tex);
        n->setOwnsTexture(false);
        n->setFiltering(QSGTexture::Linear);
        n->setSourceRect(QRectF(0, line0, columns_, lines));
        n->setRect(QRectF(0, y0, width(), h * lines / rows_));
        root->appendChildNode(n);
    };
    addPart(head_, static_cast<int>(topRows), 0.0);
    addPart(0, head_, h * topRows / rows_);
    // the texture must outlive the nodes: attach it to a node that owns it
    auto* owner = window()->createImageNode();
    owner->setTexture(tex);
    owner->setOwnsTexture(true);
    owner->setRect(QRectF(0, 0, 0, 0));
    root->appendChildNode(owner);
    dirty_ = false;
    return root;
}

}  // namespace aether::app
