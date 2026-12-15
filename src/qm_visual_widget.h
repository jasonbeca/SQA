#pragma once

#include <QWidget>
#include <vector>
#include <QColor>

namespace sqa {

enum class QmViewMode {
    TableOnly,
    Heatmap2D,
    Topology3D
};

class QmVisualWidget : public QWidget {
    Q_OBJECT
public:
    explicit QmVisualWidget(QWidget* parent = nullptr);

    void setMatrix(const std::vector<unsigned>& matrix, int size);
    void setViewMode(QmViewMode mode);
    static QColor weightColor(double ratio);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    void paint2DHeatmap(QPainter& p);
    void paint3DTopology(QPainter& p);

    std::vector<unsigned> m_matrix;
    int m_size{4};
    QmViewMode m_mode{QmViewMode::Heatmap2D};
    int m_hoveredX{-1};
    int m_hoveredY{-1};
};

} // namespace sqa
