#pragma once

#include <QWidget>
#include <QPainter>
#include <QMouseEvent>
#include <QWheelEvent>
#include <vector>
#include <utility>
#include <cmath>

class PieChartWidget final : public QWidget {
public:
    explicit PieChartWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_OpaquePaintEvent);
        setMouseTracking(true);
    }
    bool isBarMode = false;
    bool isPercentage = false;
    QString normalization = "Raw values";
    QString emptyMessage = "No statistics available";

    QPointF panOffset{0, 0};
    double zoomScale{1.0};
    bool dragging{false};
    QPoint lastMousePos;

    void setData(const std::vector<std::pair<QString, int>>& newSlices) {
        slices = newSlices;
        update();
    }
    void setEmptyMessage(const QString& message) {
        emptyMessage = message;
        update();
    }
    void setBarMode(bool b) {
        isBarMode = b;
        update();
    }
    void setPercentage(bool p) {
        isPercentage = p;
        update();
    }
    void setNormalization(const QString& n) {
        normalization = n;
        update();
    }

    void mousePressEvent(QMouseEvent* e) override {
        if(e->button() == Qt::LeftButton || e->button() == Qt::MiddleButton) {
            dragging = true;
            lastMousePos = e->pos();
            setCursor(Qt::ClosedHandCursor);
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if(dragging) {
            panOffset += (e->pos() - lastMousePos);
            lastMousePos = e->pos();
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if(e->button() == Qt::LeftButton || e->button() == Qt::MiddleButton) {
            dragging = false;
            setCursor(Qt::ArrowCursor);
        }
    }
    void wheelEvent(QWheelEvent* e) override {
        const double factor = e->angleDelta().y() > 0 ? 1.15 : (1.0 / 1.15);
        const double newScale = qBound(0.2, zoomScale * factor, 8.0);
        const QPointF mousePos = e->position();
        panOffset = mousePos - (mousePos - panOffset) * (newScale / zoomScale);
        zoomScale = newScale;
        update();
    }
    void mouseDoubleClickEvent(QMouseEvent*) override {
        panOffset = {0, 0};
        zoomScale = 1.0;
        update();
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(0, 0, 0));
        p.setRenderHint(QPainter::Antialiasing, true);

        int total = 0;
        for(const auto& s : slices) total += s.second;
        if(slices.empty() || total <= 0) {
            p.setPen(QColor(150, 150, 150));
            p.drawText(rect(), Qt::AlignCenter, emptyMessage);
            return;
        }

        p.save();
        p.translate(panOffset);
        p.scale(zoomScale, zoomScale);

        static const std::vector<QColor> colors = {
            QColor(160, 40, 40),    // red/brown
            QColor(130, 220, 50),   // light green
            QColor(30, 200, 150),   // cyan/teal
            QColor(20, 20, 180),    // dark blue
            QColor(240, 130, 30),   // orange
            QColor(150, 40, 200),   // purple
            QColor(220, 200, 40),   // yellow
            QColor(0, 150, 220),    // light blue
            QColor(180, 80, 50)     // rust
        };

        if(isBarMode) {
            int maxVal = 0;
            for(const auto& s : slices) maxVal = qMax(maxVal, s.second);
            const int baselineX = 85;
            p.setPen(QPen(QColor(19, 112, 217), 1.5));
            p.drawLine(baselineX, 8, baselineX, height() - 8);

            const int count = int(slices.size());
            const int availableH = height() - 30;
            const int barH = qBound(16, (availableH - count * 4) / qMax(1, count), 45);
            const int barGap = 4;
            const int maxBarW = width() - baselineX - 25;

            for(std::size_t i = 0; i < slices.size(); ++i) {
                const auto& slice = slices[i];
                const int y = 15 + int(i) * (barH + barGap);
                const int bw = maxVal > 0 ? int(double(slice.second) / maxVal * maxBarW) : 0;
                const QColor color = colors[i % colors.size()];

                p.setPen(QColor(230, 230, 230));
                QFont lf = p.font();
                lf.setPointSize(9);
                lf.setBold(false);
                p.setFont(lf);
                p.drawText(QRect(4, y, baselineX - 8, barH), Qt::AlignRight | Qt::AlignVCenter, slice.first);

                if(bw > 0) {
                    p.fillRect(QRect(baselineX + 1, y, bw, barH), color);
                }

                p.setPen(Qt::white);
                QFont vf = p.font();
                vf.setPointSize(9);
                vf.setBold(true);
                p.setFont(vf);
                const QString valStr = isPercentage ? QString("%1%").arg(double(slice.second) * 100.0 / total, 0, 'f', 1)
                                                    : QString::number(slice.second);
                p.drawText(QRect(baselineX + 8, y, qMax(80, bw), barH), Qt::AlignLeft | Qt::AlignVCenter, valStr);
            }
            p.restore();
            return;
        }

        const int side = qMin(width(), height());
        const int margin = 45;
        const int radius = qMax(20, (side - margin * 2) / 2);
        const QPoint center = rect().center();
        const QRectF pieRect(center.x() - radius, center.y() - radius, radius * 2, radius * 2);

        const double pi = 3.14159265358979323846;
        double currentAngle = 90.0;
        for(std::size_t i = 0; i < slices.size(); ++i) {
            const auto& slice = slices[i];
            const double spanAngle = (double(slice.second) / total) * 360.0;
            const QColor color = colors[i % colors.size()];

            p.setPen(QPen(QColor(0, 0, 0), 1.0));
            p.setBrush(color);
            p.drawPie(pieRect, int(currentAngle * 16), int(-spanAngle * 16));

            const double midAngleDeg = currentAngle - spanAngle / 2.0;
            const double midAngleRad = midAngleDeg * pi / 180.0;

            if(spanAngle > 10.0) {
                const double innerR = radius * 0.65;
                const double countX = center.x() + innerR * std::cos(midAngleRad);
                const double countY = center.y() - innerR * std::sin(midAngleRad);
                p.setPen(Qt::white);
                QFont f = p.font();
                f.setPointSize(9);
                f.setBold(true);
                p.setFont(f);
                const QString countStr = isPercentage ? QString("%1%").arg(double(slice.second) * 100.0 / total, 0, 'f', 1)
                                                      : QString::number(slice.second);
                p.drawText(QRectF(countX - 30, countY - 12, 60, 24), Qt::AlignCenter, countStr);
            }

            const double outerR = radius + 18;
            const double labelX = center.x() + outerR * std::cos(midAngleRad);
            const double labelY = center.y() - outerR * std::sin(midAngleRad);
            p.setPen(QColor(230, 230, 230));
            QFont f = p.font();
            f.setPointSize(9);
            f.setBold(false);
            p.setFont(f);
            p.drawText(QRectF(labelX - 40, labelY - 10, 80, 20), Qt::AlignCenter, slice.first);

            currentAngle -= spanAngle;
        }
        p.restore();
    }
private:
    std::vector<std::pair<QString, int>> slices;
};
