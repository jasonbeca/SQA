#pragma once

#include <QDialog>
#include <QWidget>
#include <QImage>
#include <QPainter>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QSlider>
#include <vector>
#include <cmath>
#include "decoded_picture_view.h"

namespace sqa {

enum class DiffDisplayMode {
    SideBySide,
    SplitWipe,
    Heatmap
};

class DiffViewportWidget : public QWidget {
    Q_OBJECT
public:
    explicit DiffViewportWidget(QWidget* parent = nullptr);

    void setData(const QImage& decImg, const QImage& refImg,
                 const std::vector<unsigned>& decY, const std::vector<unsigned>& refY,
                 int w, int h, unsigned bitDepth,
                 const QVector<DecodedBlockView>* blocks = nullptr);

    void setDisplayMode(DiffDisplayMode mode);
    void setAmplification(int amp);
    void setShowGrid(bool show);
    void setSplitRatio(double ratio);

    void resetZoom();

signals:
    void pixelHovered(int x, int y, int decVal, int refVal, int diffVal);
    void zoomChanged(double zoom);
    void panChanged(QPoint pan);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void generateHeatmap();
    static QRgb turboColormap(int value);

    QImage m_decImage;
    QImage m_refImage;
    QImage m_heatmapImage;
    std::vector<unsigned> m_decY;
    std::vector<unsigned> m_refY;
    int m_width{0};
    int m_height{0};
    unsigned m_bitDepth{8};
    const QVector<DecodedBlockView>* m_blocks{nullptr};

    DiffDisplayMode m_mode{DiffDisplayMode::SideBySide};
    int m_amplification{1};
    bool m_showGrid{true};
    double m_splitRatio{0.5};

    // Zoom & Pan state
    double m_zoom{1.0};
    QPoint m_pan{0, 0};
    bool m_dragging{false};
    QPoint m_lastMousePos;
    bool m_draggingSplit{false};
};

class DiffViewDialog : public QDialog {
    Q_OBJECT
public:
    explicit DiffViewDialog(QWidget* parent = nullptr);

    void setFrameData(const QString& frameTitle,
                      const QImage& decImg, const QImage& refImg,
                      const std::vector<unsigned>& decY, const std::vector<unsigned>& refY,
                      int w, int h, unsigned bitDepth,
                      double psnrY, double ssimY,
                      const QVector<DecodedBlockView>* blocks = nullptr);

private slots:
    void onModeChanged(int index);
    void onAmpChanged(int index);
    void onGridToggled(bool checked);
    void onPixelHovered(int x, int y, int decVal, int refVal, int diffVal);

private:
    DiffViewportWidget* m_viewport{nullptr};
    QComboBox* m_modeCombo{nullptr};
    QComboBox* m_ampCombo{nullptr};
    QCheckBox* m_gridCheck{nullptr};
    QSlider* m_splitSlider{nullptr};
    QLabel* m_statusLabel{nullptr};
    QLabel* m_metricBadge{nullptr};
    double m_psnrY{0.0};
    double m_ssimY{0.0};
    double m_mae{0.0};
};

} // namespace sqa
