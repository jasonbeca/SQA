#include "qm_visual_widget.h"
#include <QPainter>
#include <QPainterPath>
#include <QMouseEvent>
#include <algorithm>
#include <cmath>

namespace sqa {

QColor QmVisualWidget::weightColor(double ratio) {
    const double r = std::clamp(ratio, 0.0, 1.0);
    if(r < 0.33) {
        const double t = r / 0.33;
        // Deep Indigo to Cyan
        const int red = int(45 + t * (20 - 45));
        const int green = int(80 + t * (170 - 80));
        const int blue = int(185 + t * (220 - 185));
        return QColor(red, green, blue);
    } else if(r < 0.66) {
        const double t = (r - 0.33) / 0.33;
        // Cyan to Vivid Emerald Green
        const int red = int(20 + t * (60 - 20));
        const int green = int(170 + t * (215 - 170));
        const int blue = int(220 - t * 160);
        return QColor(red, green, blue);
    } else {
        const double t = (r - 0.66) / 0.34;
        // Emerald Green to Amber Orange / Crimson
        const int red = int(60 + t * (240 - 60));
        const int green = int(215 - t * (215 - 80));
        const int blue = int(60 - t * 40);
        return QColor(red, green, blue);
    }
}

QmVisualWidget::QmVisualWidget(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setMinimumHeight(220);
    setStyleSheet("background-color: #1a1c23; border: 1px solid #363b4a; border-radius: 4px;");
}

void QmVisualWidget::setMatrix(const std::vector<unsigned>& matrix, int size) {
    m_matrix = matrix;
    m_size = size > 0 ? size : 4;
    update();
}

void QmVisualWidget::setViewMode(QmViewMode mode) {
    m_mode = mode;
    update();
}

void QmVisualWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), QColor(24, 26, 33));

    if(m_matrix.empty() || m_size <= 0) {
        p.setPen(QColor(140, 145, 160));
        p.drawText(rect(), Qt::AlignCenter, "No quantization matrix loaded");
        return;
    }

    if(m_mode == QmViewMode::Topology3D) {
        paint3DTopology(p);
    } else {
        paint2DHeatmap(p);
    }
}

void QmVisualWidget::paint2DHeatmap(QPainter& p) {
    const auto [minIt, maxIt] = std::minmax_element(m_matrix.begin(), m_matrix.end());
    const unsigned minV = *minIt;
    const unsigned maxV = *maxIt;
    const double span = (maxV > minV) ? double(maxV - minV) : 1.0;

    const int margin = 20;
    const int availW = width() - 2 * margin;
    const int availH = height() - 2 * margin - 15;
    const int side = std::max(20, std::min(availW, availH));
    const int startX = width() / 2 - side / 2;
    const int startY = margin + 15;

    const double cellSize = double(side) / double(m_size);

    p.setPen(QColor(200, 205, 220));
    QFont titleFont = p.font();
    titleFont.setBold(true);
    titleFont.setPointSize(9);
    p.setFont(titleFont);
    p.drawText(startX, 18, QString("2D Frequency Weighting Matrix (%1x%1)").arg(m_size));

    QFont cellFont = p.font();
    cellFont.setPointSize(m_size <= 8 ? 8 : 7);
    cellFont.setBold(false);
    p.setFont(cellFont);

    for(int r = 0; r < m_size; ++r) {
        for(int c = 0; c < m_size; ++c) {
            const std::size_t idx = std::size_t(r * m_size + c);
            const unsigned val = idx < m_matrix.size() ? m_matrix[idx] : 0;
            const double ratio = double(val - minV) / span;

            const double cx = startX + c * cellSize;
            const double cy = startY + r * cellSize;
            const QRectF cellRect(cx + 1, cy + 1, cellSize - 2, cellSize - 2);

            const QColor bg = weightColor(ratio);
            p.fillRect(cellRect, bg);

            if(r == m_hoveredY && c == m_hoveredX) {
                p.setPen(QPen(QColor(245, 235, 35), 2.0));
                p.drawRect(cellRect);
            } else {
                p.setPen(QColor(15, 18, 25, 120));
                p.drawRect(cellRect);
            }

            if(cellSize >= 18) {
                p.setPen(bg.lightness() > 140 ? Qt::black : Qt::white);
                p.drawText(cellRect, Qt::AlignCenter, QString::number(val));
            }
        }
    }
}

void QmVisualWidget::paint3DTopology(QPainter& p) {
    const auto [minIt, maxIt] = std::minmax_element(m_matrix.begin(), m_matrix.end());
    const unsigned minV = *minIt;
    const unsigned maxV = *maxIt;
    const double span = (maxV > minV) ? double(maxV - minV) : 1.0;

    p.setPen(QColor(200, 205, 220));
    QFont titleFont = p.font();
    titleFont.setBold(true);
    titleFont.setPointSize(9);
    p.setFont(titleFont);
    p.drawText(20, 20, QString("3D Isometric Frequency Weight Topology (%1x%1)").arg(m_size));

    // Isometric projection basis
    const double cos30 = std::cos(3.14159265 / 6.0); // ~0.866
    const double sin30 = 0.5;

    const double stepX = std::min(24.0, (width() * 0.45) / double(m_size));
    const double stepY = stepX * 0.55;

    const double originX = width() / 2.0;
    const double originY = height() * 0.65;
    const double maxPillarH = height() * 0.35;

    // Draw from back to front (r=0..m_size, c=0..m_size)
    for(int r = 0; r < m_size; ++r) {
        for(int c = 0; c < m_size; ++c) {
            const std::size_t idx = std::size_t(r * m_size + c);
            const unsigned val = idx < m_matrix.size() ? m_matrix[idx] : 0;
            const double ratio = double(val - minV) / span;

            // Pillar height
            const double pillarH = 10.0 + ratio * maxPillarH;

            // Isometric 2D projection of (c, r) base
            const double bx = originX + (c - r) * stepX * cos30;
            const double by = originY + (c + r) * stepY * sin30;

            const double w2 = stepX * 0.4;
            const double h2 = stepY * 0.25;

            // 3D Top Rhombus Points
            const QPointF topCenter(bx, by - pillarH);
            const QPointF topN(topCenter.x(), topCenter.y() - h2);
            const QPointF topE(topCenter.x() + w2, topCenter.y());
            const QPointF topS(topCenter.x(), topCenter.y() + h2);
            const QPointF topW(topCenter.x() - w2, topCenter.y());

            // Base Points
            const QPointF baseS(bx, by + h2);
            const QPointF baseW(bx - w2, by);
            const QPointF baseE(bx + w2, by);

            const QColor baseColor = weightColor(ratio);

            // Left Face (Shadowed)
            QPainterPath leftFace;
            leftFace.moveTo(topW);
            leftFace.lineTo(topS);
            leftFace.lineTo(baseS);
            leftFace.lineTo(baseW);
            leftFace.closeSubpath();
            p.fillPath(leftFace, baseColor.darker(150));
            p.setPen(QColor(20, 22, 30, 160));
            p.drawPath(leftFace);

            // Right Face (Half Shadowed)
            QPainterPath rightFace;
            rightFace.moveTo(topS);
            rightFace.lineTo(topE);
            rightFace.lineTo(baseE);
            rightFace.lineTo(baseS);
            rightFace.closeSubpath();
            p.fillPath(rightFace, baseColor.darker(120));
            p.drawPath(rightFace);

            // Top Face (Lit)
            QPainterPath topFace;
            topFace.moveTo(topN);
            topFace.lineTo(topE);
            topFace.lineTo(topS);
            topFace.lineTo(topW);
            topFace.closeSubpath();
            p.fillPath(topFace, baseColor.lighter(115));
            p.drawPath(topFace);
        }
    }
}

void QmVisualWidget::mouseMoveEvent(QMouseEvent* event) {
    if(m_size <= 0 || m_mode != QmViewMode::Heatmap2D) return;
    const int margin = 20;
    const int availW = width() - 2 * margin;
    const int availH = height() - 2 * margin - 15;
    const int side = std::max(20, std::min(availW, availH));
    const int startX = width() / 2 - side / 2;
    const int startY = margin + 15;
    const double cellSize = double(side) / double(m_size);

    const int mx = event->pos().x() - startX;
    const int my = event->pos().y() - startY;

    if(mx >= 0 && mx < side && my >= 0 && my < side) {
        const int cx = int(mx / cellSize);
        const int cy = int(my / cellSize);
        if(cx != m_hoveredX || cy != m_hoveredY) {
            m_hoveredX = cx;
            m_hoveredY = cy;
            update();
        }
    } else {
        if(m_hoveredX != -1 || m_hoveredY != -1) {
            m_hoveredX = -1;
            m_hoveredY = -1;
            update();
        }
    }
}

} // namespace sqa
