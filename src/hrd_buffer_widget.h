#pragma once

#include <QWidget>
#include <vector>
#include <QString>
#include <cstdint>

namespace sqa {

struct HrdFrameTimeline {
    std::size_t decodeIndex{0};
    int displayIndex{0};
    int poc{0};
    int codingType{1}; // 1: I, 2: P, 3: B
    std::int64_t bits{0};
    double initialArrivalTime{0.0}; // seconds
    double finalArrivalTime{0.0};   // seconds
    double nominalRemovalTime{0.0}; // seconds
    double removalTime{0.0};        // seconds
    double dpbOutputTime{0.0};      // seconds
    std::int64_t bufferFullnessBits{0};
    double fullnessPercentage{0.0}; // 0.0 - 100.0%
    bool underflow{false};
    bool overflow{false};
};

class HrdBufferWidget : public QWidget {
    Q_OBJECT
public:
    explicit HrdBufferWidget(QWidget* parent = nullptr);

    void setTimeline(const std::vector<HrdFrameTimeline>& timeline, std::int64_t bufferCapacityBits, int selectedIndex = -1);
    void setSelectedIndex(int index);

signals:
    void frameSelected(int decodeIndex);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    std::vector<HrdFrameTimeline> m_timeline;
    std::int64_t m_bufferCapacityBits{1024 * 1024};
    int m_selectedIndex{-1};
    int m_hoveredIndex{-1};
};

// HRD Calculator helper
class HrdCalculator {
public:
    static std::vector<HrdFrameTimeline> computeTimeline(
        const std::vector<std::int64_t>& frameBytes,
        const std::vector<int>& codingTypes,
        const std::vector<int>& displayOrders,
        double frameRateFps,
        std::int64_t bbvBufferSizeBits,
        std::int64_t bbvDelayTicks);
};

} // namespace sqa
