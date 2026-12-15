#include "hrd_buffer_widget.h"
#include <QPainter>
#include <QPainterPath>
#include <QMouseEvent>
#include <QToolTip>
#include <algorithm>
#include <numeric>
#include <cmath>

namespace sqa {

std::vector<HrdFrameTimeline> HrdCalculator::computeTimeline(
    const std::vector<std::int64_t>& frameBytes,
    const std::vector<int>& codingTypes,
    const std::vector<int>& displayOrders,
    double frameRateFps,
    std::int64_t bbvBufferSizeBits,
    std::int64_t bbvDelayTicks) {
    std::vector<HrdFrameTimeline> timeline;
    if(frameBytes.empty()) return timeline;

    const std::size_t n = frameBytes.size();
    timeline.resize(n);

    const double fps = frameRateFps > 0.0 ? frameRateFps : 25.0;
    const double frameInterval = 1.0 / fps;

    std::int64_t totalBits = 0;
    for(std::size_t i = 0; i < n; ++i) {
        totalBits += frameBytes[i] * 8;
    }

    const double duration = n * frameInterval;
    const double rBitsPerSec = duration > 0.0 ? (double(totalBits) / duration) : 1000000.0;

    double initialDelaySec = (bbvDelayTicks > 0) ? (double(bbvDelayTicks) / 90000.0) : (2.0 * frameInterval);
    if(initialDelaySec <= 0.0) initialDelaySec = 2.0 * frameInterval;

    std::int64_t bufferCap = bbvBufferSizeBits;
    if(bufferCap <= 0) {
        bufferCap = std::max<std::int64_t>(std::int64_t(rBitsPerSec * 1.5), 1024 * 1024);
    }

    double currentArrival = 0.0;
    std::int64_t consumedBitsBefore = 0;

    for(std::size_t i = 0; i < n; ++i) {
        auto& item = timeline[i];
        item.decodeIndex = i;
        item.displayIndex = (i < displayOrders.size()) ? displayOrders[i] : int(i);
        item.poc = item.displayIndex;
        item.codingType = (i < codingTypes.size()) ? codingTypes[i] : 1;
        item.bits = frameBytes[i] * 8;

        item.initialArrivalTime = currentArrival;
        const double transTime = double(item.bits) / rBitsPerSec;
        item.finalArrivalTime = item.initialArrivalTime + transTime;
        currentArrival = item.finalArrivalTime;

        item.nominalRemovalTime = initialDelaySec + double(i) * frameInterval;
        item.removalTime = std::max(item.nominalRemovalTime, item.finalArrivalTime);
        item.dpbOutputTime = initialDelaySec + double(item.displayIndex) * frameInterval;

        const double bitsArrivedByRemoval = std::min<double>(double(totalBits), item.removalTime * rBitsPerSec);
        const std::int64_t arrivedInt = std::int64_t(bitsArrivedByRemoval);
        item.bufferFullnessBits = std::max<std::int64_t>(0, arrivedInt - consumedBitsBefore);

        item.fullnessPercentage = std::clamp((double(item.bufferFullnessBits) / double(bufferCap)) * 100.0, 0.0, 150.0);
        item.underflow = (item.bufferFullnessBits < item.bits);
        item.overflow = (item.bufferFullnessBits > bufferCap);

        consumedBitsBefore += item.bits;
    }

    return timeline;
}

// ----------------------------------------------------------------------------
// HrdBufferWidget implementation
// ----------------------------------------------------------------------------
HrdBufferWidget::HrdBufferWidget(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setMinimumHeight(120);
    setStyleSheet("background-color: #1a1c23; border: 1px solid #363b4a; border-radius: 4px;");
}

void HrdBufferWidget::setTimeline(const std::vector<HrdFrameTimeline>& timeline, std::int64_t bufferCapacityBits, int selectedIndex) {
    m_timeline = timeline;
    m_bufferCapacityBits = bufferCapacityBits > 0 ? bufferCapacityBits : (1024 * 1024);
    m_selectedIndex = selectedIndex;
    update();
}

void HrdBufferWidget::setSelectedIndex(int index) {
    if(m_selectedIndex != index) {
        m_selectedIndex = index;
        update();
    }
}

void HrdBufferWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), QColor(26, 28, 35));

    if(m_timeline.empty()) {
        p.setPen(QColor(140, 145, 160));
        p.drawText(rect(), Qt::AlignCenter, "HRD Buffer Model: No timeline data available");
        return;
    }

    const int leftPad = 45;
    const int rightPad = 20;
    const int topPad = 25;
    const int bottomPad = 25;
    const int chartW = width() - leftPad - rightPad;
    const int chartH = height() - topPad - bottomPad;

    if(chartW <= 10 || chartH <= 10) return;

    // Grid lines and Y-axis labels (0%, 50%, 100%)
    p.setPen(QPen(QColor(60, 65, 80), 1.0, Qt::DashLine));
    const int y100 = topPad;
    const int y50 = topPad + chartH / 2;
    const int y0 = topPad + chartH;

    p.drawLine(leftPad, y100, leftPad + chartW, y100);
    p.drawLine(leftPad, y50, leftPad + chartW, y50);
    p.drawLine(leftPad, y0, leftPad + chartW, y0);

    QFont smallFont = p.font();
    smallFont.setPointSize(8);
    p.setFont(smallFont);
    p.setPen(QColor(220, 80, 80));
    p.drawText(8, y100 + 4, "100%");
    p.setPen(QColor(160, 165, 180));
    p.drawText(8, y50 + 4, " 50%");
    p.setPen(QColor(100, 105, 120));
    p.drawText(8, y0 + 4, "  0%");

    // Title / Legend at top
    p.setPen(QColor(200, 205, 220));
    QFont titleFont = p.font();
    titleFont.setBold(true);
    titleFont.setPointSize(9);
    p.setFont(titleFont);
    p.drawText(leftPad, 16, "BBV Buffer Fullness Timeline & Dynamic Watermark (Leaky Bucket)");

    const std::size_t n = m_timeline.size();
    const double barStep = double(chartW) / double(n);

    QPainterPath curvePath;
    bool pathStarted = false;

    for(std::size_t i = 0; i < n; ++i) {
        const auto& item = m_timeline[i];
        const double cx = leftPad + (i + 0.5) * barStep;
        const double normH = std::clamp(item.fullnessPercentage / 100.0, 0.0, 1.2);
        const double barH = normH * chartH;
        const double barY = (topPad + chartH) - barH;

        if(!pathStarted) {
            curvePath.moveTo(cx, barY);
            pathStarted = true;
        } else {
            curvePath.lineTo(cx, barY);
        }

        // Draw vertical pillar
        QColor barColor(19, 112, 217, 180); // Default Blue (P frame)
        if(item.codingType == 1) barColor = QColor(180, 100, 255, 200); // Purple (I frame)
        else if(item.codingType == 3) barColor = QColor(50, 220, 50, 180); // Green (B frame)

        if(item.overflow) barColor = QColor(240, 50, 50, 220); // Overflow red
        else if(item.underflow) barColor = QColor(245, 140, 30, 220); // Underflow orange

        const int barW = std::max(2, int(barStep * 0.7));
        p.fillRect(QRectF(cx - barW / 2.0, barY, barW, barH), barColor);

        // Highlight selected or hovered frame
        if(int(i) == m_selectedIndex || int(i) == m_hoveredIndex) {
            p.save();
            p.setPen(QPen(QColor(245, 235, 35), 2.0)); // Yellow highlight
            p.drawRect(QRectF(cx - barW / 2.0 - 1, barY - 1, barW + 2, barH + 2));

            // Tooltip bubble above pillar
            const QString bubbleText = QString("#%1: %2% (%3 kB)")
                .arg(i).arg(QString::number(item.fullnessPercentage, 'f', 1))
                .arg(item.bufferFullnessBits / 8192);
            QFont bubbleFont = p.font();
            bubbleFont.setPointSize(8);
            bubbleFont.setBold(true);
            p.setFont(bubbleFont);
            const int textW = p.fontMetrics().horizontalAdvance(bubbleText) + 8;
            const int bubbleY = std::max(2, int(barY - 18));
            p.setBrush(QColor(30, 35, 45, 230));
            p.setPen(QColor(245, 235, 35));
            p.drawRoundedRect(cx - textW / 2.0, bubbleY, textW, 16, 3, 3);
            p.drawText(QRectF(cx - textW / 2.0, bubbleY, textW, 16), Qt::AlignCenter, bubbleText);
            p.restore();
        }
    }

    // Draw connecting curve
    p.setPen(QPen(QColor(0, 210, 230, 190), 1.5)); // Cyan curve
    p.drawPath(curvePath);
}

void HrdBufferWidget::mousePressEvent(QMouseEvent* event) {
    if(m_timeline.empty()) return;
    const int leftPad = 45;
    const int chartW = width() - leftPad - 20;
    if(chartW <= 0) return;

    const int mx = event->pos().x();
    if(mx >= leftPad && mx <= leftPad + chartW) {
        const double relX = double(mx - leftPad) / double(chartW);
        const int idx = std::clamp(int(relX * m_timeline.size()), 0, int(m_timeline.size() - 1));
        m_selectedIndex = idx;
        emit frameSelected(idx);
        update();
    }
}

void HrdBufferWidget::mouseMoveEvent(QMouseEvent* event) {
    if(m_timeline.empty()) return;
    const int leftPad = 45;
    const int chartW = width() - leftPad - 20;
    if(chartW <= 0) return;

    const int mx = event->pos().x();
    if(mx >= leftPad && mx <= leftPad + chartW) {
        const double relX = double(mx - leftPad) / double(chartW);
        const int idx = std::clamp(int(relX * m_timeline.size()), 0, int(m_timeline.size() - 1));
        if(m_hoveredIndex != idx) {
            m_hoveredIndex = idx;
            update();
        }
    } else {
        if(m_hoveredIndex != -1) {
            m_hoveredIndex = -1;
            update();
        }
    }
}

} // namespace sqa
