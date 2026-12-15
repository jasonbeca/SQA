#include "diff_view_dialog.h"
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QToolBar>
#include <QPushButton>
#include <QPainterPath>
#include <algorithm>
#include <numeric>

namespace sqa {

// Turbo-style colormap for intuitive cold-to-hot residual visualization
QRgb DiffViewportWidget::turboColormap(int val) {
    const int v = std::clamp(val, 0, 255);
    if(v == 0) return qRgb(15, 18, 30); // Pure match, dark cool slate
    if(v < 48) {
        // Deep blue to cyan
        const int r = 0;
        const int g = (v * 200) / 48;
        const int b = 160 + (v * 95) / 48;
        return qRgb(r, g, b);
    } else if(v < 112) {
        // Cyan to bright green
        const int r = 0;
        const int g = 200 + ((v - 48) * 55) / 64;
        const int b = 255 - ((v - 48) * 220) / 64;
        return qRgb(r, g, b);
    } else if(v < 176) {
        // Green to bright yellow
        const int r = ((v - 112) * 255) / 64;
        const int g = 255;
        const int b = 35 - ((v - 112) * 35) / 64;
        return qRgb(r, g, b);
    } else {
        // Yellow to vivid red/crimson
        const int r = 255;
        const int g = 255 - ((v - 176) * 225) / 79;
        const int b = 0;
        return qRgb(r, g, b);
    }
}

DiffViewportWidget::DiffViewportWidget(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setStyleSheet("background-color: #1e1e1e;");
}

void DiffViewportWidget::setData(const QImage& decImg, const QImage& refImg,
                                 const std::vector<unsigned>& decY, const std::vector<unsigned>& refY,
                                 int w, int h, unsigned bitDepth,
                                 const QVector<DecodedBlockView>* blocks) {
    m_decImage = decImg;
    m_refImage = refImg;
    m_decY = decY;
    m_refY = refY;
    m_width = w;
    m_height = h;
    m_bitDepth = bitDepth > 0 ? bitDepth : 8;
    m_blocks = blocks;

    generateHeatmap();
    resetZoom();
    update();
}

void DiffViewportWidget::setDisplayMode(DiffDisplayMode mode) {
    m_mode = mode;
    update();
}

void DiffViewportWidget::setAmplification(int amp) {
    if(m_amplification != amp && amp >= 1) {
        m_amplification = amp;
        generateHeatmap();
        update();
    }
}

void DiffViewportWidget::setShowGrid(bool show) {
    m_showGrid = show;
    update();
}

void DiffViewportWidget::setSplitRatio(double ratio) {
    m_splitRatio = std::clamp(ratio, 0.05, 0.95);
    update();
}

void DiffViewportWidget::resetZoom() {
    if(m_width <= 0 || m_height <= 0 || width() <= 0 || height() <= 0) return;
    const double availW = (m_mode == DiffDisplayMode::SideBySide) ? (width() / 2.0 - 10.0) : (width() - 10.0);
    const double availH = height() - 10.0;
    const double fitScale = std::min(availW / double(m_width), availH / double(m_height));
    m_zoom = std::clamp(fitScale, 0.05, 10.0);
    m_pan = QPoint(0, 0);
}

void DiffViewportWidget::generateHeatmap() {
    if(m_width <= 0 || m_height <= 0 || m_decY.size() != m_refY.size() || m_decY.size() != std::size_t(m_width * m_height)) {
        m_heatmapImage = QImage();
        return;
    }

    m_heatmapImage = QImage(m_width, m_height, QImage::Format_RGB32);
    for(int y = 0; y < m_height; ++y) {
        QRgb* scanLine = reinterpret_cast<QRgb*>(m_heatmapImage.scanLine(y));
        const int rowOffset = y * m_width;
        for(int x = 0; x < m_width; ++x) {
            const int diff = std::abs(int(m_decY[rowOffset + x]) - int(m_refY[rowOffset + x]));
            const int scaled = std::min(255, diff * m_amplification);
            scanLine[x] = turboColormap(scaled);
        }
    }
}

void DiffViewportWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if(m_zoom <= 1.0) resetZoom();
}

void DiffViewportWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.fillRect(rect(), QColor(25, 27, 34));

    if(m_width <= 0 || m_height <= 0 || m_decImage.isNull()) {
        p.setPen(QColor(150, 150, 150));
        p.drawText(rect(), Qt::AlignCenter, "No comparison data loaded.\nPlease load a reference YUV file via YUVDiff menu.");
        return;
    }

    p.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 1.0);

    const int imgScaledW = int(m_width * m_zoom);
    const int imgScaledH = int(m_height * m_zoom);

    auto drawBlockGrid = [&](const QRect& targetRect) {
        if(!m_showGrid || !m_blocks) return;
        p.save();
        p.setClipRect(targetRect);
        p.setPen(QPen(QColor(19, 112, 217, 160), 1.0)); // Block Grid (#1370d9)
        for(const auto& b : *m_blocks) {
            const int bx = targetRect.x() + int(b.geometry.x() * m_zoom);
            const int by = targetRect.y() + int(b.geometry.y() * m_zoom);
            const int bw = int(b.geometry.width() * m_zoom);
            const int bh = int(b.geometry.height() * m_zoom);
            p.drawRect(bx, by, bw, bh);
        }
        p.restore();
    };

    if(m_mode == DiffDisplayMode::SideBySide) {
        const int halfW = width() / 2;
        const int leftTargetX = halfW / 2 - imgScaledW / 2 + m_pan.x();
        const int leftTargetY = height() / 2 - imgScaledH / 2 + m_pan.y();
        const QRect leftRect(leftTargetX, leftTargetY, imgScaledW, imgScaledH);

        const int rightTargetX = halfW + halfW / 2 - imgScaledW / 2 + m_pan.x();
        const int rightTargetY = leftTargetY;
        const QRect rightRect(rightTargetX, rightTargetY, imgScaledW, imgScaledH);

        // Divider line
        p.setPen(QPen(QColor(50, 54, 65), 2.0));
        p.drawLine(halfW, 0, halfW, height());

        // Draw Decoded on Left
        p.drawImage(leftRect, m_decImage);
        drawBlockGrid(leftRect);

        // Draw Reference on Right
        if(!m_refImage.isNull()) p.drawImage(rightRect, m_refImage);
        else p.drawImage(rightRect, m_heatmapImage);
        drawBlockGrid(rightRect);

        // Header labels
        p.setPen(QColor(220, 220, 220));
        QFont f = p.font(); f.setBold(true); p.setFont(f);
        p.drawText(20, 30, "Decoded Bitstream Frame (SQA)");
        p.drawText(halfW + 20, 30, !m_refImage.isNull() ? "Reference YUV Frame (Original/CModel)" : "Difference Heatmap");

    } else if(m_mode == DiffDisplayMode::SplitWipe) {
        const int targetX = width() / 2 - imgScaledW / 2 + m_pan.x();
        const int targetY = height() / 2 - imgScaledH / 2 + m_pan.y();
        const QRect fullRect(targetX, targetY, imgScaledW, imgScaledH);

        const int splitScreenX = int(width() * m_splitRatio);

        // Draw Left part (Decoded)
        p.save();
        p.setClipRect(0, 0, splitScreenX, height());
        p.drawImage(fullRect, m_decImage);
        drawBlockGrid(fullRect);
        p.restore();

        // Draw Right part (Reference or Heatmap)
        p.save();
        p.setClipRect(splitScreenX, 0, width() - splitScreenX, height());
        p.drawImage(fullRect, !m_refImage.isNull() ? m_refImage : m_heatmapImage);
        drawBlockGrid(fullRect);
        p.restore();

        // Wipe splitter line
        p.setPen(QPen(QColor(0, 210, 230), 2.0)); // Cyan
        p.drawLine(splitScreenX, 0, splitScreenX, height());

        // Splitter handle
        p.setBrush(QColor(0, 210, 230));
        p.drawEllipse(QPoint(splitScreenX, height() / 2), 6, 6);

        p.setPen(QColor(220, 220, 220));
        QFont f = p.font(); f.setBold(true); p.setFont(f);
        p.drawText(20, 30, "Decoded (Left) / Reference (Right) Wipe");

    } else { // Heatmap
        const int targetX = width() / 2 - imgScaledW / 2 + m_pan.x();
        const int targetY = height() / 2 - imgScaledH / 2 + m_pan.y();
        const QRect targetRect(targetX, targetY, imgScaledW, imgScaledH);

        p.drawImage(targetRect, m_heatmapImage);
        drawBlockGrid(targetRect);

        p.setPen(QColor(220, 220, 220));
        QFont f = p.font(); f.setBold(true); p.setFont(f);
        p.drawText(20, 30, QString("Residual Heatmap (|Dec - Ref| × %1)").arg(m_amplification));

        // Draw color legend bar at bottom right
        const int barW = 180, barH = 14;
        const int barX = width() - barW - 30, barY = height() - barH - 30;
        for(int i = 0; i < barW; ++i) {
            const int val = (i * 255) / barW;
            p.setPen(turboColormap(val));
            p.drawLine(barX + i, barY, barX + i, barY + barH);
        }
        p.setPen(QColor(180, 180, 180));
        p.drawRect(barX, barY, barW, barH);
        QFont smallF = p.font(); smallF.setBold(false); smallF.setPointSize(9); p.setFont(smallF);
        p.drawText(barX, barY - 4, "0");
        p.drawText(barX + barW / 2 - 10, barY - 4, QString::number(128 / m_amplification));
        p.drawText(barX + barW - 15, barY - 4, QString::number(255 / m_amplification));
    }
}

void DiffViewportWidget::mousePressEvent(QMouseEvent* event) {
    if(event->button() == Qt::LeftButton) {
        if(m_mode == DiffDisplayMode::SplitWipe) {
            const int splitScreenX = int(width() * m_splitRatio);
            if(std::abs(event->pos().x() - splitScreenX) < 15) {
                m_draggingSplit = true;
                return;
            }
        }
        m_dragging = true;
        m_lastMousePos = event->pos();
    }
}

void DiffViewportWidget::mouseMoveEvent(QMouseEvent* event) {
    if(m_draggingSplit) {
        m_splitRatio = std::clamp(double(event->pos().x()) / double(width()), 0.05, 0.95);
        update();
        return;
    }
    if(m_dragging) {
        const QPoint delta = event->pos() - m_lastMousePos;
        m_pan += delta;
        m_lastMousePos = event->pos();
        emit panChanged(m_pan);
        update();
        return;
    }

    // Inspect hovered pixel coordinates
    int pixelX = -1, pixelY = -1;
    const int imgScaledW = int(m_width * m_zoom);
    const int imgScaledH = int(m_height * m_zoom);

    if(m_mode == DiffDisplayMode::SideBySide) {
        const int halfW = width() / 2;
        int targetX = halfW / 2 - imgScaledW / 2 + m_pan.x();
        if(event->pos().x() >= halfW) targetX = halfW + halfW / 2 - imgScaledW / 2 + m_pan.x();
        const int targetY = height() / 2 - imgScaledH / 2 + m_pan.y();
        pixelX = int((event->pos().x() - targetX) / m_zoom);
        pixelY = int((event->pos().y() - targetY) / m_zoom);
    } else {
        const int targetX = width() / 2 - imgScaledW / 2 + m_pan.x();
        const int targetY = height() / 2 - imgScaledH / 2 + m_pan.y();
        pixelX = int((event->pos().x() - targetX) / m_zoom);
        pixelY = int((event->pos().y() - targetY) / m_zoom);
    }

    if(pixelX >= 0 && pixelX < m_width && pixelY >= 0 && pixelY < m_height) {
        const std::size_t idx = std::size_t(pixelY * m_width + pixelX);
        const int decVal = idx < m_decY.size() ? int(m_decY[idx]) : 0;
        const int refVal = idx < m_refY.size() ? int(m_refY[idx]) : 0;
        const int diffVal = std::abs(decVal - refVal);
        emit pixelHovered(pixelX, pixelY, decVal, refVal, diffVal);
    } else {
        emit pixelHovered(-1, -1, 0, 0, 0);
    }
}

void DiffViewportWidget::mouseReleaseEvent(QMouseEvent* event) {
    if(event->button() == Qt::LeftButton) {
        m_dragging = false;
        m_draggingSplit = false;
    }
}

void DiffViewportWidget::wheelEvent(QWheelEvent* event) {
    const double numDegrees = event->angleDelta().y() / 8.0;
    const double numSteps = numDegrees / 15.0;
    const double factor = std::pow(1.15, numSteps);
    const double newZoom = std::clamp(m_zoom * factor, 0.05, 16.0);
    if(newZoom != m_zoom) {
        m_zoom = newZoom;
        emit zoomChanged(m_zoom);
        update();
    }
    event->accept();
}

// ----------------------------------------------------------------------------
// DiffViewDialog implementation
// ----------------------------------------------------------------------------
DiffViewDialog::DiffViewDialog(QWidget* parent)
    : QDialog(parent) {
    setWindowTitle("Visual Difference & Distortion Analyzer (Diff Mode)");
    resize(1200, 750);
    setStyleSheet("QDialog { background-color: #242730; color: #e0e0e0; font-family: 'Segoe UI', sans-serif; }");

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(6, 6, 6, 6);
    mainLayout->setSpacing(6);

    // Toolbar
    auto* toolBar = new QToolBar(this);
    toolBar->setStyleSheet("QToolBar { background-color: #2b2e3b; border: 1px solid #3c404f; border-radius: 4px; padding: 4px; } "
                           "QLabel { color: #cfd4dc; font-weight: bold; margin-left: 8px; margin-right: 4px; } "
                           "QComboBox { background-color: #1a1c23; color: #ffffff; border: 1px solid #4a4f63; border-radius: 3px; padding: 3px 8px; min-width: 110px; } "
                           "QCheckBox { color: #cfd4dc; margin-left: 12px; }");

    toolBar->addWidget(new QLabel("Comparison Mode:", this));
    m_modeCombo = new QComboBox(this);
    m_modeCombo->addItems({"Side-by-Side (Dual)", "Split Screen (Wipe)", "Residual Heatmap"});
    toolBar->addWidget(m_modeCombo);
    connect(m_modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &DiffViewDialog::onModeChanged);

    toolBar->addWidget(new QLabel("Heatmap Amplification:", this));
    m_ampCombo = new QComboBox(this);
    m_ampCombo->addItems({"1x (Actual)", "2x", "4x", "8x", "16x", "32x"});
    m_ampCombo->setCurrentIndex(2); // Default 4x
    toolBar->addWidget(m_ampCombo);
    connect(m_ampCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &DiffViewDialog::onAmpChanged);

    m_gridCheck = new QCheckBox("Overlay CU Grid", this);
    m_gridCheck->setChecked(true);
    toolBar->addWidget(m_gridCheck);
    connect(m_gridCheck, &QCheckBox::toggled, this, &DiffViewDialog::onGridToggled);

    auto* resetZoomBtn = new QPushButton("Reset View", this);
    resetZoomBtn->setStyleSheet("background-color: #3b4254; color: white; border: 1px solid #5a6480; border-radius: 3px; padding: 4px 10px; margin-left: 12px;");
    toolBar->addWidget(resetZoomBtn);

    // Quality Metric Badge
    m_metricBadge = new QLabel(this);
    m_metricBadge->setStyleSheet("background-color: #1b3a2f; color: #32dc32; border: 1px solid #287a4c; border-radius: 4px; font-weight: bold; padding: 4px 10px; margin-left: 20px;");
    m_metricBadge->setText("PSNR: N/A | SSIM: N/A");
    toolBar->addWidget(m_metricBadge);

    mainLayout->addWidget(toolBar);

    // Viewport
    m_viewport = new DiffViewportWidget(this);
    m_viewport->setAmplification(4);
    mainLayout->addWidget(m_viewport, 1);
    connect(resetZoomBtn, &QPushButton::clicked, m_viewport, &DiffViewportWidget::resetZoom);
    connect(m_viewport, &DiffViewportWidget::pixelHovered, this, &DiffViewDialog::onPixelHovered);

    // Status bar at bottom
    m_statusLabel = new QLabel("Hover over any pixel to inspect sample values and delta difference.", this);
    m_statusLabel->setStyleSheet("background-color: #1c1e24; color: #a0a6b5; padding: 6px 12px; border-radius: 3px; font-size: 11px;");
    mainLayout->addWidget(m_statusLabel);
}

void DiffViewDialog::setFrameData(const QString& frameTitle,
                                  const QImage& decImg, const QImage& refImg,
                                  const std::vector<unsigned>& decY, const std::vector<unsigned>& refY,
                                  int w, int h, unsigned bitDepth,
                                  double psnrY, double ssimY,
                                  const QVector<DecodedBlockView>* blocks) {
    setWindowTitle(QString("Visual Difference & Distortion Analyzer — %1").arg(frameTitle));
    m_psnrY = psnrY;
    m_ssimY = ssimY;

    // Calculate MAE (Mean Absolute Error)
    double sumDiff = 0.0;
    if(!decY.empty() && decY.size() == refY.size()) {
        for(std::size_t i = 0; i < decY.size(); ++i) {
            sumDiff += std::abs(int(decY[i]) - int(refY[i]));
        }
        m_mae = sumDiff / double(decY.size());
    } else {
        m_mae = 0.0;
    }

    m_metricBadge->setText(QString("PSNR Y: %1 dB  |  SSIM Y: %2  |  MAE: %3")
                               .arg(m_psnrY > 0 ? QString::number(m_psnrY, 'f', 2) : "N/A")
                               .arg(m_ssimY > 0 ? QString::number(m_ssimY, 'f', 4) : "N/A")
                               .arg(QString::number(m_mae, 'f', 2)));

    m_viewport->setData(decImg, refImg, decY, refY, w, h, bitDepth, blocks);
}

void DiffViewDialog::onModeChanged(int index) {
    if(index == 0) m_viewport->setDisplayMode(DiffDisplayMode::SideBySide);
    else if(index == 1) m_viewport->setDisplayMode(DiffDisplayMode::SplitWipe);
    else m_viewport->setDisplayMode(DiffDisplayMode::Heatmap);
}

void DiffViewDialog::onAmpChanged(int index) {
    const int amps[] = {1, 2, 4, 8, 16, 32};
    if(index >= 0 && index < 6) {
        m_viewport->setAmplification(amps[index]);
    }
}

void DiffViewDialog::onGridToggled(bool checked) {
    m_viewport->setShowGrid(checked);
}

void DiffViewDialog::onPixelHovered(int x, int y, int decVal, int refVal, int diffVal) {
    if(x < 0 || y < 0) {
        m_statusLabel->setText(QString("Hover over any pixel to inspect sample values.  (Overall Frame PSNR Y: %1 dB, SSIM Y: %2, MAE: %3)")
                                   .arg(m_psnrY > 0 ? QString::number(m_psnrY, 'f', 2) : "N/A")
                                   .arg(m_ssimY > 0 ? QString::number(m_ssimY, 'f', 4) : "N/A")
                                   .arg(QString::number(m_mae, 'f', 2)));
    } else {
        m_statusLabel->setText(QString("Sample Pos: (%1, %2)  |  Decoded Y: %3  |  Reference Y: %4  |  Absolute Error (|Δ|): %5  |  Amplified (%6x): %7")
                                   .arg(x).arg(y).arg(decVal).arg(refVal).arg(diffVal)
                                   .arg(m_ampCombo ? m_ampCombo->currentText() : "4x")
                                   .arg(std::min(255, diffVal * (m_ampCombo ? (1 << m_ampCombo->currentIndex()) : 4))));
    }
}

} // namespace sqa
