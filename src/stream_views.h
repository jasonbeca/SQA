#pragma once
#include "core/yuv_layout.h"

#include <QWidget>
#include <QPainter>
#include <QPainterPath>
#include <QMouseEvent>
#include <QToolTip>
#include <QWheelEvent>
#include <QScrollBar>
#include <QFileInfo>
#include <QFile>
#include <QSettings>
#include <cmath>
#include <vector>
#include <optional>
#include <algorithm>
#include <numeric>
#include <limits>

namespace sqa {

struct StreamFrameItem {
    std::size_t decodeIndex{0};
    int displayIndex{0};
    int poc{0};
    bool displayOrderKnown{false};
    bool pocKnown{false};
    bool libraryPicture{false};
    std::optional<unsigned> libraryIndex;
    int codingType{1}; // 1: I, 2: P, 3: B
    int tid{0};
    std::int64_t fileBytes{0};
    int qp{32};
    std::vector<std::size_t> references; // union of list0/list1 referenced decode indices
    // Per-list decode indices; a picture may appear in both lists (bi-prediction).
    std::vector<std::size_t> referencesList0, referencesList1;
    QImage thumbnail;
    // Metrics (PSNR & SSIM)
    double psnrY{0.0}, psnrU{0.0}, psnrV{0.0};
    double ssimY{0.0}, ssimU{0.0}, ssimV{0.0};
    bool metricValid{false};

    int refUsageCount{0};
    bool isNewSequence{false};
    int hierarchyLevel{0};
    QString customType;

    QColor frameColor() const {
        if(codingType == 1) return QColor(160, 32, 32);  // I frame: deep red #a02020
        if(codingType == 2) return QColor(32, 48, 160);  // P frame: blue #2030a0
        return QColor(32, 160, 32);                      // B frame: green #20a020
    }

    QString typeString() const {
        if(!customType.isEmpty()) return customType;
        if(codingType == 1) return "I";
        if(codingType == 2) return "P";
        return "B";
    }

    QString pocString() const { return pocKnown ? QString::number(poc) : QStringLiteral("N/A"); }
};

inline std::optional<int> metricReferenceFrameIndex(const StreamFrameItem& picture,bool displayOrder) {
    if(displayOrder) {
        if(!picture.displayOrderKnown || picture.displayIndex<0)return std::nullopt;
        return picture.displayIndex;
    }
    if(picture.decodeIndex>std::size_t(std::numeric_limits<int>::max()))return std::nullopt;
    return int(picture.decodeIndex);
}

inline std::optional<bool> referenceIsBeforeDisplayPoc(
    const std::optional<std::int64_t>& currentDisplayPoc,
    const std::optional<std::int64_t>& referenceDisplayPoc) {
    if(!currentDisplayPoc || !referenceDisplayPoc) return std::nullopt;
    return *referenceDisplayPoc < *currentDisplayPoc;
}

// The frame vector, metrics, and selection identity are indexed in decode
// order. Only the presentation row order changes when display order is on.
inline std::vector<std::size_t> streamPictureDecodeOrder(
    std::size_t pictureCount, const std::vector<StreamFrameItem>& frames,
    bool displayOrder) {
    std::vector<std::size_t> order(pictureCount);
    std::iota(order.begin(), order.end(), std::size_t{0});
    if(displayOrder) {
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            const int da = a < frames.size() ? frames[a].displayIndex : int(a);
            const int db = b < frames.size() ? frames[b].displayIndex : int(b);
            return da < db;
        });
    }
    return order;
}

inline int streamPictureRowForDecodeIndex(const std::vector<std::size_t>& order,
                                           std::size_t decodeIndex) {
    const auto it = std::find(order.begin(), order.end(), decodeIndex);
    return it == order.end() ? -1 : int(std::distance(order.begin(), it));
}

// ----------------------------------------------------------------------------
// 层次 B 预测拓扑层级计算
// ----------------------------------------------------------------------------
inline void computeHierarchyLevels(std::vector<StreamFrameItem>& frames) {
    if(frames.empty()) return;
    for(auto& f : frames) {
        if(f.codingType == 1) f.hierarchyLevel = 0;
        else if(f.codingType == 2) f.hierarchyLevel = (f.tid > 0 ? f.tid : 0);
        else f.hierarchyLevel = 0;
    }

    std::vector<int> refCount(frames.size(), 0);
    for(const auto& f : frames) {
        for(auto r : f.references) {
            if(r < frames.size()) refCount[r]++;
        }
    }

    for(std::size_t i = 0; i < frames.size(); ++i) {
        auto& f = frames[i];
        if(f.codingType == 3) { // B frame
            if(f.tid > 0) {
                f.hierarchyLevel = f.tid;
            } else {
                int maxRefLevel = 0;
                for(auto r : f.references) {
                    if(r < frames.size()) {
                        maxRefLevel = std::max(maxRefLevel, frames[r].hierarchyLevel);
                    }
                }
                f.hierarchyLevel = maxRefLevel + 1;
                if(refCount[i] == 0 && f.hierarchyLevel < 1) {
                    f.hierarchyLevel = 1;
                }
            }
        }
    }
}

// ---------------------------------------------------------// ThumbnailsViewWidget: 缩略图视图
// 对齐 stream_view_thumbnails.png
// ----------------------------------------------------------------------------
class ThumbnailsViewWidget final : public QWidget {
public:
    std::vector<StreamFrameItem> frames;
    int currentFrame{0};
    bool displayOrder{false};
    bool showActiveRefs{true};
    std::function<void(int)> frameSelected;

    explicit ThumbnailsViewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setMinimumHeight(146);
    }

    void setFrames(const std::vector<StreamFrameItem>& f, int current) {
        frames = f;
        currentFrame = current;
        updateLayout();
        update();
    }

    void setCurrentFrame(int current) {
        currentFrame = current;
        update();
    }

    void setDisplayOrder(bool d) {
        displayOrder = d;
        updateLayout();
        update();
    }

    void setShowActiveRefs(bool s) {
        showActiveRefs = s;
        update();
    }

    void setThumbnail(std::size_t decodeIdx, const QImage& img) {
        for(auto& f : frames) {
            if(f.decodeIndex == decodeIdx) {
                f.thumbnail = img;
                update();
                break;
            }
        }
    }

    std::vector<std::size_t> sortedIndices() const {
        std::vector<std::size_t> idx(frames.size());
        std::iota(idx.begin(), idx.end(), 0);
        if(displayOrder) {
            std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) {
                return frames[a].displayIndex < frames[b].displayIndex;
            });
        }
        return idx;
    }

    int cardWidth = 142;
    int cardHeight = 114;
    int spacing = 6;
    int leftMargin = 10;
    int topMargin = 4;
    int bottomChannelH = 28;

    void updateLayout() {
        const int totalW = leftMargin * 2 + int(frames.size()) * (cardWidth + spacing);
        const int totalH = topMargin + cardHeight + bottomChannelH;
        setMinimumWidth(totalW);
        setMinimumHeight(totalH);
        resize(totalW, totalH);
    }

    QRect cardRectForPos(std::size_t pos) const {
        const int x = leftMargin + int(pos) * (cardWidth + spacing);
        return QRect(x, topMargin, cardWidth, cardHeight);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), QColor(245, 245, 245));

        if(frames.empty()) {
            p.setPen(QColor(128, 128, 128));
            p.drawText(rect(), Qt::AlignCenter, "No stream frames available");
            return;
        }

        const auto order = sortedIndices();
        std::vector<int> decodeToPos(frames.size(), -1);
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            decodeToPos[order[pos]] = int(pos);
        }

        // Draw cards
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            const auto idx = order[pos];
            const auto& f = frames[idx];
            const QRect r = cardRectForPos(pos);
            const bool isSelected = (int(idx) == currentFrame);

            // Card background
            p.fillRect(r, Qt::white);

            // Top Header: 18px
            const QRect headerRect(r.x(), r.y(), r.width(), 18);
            if(f.isNewSequence || f.decodeIndex == 0) {
                p.fillRect(headerRect, QColor(40, 160, 40)); // Green header for new CVS / sequence start
                p.setPen(Qt::white);
            } else {
                p.fillRect(headerRect, QColor(230, 230, 230)); // Light gray header
                p.setPen(QColor(30, 30, 30));
            }
            auto fFont = p.font();
            fFont.setPixelSize(10);
            fFont.setBold(true);
            p.setFont(fFont);
            const QString headerText = QString("%1/%2-%3").arg(f.decodeIndex).arg(f.displayIndex).arg(f.typeString());
            p.drawText(headerRect.adjusted(4, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft, headerText);

            // Left colored stripe (4px)
            const int midH = r.height() - 18 - 18;
            const QRect stripeRect(r.x(), r.y() + 18, 4, midH);
            p.fillRect(stripeRect, f.frameColor());

            // Thumbnail Image Area
            const QRect imgRect(r.x() + 4, r.y() + 18, r.width() - 4, midH);
            if(!f.thumbnail.isNull()) {
                p.drawImage(imgRect, f.thumbnail.scaled(imgRect.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
            } else {
                p.fillRect(imgRect, QColor(40, 40, 40));
            }

            // Bottom bar (18px)
            const QRect botRect(r.x(), r.bottom() - 18, r.width(), 18);
            p.fillRect(botRect, QColor(235, 235, 235));
            p.setPen(QColor(30, 30, 30));
            fFont.setBold(false);
            fFont.setPixelSize(10);
            p.setFont(fFont);
            p.drawText(botRect.adjusted(4, 0, -20, 0), Qt::AlignVCenter | Qt::AlignLeft, QString("POC = %1").arg(f.pocString()));

            // Red dot in bottom right: diameter proportional to refUsageCount
            if(f.refUsageCount > 0) {
                const int dotR = std::clamp(2 + f.refUsageCount, 2, 5);
                const QPoint dotCenter(botRect.right() - 8, botRect.center().y());
                p.setBrush(QColor(225, 30, 30));
                p.setPen(Qt::NoPen);
                p.drawEllipse(dotCenter, dotR, dotR);
            }

            // Outer Card Border
            if(isSelected) {
                p.setPen(QPen(QColor(230, 30, 30), 2.0)); // Red border for selected card
                p.setBrush(Qt::NoBrush);
                p.drawRect(r.adjusted(0, 0, -1, -1));
            } else {
                p.setPen(QPen(QColor(70, 70, 70), 1.0));
                p.setBrush(Qt::NoBrush);
                p.drawRect(r.adjusted(0, 0, -1, -1));
            }
        }

        // Draw ActiveRefs arrows below cards for selected frame
        if((showActiveRefs || currentFrame >= 0) && currentFrame >= 0 && std::size_t(currentFrame) < frames.size()) {
            const auto& curItem = frames[currentFrame];
            const int curPos = decodeToPos[currentFrame];
            if(curPos >= 0 && !curItem.references.empty()) {
                std::vector<std::size_t> uniqueRefs;
                for(auto r : curItem.references) {
                    if(r != std::size_t(currentFrame) && std::find(uniqueRefs.begin(), uniqueRefs.end(), r) == uniqueRefs.end()) {
                        uniqueRefs.push_back(r);
                    }
                }

                const QRect curR = cardRectForPos(curPos);
                const int channelBaseY = curR.bottom() + 4;

                p.setRenderHint(QPainter::Antialiasing);
                for(std::size_t rIdx = 0; rIdx < uniqueRefs.size(); ++rIdx) {
                    const auto targetDec = uniqueRefs[rIdx];
                    if(targetDec >= decodeToPos.size()) continue;
                    const int tgtPos = decodeToPos[targetDec];
                    if(tgtPos < 0) continue;
                    const QRect tgtR = cardRectForPos(tgtPos);

                    // Stagger horizontal routing lines so multiple references don't overlap
                    const int routeY = channelBaseY + 4 + int(rIdx * 5);
                    const int fromX = curR.right() - 8 - int((uniqueRefs.size() - 1 - rIdx) * 3);
                    const int fromY = curR.bottom();
                    const int toX = tgtR.center().x();
                    const int toY = tgtR.bottom();

                    const bool inL0 = std::find(curItem.referencesList0.begin(), curItem.referencesList0.end(), targetDec) != curItem.referencesList0.end();
                    const bool inL1 = std::find(curItem.referencesList1.begin(), curItem.referencesList1.end(), targetDec) != curItem.referencesList1.end();
                    const bool listsKnown = !curItem.referencesList0.empty() || !curItem.referencesList1.empty();
                    const QColor refColor = !listsKnown ? QColor(245, 140, 30)
                                          : (inL0 && inL1) ? QColor(160, 100, 210)
                                          : inL0 ? QColor(245, 140, 30) : QColor(60, 150, 230);
                    p.setPen(QPen(refColor, 1.5));

                    // Route: (fromX, fromY) -> (fromX, routeY) -> (toX, routeY) -> (toX, toY + 5)
                    p.drawLine(QPointF(fromX, fromY), QPointF(fromX, routeY));
                    p.drawLine(QPointF(fromX, routeY), QPointF(toX, routeY));
                    p.drawLine(QPointF(toX, routeY), QPointF(toX, toY + 5));

                    // Upward Arrowhead at toPt pointing into target card
                    QPainterPath arrow;
                    arrow.moveTo(toX, toY);
                    arrow.lineTo(toX - 4, toY + 6);
                    arrow.lineTo(toX + 4, toY + 6);
                    arrow.closeSubpath();
                    p.fillPath(arrow, QColor(245, 140, 30));
                }
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if(frames.empty() || event->button() != Qt::LeftButton) return;
        const auto order = sortedIndices();
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            const QRect r = cardRectForPos(pos);
            if(r.contains(event->pos())) {
                const auto idx = order[pos];
                if(frameSelected) frameSelected(int(idx));
                break;
            }
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if(frames.empty()) return;
        const auto order = sortedIndices();
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            const QRect r = cardRectForPos(pos);
            if(r.contains(event->pos())) {
                const auto& f = frames[order[pos]];
                QToolTip::showText(event->globalPosition().toPoint(),
                                   QString("Frame %1 (Display %2)\nType: %3\nPOC: %4\nSize: %5 bytes\nQP: %6\nRef usage: %7")
                                       .arg(f.decodeIndex)
                                       .arg(f.displayIndex)
                                       .arg(f.typeString())
                                       .arg(f.pocString())
                                       .arg(f.fileBytes)
                                       .arg(f.qp)
                                       .arg(f.refUsageCount), this);
                return;
            }
        }
        QToolTip::hideText();
    }
};

// ----------------------------------------------------------------------------
// BarsViewWidget: 帧大小直方图
// 对齐 stream_view_bar.png
// ----------------------------------------------------------------------------
class BarsViewWidget final : public QWidget {
public:
    std::vector<StreamFrameItem> frames;
    int currentFrame{0};
    bool displayOrder{false};
    std::function<void(int)> frameSelected;
    bool showActiveRefs{true};
    void setShowActiveRefs(bool s) { showActiveRefs = s; update(); }

    explicit BarsViewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setMinimumHeight(160);
    }

    void setFrames(const std::vector<StreamFrameItem>& f, int current) {
        frames = f;
        currentFrame = current;
        updateLayout();
        update();
    }

    void setCurrentFrame(int current) {
        currentFrame = current;
        update();
    }

    void setDisplayOrder(bool d) {
        displayOrder = d;
        updateLayout();
        update();
    }

    std::vector<std::size_t> sortedIndices() const {
        std::vector<std::size_t> idx(frames.size());
        std::iota(idx.begin(), idx.end(), 0);
        if(displayOrder) {
            std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) {
                return frames[a].displayIndex < frames[b].displayIndex;
            });
        }
        return idx;
    }

    int itemWidth = 82;
    int itemSpacing = 4;
    int bottomChannelH = 28;
    int topMargin = 4;
    int topBadgeH = 16;

    void updateLayout() {
        const int totalW = int(frames.size()) * (itemWidth + itemSpacing) + 24;
        setMinimumWidth(totalW);
        setMinimumHeight(160);
        resize(totalW, std::max(height(), 160));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(245, 245, 245));
        if(frames.empty()) {
            p.setPen(QColor(128, 128, 128));
            p.drawText(rect(), Qt::AlignCenter, "No frame size data available");
            return;
        }

        std::int64_t maxBytes = 1;
        for(const auto& f : frames) maxBytes = std::max(maxBytes, f.fileBytes);
        if(maxBytes <= 0) maxBytes = 1;

        const auto order = sortedIndices();
        std::vector<int> decodeToPos(frames.size(), -1);
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            decodeToPos[order[pos]] = int(pos);
        }

        const int totalW = int(order.size()) * (itemWidth + itemSpacing) + 24;
        if(minimumWidth() != totalW) setMinimumWidth(totalW);

        const int widgetH = std::max(height(), 160);
        const int bottomBaseY = widgetH - bottomChannelH - 4;
        const int availableH = std::max(10, bottomBaseY - (topMargin + topBadgeH + 6));

        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            const auto idx = order[pos];
            const auto& f = frames[idx];
            const int x = 10 + int(pos) * (itemWidth + itemSpacing);
            const int barH = std::max(14, int(double(f.fileBytes) / maxBytes * availableH));
            const int barY = bottomBaseY - barH;
            const bool isSelected = (int(idx) == currentFrame);

            const QRect fullCard(x, topMargin, itemWidth, bottomBaseY - topMargin);

            // Card background
            p.fillRect(fullCard, isSelected ? QColor(226, 226, 226) : Qt::white);

            // Top badge: centered horizontally inside card (pill shape with gray background and bold white text)
            const int badgeW = 42;
            const int badgeH = 16;
            const int badgeX = x + (itemWidth - badgeW) / 2;
            const int badgeY = topMargin + 3;
            const QRect badgeRect(badgeX, badgeY, badgeW, badgeH);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(100, 100, 100));
            p.drawRoundedRect(badgeRect, 2.0, 2.0);
            p.setPen(Qt::white);
            auto font = p.font();
            font.setPixelSize(11);
            font.setBold(true);
            p.setFont(font);
            p.drawText(badgeRect, Qt::AlignCenter, QString("%1/%2").arg(f.decodeIndex).arg(f.displayIndex));

            // Colored bar rising from bottom
            const QRect barRect(x + 1, barY, itemWidth - 2, barH);
            p.fillRect(barRect, f.frameColor());
            p.setPen(QColor(40, 40, 40));
            p.drawLine(x + 1, barY, x + itemWidth - 1, barY);

            // Outer card border
            if(isSelected) {
                p.setPen(QPen(QColor(230, 30, 30), 2.0));
                p.setBrush(Qt::NoBrush);
                p.drawRect(fullCard);
                // Bright green underline at base
                p.setPen(QPen(QColor(40, 220, 40), 3.0));
                p.drawLine(x, bottomBaseY, x + itemWidth, bottomBaseY);
            } else {
                p.setPen(QPen(QColor(95, 95, 95), 1.0));
                p.setBrush(Qt::NoBrush);
                p.drawRect(fullCard);
                if(f.decodeIndex == 0) {
                    p.setPen(QPen(QColor(40, 200, 40), 3.0));
                    p.drawLine(x, bottomBaseY, x + itemWidth, bottomBaseY);
                }
            }

            // Frame size text at bottom of bar
            p.setPen(Qt::white);
            font.setBold(true);
            font.setPixelSize(11);
            p.setFont(font);
            QString sizeText = f.fileBytes >= 1024 ? QString("%1k").arg(f.fileBytes / 1024) : QString("%1b").arg(f.fileBytes);
            p.drawText(QRect(x, bottomBaseY - 18, itemWidth, 16), Qt::AlignCenter, sizeText);
        }

        // Draw ActiveRefs arrows below bars for selected frame
        if((showActiveRefs || currentFrame >= 0) && currentFrame >= 0 && std::size_t(currentFrame) < frames.size()) {
            const auto& curItem = frames[currentFrame];
            const int curPos = decodeToPos[currentFrame];
            if(curPos >= 0 && !curItem.references.empty()) {
                std::vector<std::size_t> uniqueRefs;
                for(auto r : curItem.references) {
                    if(r != std::size_t(currentFrame) && std::find(uniqueRefs.begin(), uniqueRefs.end(), r) == uniqueRefs.end()) {
                        uniqueRefs.push_back(r);
                    }
                }

                const int curX = 10 + curPos * (itemWidth + itemSpacing);
                p.setRenderHint(QPainter::Antialiasing);

                for(std::size_t rIdx = 0; rIdx < uniqueRefs.size(); ++rIdx) {
                    const auto targetDec = uniqueRefs[rIdx];
                    if(targetDec >= decodeToPos.size()) continue;
                    const int tgtPos = decodeToPos[targetDec];
                    if(tgtPos < 0) continue;
                    const int tgtX = 10 + tgtPos * (itemWidth + itemSpacing);

                    const int routeY = bottomBaseY + 6 + int(rIdx * 5);
                    const int fromX = curX + itemWidth - 8 - int((uniqueRefs.size() - 1 - rIdx) * 3);
                    const int fromY = bottomBaseY;
                    const int toX = tgtX + itemWidth / 2;
                    const int toY = bottomBaseY;

                    const bool inL0 = std::find(curItem.referencesList0.begin(), curItem.referencesList0.end(), targetDec) != curItem.referencesList0.end();
                    const bool inL1 = std::find(curItem.referencesList1.begin(), curItem.referencesList1.end(), targetDec) != curItem.referencesList1.end();
                    const bool listsKnown = !curItem.referencesList0.empty() || !curItem.referencesList1.empty();
                    const QColor refColor = !listsKnown ? QColor(245, 140, 30)
                                          : (inL0 && inL1) ? QColor(160, 100, 210)
                                          : inL0 ? QColor(245, 140, 30) : QColor(60, 150, 230);
                    p.setPen(QPen(refColor, 1.5));

                    // Route: (fromX, fromY) -> (fromX, routeY) -> (toX, routeY) -> (toX, toY + 5)
                    p.drawLine(QPointF(fromX, fromY), QPointF(fromX, routeY));
                    p.drawLine(QPointF(fromX, routeY), QPointF(toX, routeY));
                    p.drawLine(QPointF(toX, routeY), QPointF(toX, toY + 5));

                    // Upward Arrowhead at toPt pointing into target bar
                    QPainterPath arrow;
                    arrow.moveTo(toX, toY);
                    arrow.lineTo(toX - 4, toY + 6);
                    arrow.lineTo(toX + 4, toY + 6);
                    arrow.closeSubpath();
                    p.fillPath(arrow, QColor(245, 140, 30));
                }
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if(frames.empty() || event->button() != Qt::LeftButton) return;
        const auto order = sortedIndices();
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            const int x = 10 + int(pos) * (itemWidth + itemSpacing);
            if(event->pos().x() >= x && event->pos().x() <= x + itemWidth) {
                const auto idx = order[pos];
                if(frameSelected) frameSelected(int(idx));
                break;
            }
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if(frames.empty()) return;
        const auto order = sortedIndices();
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            const int x = 10 + int(pos) * (itemWidth + itemSpacing);
            if(event->pos().x() >= x && event->pos().x() <= x + itemWidth) {
                const auto& f = frames[order[pos]];
                QToolTip::showText(event->globalPosition().toPoint(),
                                   QString("Frame %1 (Display %2)\nType: %3\nSize: %4 bytes\nQP: %5")
                                       .arg(f.decodeIndex)
                                       .arg(f.displayIndex)
                                       .arg(f.typeString())
                                       .arg(f.fileBytes)
                                       .arg(f.qp), this);
                return;
            }
        }
        QToolTip::hideText();
    }
};

// ------------------------------------------------------------------------------------------------------------------------------
// HierarchyViewWidget: B-pyramid 时域参考分层拓扑图
// 对齐 stream_view_hierarchy.png
// 规范：数字前边是解码顺序，后边是显示顺序，排列使用显示顺序。B帧使用绿色，I帧使用深红色，p帧使用蓝色。
// ----------------------------------------------------------------------------
class HierarchyViewWidget final : public QWidget {
public:
    std::vector<StreamFrameItem> frames;
    int currentFrame{0};
    std::function<void(int)> frameSelected;

    explicit HierarchyViewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setMinimumHeight(130);
    }

    void setFrames(const std::vector<StreamFrameItem>& f, int current) {
        frames = f;
        currentFrame = current;
        computeHierarchyLevels(frames);
        updateLayout();
        update();
    }

    void setCurrentFrame(int current) {
        currentFrame = current;
        update();
    }

    std::vector<std::size_t> displayIndices() const {
        std::vector<std::size_t> idx(frames.size());
        std::iota(idx.begin(), idx.end(), 0);
        std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) {
            return frames[a].displayIndex < frames[b].displayIndex;
        });
        return idx;
    }

    int nodeRadius = 6;
    int colWidth = 46;

    void updateLayout() {
        const int totalW = int(frames.size()) * colWidth + 40;
        setMinimumWidth(totalW);
        resize(totalW, height());
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), Qt::white);
        if(frames.empty()) {
            p.setPen(QColor(128, 128, 128));
            p.drawText(rect(), Qt::AlignCenter, "No hierarchy reference data available");
            return;
        }

        const auto order = displayIndices();
        const int totalW = int(order.size()) * colWidth + 40;
        if(minimumWidth() != totalW) setMinimumWidth(totalW);

        const int baselineY = height() - 25;
        const int levelStep = 24;

        // Map each decodeIndex to its node center position
        std::vector<QPointF> nodeCenters(frames.size());
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            const auto idx = order[pos];
            const auto& f = frames[idx];
            const double cx = 24 + pos * colWidth;
            int level = f.hierarchyLevel;
            if(level <= 0 && f.codingType == 3) level = 1;
            const double cy = baselineY - level * levelStep;
            nodeCenters[idx] = QPointF(cx, cy);
        }

        // Draw horizontal dashed grid lines for levels
        p.setPen(QPen(QColor(210, 210, 210), 1.0, Qt::DashLine));
        for(int l = 0; l <= 3; ++l) {
            const int gy = baselineY - l * levelStep;
            p.drawLine(10, gy, totalW - 10, gy);
        }
        // Baseline solid line
        p.setPen(QPen(QColor(160, 160, 160), 1.0));
        p.drawLine(10, baselineY, totalW - 10, baselineY);

        // Draw reference dependency arrows (from current frame to referenced frames)
        auto drawRefArrow = [&](const QPointF& fromPt, const QPointF& toPt, bool isHighlighted) {
            const double span = std::abs(fromPt.x() - toPt.x());
            const double dy = toPt.y() - fromPt.y();
            double arcHeight = 16.0;
            if(span > colWidth * 1.5) {
                arcHeight = 22.0 + std::min(span * 0.12, 110.0);
            } else if(std::abs(dy) > 10.0) {
                arcHeight = 10.0;
            }

            const QPointF ctrl((fromPt.x() + toPt.x()) * 0.5, std::min(fromPt.y(), toPt.y()) - arcHeight);
            QPainterPath path;
            path.moveTo(fromPt);
            path.quadTo(ctrl, toPt);

            const QColor lineColor = isHighlighted ? QColor(245, 120, 20) : QColor(180, 185, 190, 170);
            p.setPen(QPen(lineColor, isHighlighted ? 2.2 : 1.0));
            p.drawPath(path);

            const double angle = std::atan2(toPt.y() - ctrl.y(), toPt.x() - ctrl.x());
            const double arrowSize = isHighlighted ? 8.5 : 5.5;
            const QPointF tip = toPt - QPointF(std::cos(angle) * (nodeRadius + 1), std::sin(angle) * (nodeRadius + 1));
            const QPointF arrowP1 = tip - QPointF(std::cos(angle - M_PI / 6.0) * arrowSize, std::sin(angle - M_PI / 6.0) * arrowSize);
            const QPointF arrowP2 = tip - QPointF(std::cos(angle + M_PI / 6.0) * arrowSize, std::sin(angle + M_PI / 6.0) * arrowSize);

            QPainterPath arrowPath;
            arrowPath.moveTo(tip);
            arrowPath.lineTo(arrowP1);
            arrowPath.lineTo(arrowP2);
            arrowPath.closeSubpath();
            p.fillPath(arrowPath, isHighlighted ? QColor(245, 120, 20) : QColor(160, 165, 170, 190));
        };

        // Pass 1: non-highlighted reference arrows
        for(std::size_t idx = 0; idx < frames.size(); ++idx) {
            if(int(idx) == currentFrame) continue;
            const auto& f = frames[idx];
            const QPointF fromPt = nodeCenters[idx];
            for(const auto refIdx : f.references) {
                if(refIdx >= frames.size()) continue;
                drawRefArrow(fromPt, nodeCenters[refIdx], false);
            }
        }

        // Pass 2: highlighted active frame references in front
        if(currentFrame >= 0 && std::size_t(currentFrame) < frames.size()) {
            const auto& f = frames[std::size_t(currentFrame)];
            const QPointF fromPt = nodeCenters[std::size_t(currentFrame)];
            for(const auto refIdx : f.references) {
                if(refIdx >= frames.size()) continue;
                drawRefArrow(fromPt, nodeCenters[refIdx], true);
            }
        }

        // Draw nodes and top labels
        auto font = p.font();
        font.setPixelSize(11);
        p.setFont(font);

        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            const auto idx = order[pos];
            const auto& f = frames[idx];
            const QPointF center = nodeCenters[idx];
            const QColor col = f.frameColor();

            // Top text: decodeIndex/displayIndex in frame type color
            p.setPen(col);
            const QString label = QString("%1/%2").arg(f.decodeIndex).arg(f.displayIndex);
            p.drawText(QRectF(center.x() - colWidth / 2.0, 4, colWidth, 16), Qt::AlignCenter, label);

            // Node circle
            p.setBrush(Qt::white);
            p.setPen(QPen(col, 2.5));
            p.drawEllipse(center, nodeRadius, nodeRadius);

            // Current frame selection highlight
            if(int(idx) == currentFrame) {
                p.setBrush(col);
                p.drawEllipse(center, nodeRadius - 3, nodeRadius - 3);
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if(frames.empty() || event->button() != Qt::LeftButton) return;
        const auto order = displayIndices();
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            const auto idx = order[pos];
            const double cx = 24 + pos * colWidth;
            if(std::abs(event->pos().x() - cx) <= colWidth / 2) {
                if(frameSelected) frameSelected(int(idx));
                break;
            }
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if(frames.empty()) return;
        const auto order = displayIndices();
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            const auto idx = order[pos];
            const double cx = 24 + pos * colWidth;
            if(std::abs(event->pos().x() - cx) <= colWidth / 2) {
                const auto& f = frames[idx];
                QToolTip::showText(event->globalPosition().toPoint(),
                                   QString("Decode: %1, Display: %2\nType: %3\nTemporal Layer: %4\nReferences: %5")
                                       .arg(f.decodeIndex)
                                       .arg(f.displayIndex)
                                       .arg(f.typeString())
                                       .arg(f.tid)
                                       .arg(f.references.empty() ? "None" : QString::number(f.references.size())), this);
                return;
            }
        }
        QToolTip::hideText();
    }
};

// ----------------------------------------------------------------------------
// BufferViewWidget: 码率与 QP 波动分析图
// 对齐 stream_view_buffer.png
// ----------------------------------------------------------------------------
class BufferViewWidget final : public QWidget {
public:
    std::vector<StreamFrameItem> frames;
    int currentFrame{0};
    bool showColumns{true};
    std::function<void(int)> frameSelected;

    explicit BufferViewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setMinimumHeight(130);
    }

    void setFrames(const std::vector<StreamFrameItem>& f, int current) {
        frames = f;
        currentFrame = current;
        update();
    }

    void setCurrentFrame(int current) {
        currentFrame = current;
        update();
    }

    void setShowColumns(bool on) {
        showColumns = on;
        update();
    }

    bool showHrd{false};
    void setShowHrd(bool s) { showHrd = s; update(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), QColor(240, 240, 240));

        if(frames.empty()) {
            p.setPen(QColor(128, 128, 128));
            p.drawText(rect(), Qt::AlignCenter, "No buffer / bitrate statistics available");
            return;
        }

        const int leftMargin = 55;
        const int rightMargin = 55;
        const int topMargin = 25;
        const int bottomMargin = 22;
        const QRect plotRect(leftMargin, topMargin, width() - leftMargin - rightMargin, height() - topMargin - bottomMargin);

        // Calculate bitrate in kbps (frameBytes * 8 * 30 / 1000)
        double maxBitrate = 100.0;
        int maxQp = 50, minQp = 30;
        std::int64_t totalBytes = 0;
        std::int64_t minBytes = 1000000000, maxFrameBytes = 0;

        for(const auto& f : frames) {
            const double br = (f.fileBytes * 8.0 * 30.0) / 1000.0;
            maxBitrate = std::max(maxBitrate, br);
            maxQp = std::max(maxQp, f.qp + 2);
            minQp = std::min(minQp, f.qp - 2);
            totalBytes += f.fileBytes;
            minBytes = std::min(minBytes, f.fileBytes);
            maxFrameBytes = std::max(maxFrameBytes, f.fileBytes);
        }
        maxBitrate = std::ceil(maxBitrate / 500.0) * 500.0;
        if(maxBitrate < 3500.0) maxBitrate = 3500.0;
        const double avgBitrate = frames.empty() ? 0.0 : (double(totalBytes) / frames.size() * 8.0 * 30.0 / 1000.0);
        const double minBitrate = (minBytes * 8.0 * 30.0) / 1000.0;
        const double maxBitrateVal = (maxFrameBytes * 8.0 * 30.0) / 1000.0;
        if(minQp < 30) minQp = 30;
        if(maxQp < 50) maxQp = 50;

        // X-axis ticks & timeline scale (slender design: ~9.5 - 10.5 pixels per frame)
        const int framesAcrossWindow = int(plotRect.width() / 10.2);
        const int baseFrames = std::max({150, framesAcrossWindow, int(frames.size())});
        const std::size_t totalTimelineFrames = ((baseFrames + 49) / 50) * 50;
        const double stepX = double(plotRect.width()) / totalTimelineFrames;
        const int bw = std::max(3, int(stepX - 1.5));

        // Draw Left Y Axis (Bitrate kbps): 0, 500, 1000, 1500, 2000, 2500, 3000, 3500...
        const int numBitrateSteps = int(maxBitrate / 500.0);
        auto font = p.font();
        font.setPixelSize(10);
        p.setFont(font);

        for(int i = 0; i <= numBitrateSteps; ++i) {
            const int gy = plotRect.bottom() - int((double(i) / numBitrateSteps) * plotRect.height());
            // Major grid line
            p.setPen(QColor(225, 225, 225));
            p.drawLine(plotRect.left(), gy, plotRect.right(), gy);
            // Axis tick & label
            p.setPen(QColor(160, 160, 160));
            p.drawLine(plotRect.left() - 4, gy, plotRect.left(), gy);
            p.setPen(Qt::black);
            const int brVal = i * 500;
            p.drawText(QRect(0, gy - 7, leftMargin - 6, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(brVal));

            // Sub-ticks (every 100 kbps)
            if(i < numBitrateSteps) {
                for(int s = 1; s <= 4; ++s) {
                    const int subY = gy - int((double(s) / (numBitrateSteps * 5)) * plotRect.height() * numBitrateSteps);
                    p.setPen(QColor(190, 190, 190));
                    p.drawLine(plotRect.left() - 2, subY, plotRect.left(), subY);
                }
            }
        }

        // Draw Right Y Axis (QP): 30, 35, 40, 45, 50
        for(int q = minQp; q <= maxQp; q += 5) {
            const int gy = plotRect.bottom() - int(double(q - minQp) / std::max(1, maxQp - minQp) * plotRect.height());
            p.setPen(QColor(160, 160, 160));
            p.drawLine(plotRect.right(), gy, plotRect.right() + 4, gy);
            p.setPen(Qt::black);
            p.drawText(QRect(plotRect.right() + 6, gy - 7, rightMargin - 8, 14), Qt::AlignLeft | Qt::AlignVCenter, QString::number(q));
        }
        for(int q = minQp; q <= maxQp; ++q) {
            if(q % 5 != 0) {
                const int gy = plotRect.bottom() - int(double(q - minQp) / std::max(1, maxQp - minQp) * plotRect.height());
                p.setPen(QColor(190, 190, 190));
                p.drawLine(plotRect.right(), gy, plotRect.right() + 2, gy);
            }
        }

        // Axis Titles
        p.setPen(Qt::black);
        font.setPixelSize(11);
        p.setFont(font);
        p.drawText(10, 16, "Bitrate, kbps [30 fps]");
        p.drawText(width() - rightMargin + 8, 16, "QP");
        font.setPixelSize(10);
        p.setFont(font);

        // X-axis ticks (Major every 50 frames with text, minor sub-ticks every 10 frames)
        for(std::size_t t = 0; t <= totalTimelineFrames; t += 10) {
            const int tx = int(plotRect.left() + t * stepX);
            const bool isMajor = (t % 50 == 0);
            p.setPen(QColor(160, 160, 160));
            p.drawLine(tx, plotRect.bottom(), tx, plotRect.bottom() + (isMajor ? 5 : 3));
            if(isMajor) {
                p.setPen(QColor(50, 50, 50));
                p.drawText(QRect(tx - 20, plotRect.bottom() + 5, 40, 14), Qt::AlignCenter, QString::number(t));
            }
        }
        p.setPen(QColor(160, 160, 160));
        p.drawLine(plotRect.left(), plotRect.bottom(), plotRect.right(), plotRect.bottom());

        // Draw Columns (Bitrate bars) - slender and elegant
        if(showColumns) {
            for(std::size_t i = 0; i < frames.size(); ++i) {
                const double br = (frames[i].fileBytes * 8.0 * 30.0) / 1000.0;
                const int bh = std::max(2, int(br / maxBitrate * plotRect.height()));
                const int bx = int(plotRect.left() + i * stepX + 1);
                const QRect bRect(bx, plotRect.bottom() - bh, bw, bh);
                const QColor col = (frames[i].codingType == 3) ? QColor(120, 180, 120) // B: sage green
                                 : (frames[i].codingType == 1) ? QColor(140, 70, 70)   // I: muted brick red
                                 : QColor(110, 125, 180);                              // P: muted slate blue
                p.fillRect(bRect, col);
                p.setPen(QColor(45, 45, 45));
                p.drawRect(bRect);
            }
        }

        // Draw Curves:
        // - Bitrate Curve: Lime-green (#a0dc32) connecting top of each bar
        // - SliceQP avg: Purple (#961ec8) mapped to QP axis
        // - Moving average: Orange (#f5a01e)
        QPainterPath brPath;
        QPainterPath qpPath;
        QPainterPath movingAvgPath;

        for(std::size_t i = 0; i < frames.size(); ++i) {
            const double cx = plotRect.left() + (i + 0.5) * stepX;
            const double br = (frames[i].fileBytes * 8.0 * 30.0) / 1000.0;
            const double cyBr = plotRect.bottom() - (br / maxBitrate * plotRect.height());
            const double cyQp = plotRect.bottom() - (double(frames[i].qp - minQp) / std::max(1, maxQp - minQp) * plotRect.height());

            if(i == 0) {
                brPath.moveTo(cx, cyBr);
                qpPath.moveTo(cx, cyQp);
            } else {
                brPath.lineTo(cx, cyBr);
                qpPath.lineTo(cx, cyQp);
            }

            // Moving average of 25 frames
            const int window = 25;
            int start = std::max<int>(0, int(i) - window / 2);
            int end = std::min<int>(int(frames.size()), start + window);
            double sum = 0;
            for(int k = start; k < end; ++k) sum += (frames[k].fileBytes * 8.0 * 30.0) / 1000.0;
            double avg = sum / (end - start);
            const double cyMov = plotRect.bottom() - (avg / maxBitrate * plotRect.height());
            if(i == 0) movingAvgPath.moveTo(cx, cyMov);
            else movingAvgPath.lineTo(cx, cyMov);
        }

        p.setPen(QPen(QColor(160, 220, 50), 1.2)); // Bitrate curve: lime-green
        p.drawPath(brPath);

        p.setPen(QPen(QColor(150, 30, 200), 1.5)); // SliceQP avg: purple
        p.drawPath(qpPath);

        p.setPen(QPen(QColor(245, 160, 30), 2.0)); // Moving average: orange
        p.drawPath(movingAvgPath);

        // Dots on moving average curve every 10 frames
        p.setBrush(QColor(245, 160, 30));
        p.setPen(Qt::NoPen);
        for(std::size_t i = 0; i < frames.size(); i += 10) {
            const double cx = plotRect.left() + (i + 0.5) * stepX;
            const int window = 25;
            int start = std::max<int>(0, int(i) - window / 2);
            int end = std::min<int>(int(frames.size()), start + window);
            double sum = 0;
            for(int k = start; k < end; ++k) sum += (frames[k].fileBytes * 8.0 * 30.0) / 1000.0;
            double avg = sum / (end - start);
            const double cyMov = plotRect.bottom() - (avg / maxBitrate * plotRect.height());
            p.drawEllipse(QPointF(cx, cyMov), 2.5, 2.5);
        }

        // Average size horizontal line (sky blue #28a0e6)
        const int avgY = int(plotRect.bottom() - (avgBitrate / maxBitrate * plotRect.height()));
        p.setPen(QPen(QColor(40, 160, 230), 1.2));
        p.drawLine(plotRect.left(), avgY, plotRect.right(), avgY);
        p.drawText(plotRect.right() - 55, avgY - 2, QString::number(avgBitrate, 'f', 2));

        // Min size horizontal line (crimson #b41e1e)
        const int minY = int(plotRect.bottom() - (minBitrate / maxBitrate * plotRect.height()));
        p.setPen(QPen(QColor(180, 30, 30), 1.2));
        p.drawLine(plotRect.left(), minY, plotRect.right(), minY);

        // Max size horizontal line (bright green #28c832)
        const int maxY = int(plotRect.bottom() - (maxBitrateVal / maxBitrate * plotRect.height()));
        p.setPen(QPen(QColor(40, 200, 50), 1.2));
        p.drawLine(plotRect.left(), maxY, plotRect.right(), maxY);
        p.drawText(plotRect.right() - 55, maxY + 11, QString::number(maxBitrateVal, 'f', 2));

        // Highlight Current Frame Indicator (Magenta)
        if(currentFrame >= 0 && std::size_t(currentFrame) < frames.size()) {
            const int curX = int(plotRect.left() + (currentFrame + 0.5) * stepX);
            p.setPen(QPen(QColor(225, 30, 225), 2.0));
            p.drawLine(curX, plotRect.top(), curX, plotRect.bottom());
            p.setPen(QColor(225, 30, 225));
            auto mFont = p.font();
            mFont.setPixelSize(10);
            mFont.setBold(true);
            p.setFont(mFont);
            p.drawText(curX + 3, plotRect.top() + 10, QString::number(currentFrame));
        }

        // Draw Legend Box on the right (Translucent gray with white text, matching tmp_legend.png)
        const int legW = 145;
        const int legH = 118;
        const QRect legendRect(plotRect.right() - legW - 10, plotRect.top() + 6, legW, legH);
        p.fillRect(legendRect, QColor(130, 130, 130, 190));
        p.setPen(QColor(255, 255, 255, 210));
        p.drawRect(legendRect);

        const QStringList items = {"Bitrate bars", "Bitrate curve", "SliceQP avg", "Average size", "Min size", "Max size", "Moving average [25]"};
        const QColor cols[] = {QColor(110, 125, 180), QColor(160, 220, 50), QColor(150, 30, 200), QColor(40, 160, 230), QColor(180, 30, 30), QColor(40, 200, 50), QColor(245, 160, 30)};
        const bool isLine[] = {false, false, false, true, true, true, false};

        for(int k = 0; k < 7; ++k) {
            const int itemY = legendRect.y() + 6 + k * 16;
            if(isLine[k]) {
                p.setPen(QPen(cols[k], 2.0));
                p.drawLine(legendRect.x() + 6, itemY + 5, legendRect.x() + 15, itemY + 5);
            } else {
                p.fillRect(legendRect.x() + 6, itemY + 1, 9, 9, cols[k]);
            }
            p.setPen(Qt::white);
            p.drawText(legendRect.x() + 19, itemY + 10, items[k]);
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if(frames.empty() || event->button() != Qt::LeftButton) return;
        const int leftMargin = 55, rightMargin = 55;
        const QRect plotRect(leftMargin, 25, width() - leftMargin - rightMargin, height() - 25 - 22);
        const int framesAcrossWindow = int(plotRect.width() / 10.2);
        const int baseFrames = std::max({150, framesAcrossWindow, int(frames.size())});
        const std::size_t totalTimelineFrames = ((baseFrames + 49) / 50) * 50;
        const double stepX = double(plotRect.width()) / totalTimelineFrames;
        if(event->pos().x() >= plotRect.left() && event->pos().x() <= plotRect.right()) {
            const int idx = qBound(0, int((event->pos().x() - plotRect.left()) / stepX), int(frames.size() - 1));
            if(frameSelected) frameSelected(idx);
        }
    }
};

// ----------------------------------------------------------------------------
// MetricViewWidget: 客观质量评价曲线 (PSNR / SSIM)
// 对齐 stream_view_metric.png
// ----------------------------------------------------------------------------
class MetricViewWidget final : public QWidget {
public:
    std::vector<StreamFrameItem> frames;
    int currentFrame{0};
    std::function<void(int)> frameSelected;
    std::array<bool, 6> showSeries{true, true, true, true, true, true};

    explicit MetricViewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setMinimumHeight(110);
    }

    void setFrames(const std::vector<StreamFrameItem>& f, int current) {
        frames = f;
        currentFrame = current;
        update();
    }

    void setCurrentFrame(int current) {
        currentFrame = current;
        update();
    }

    void clearMetrics() {
        for(auto& f : frames) f.metricValid = false;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), QColor(235, 235, 235));

        const int leftMargin = 50, rightMargin = 55;
        const int topMargin = 25, bottomMargin = 22;
        const QRect plotRect(leftMargin, topMargin, width() - leftMargin - rightMargin, height() - topMargin - bottomMargin);

        bool hasMetrics = false;
        for(const auto& f : frames) {
            if(f.metricValid) { hasMetrics = true; break; }
        }

        if(!hasMetrics) {
            p.setPen(QColor(100, 100, 100));
            p.drawText(rect(), Qt::AlignCenter, "Please load debug YUV (YUVDiff -> Open debug YUV...) and click '📊' to calculate PSNR/SSIM");
            return;
        }

        // Center Title: Metrics
        p.setPen(Qt::black);
        auto font = p.font();
        font.setPixelSize(12);
        font.setBold(true);
        p.setFont(font);
        p.drawText(rect().adjusted(0, 6, 0, 0), Qt::AlignTop | Qt::AlignHCenter, "Metrics");

        // Draw Axes Labels
        font.setPixelSize(10);
        font.setBold(false);
        p.setFont(font);
        p.drawText(10, 16, "PSNR");
        p.drawText(width() - rightMargin + 10, 16, "SSIM");

        // Determine range dynamically
        double minPsnr = 34.0, maxPsnr = 41.0;
        double minSsim = 0.89, maxSsim = 0.97;

        for(const auto& f : frames) {
            if(!f.metricValid) continue;
            minPsnr = std::min({minPsnr, f.psnrY - 1.0, f.psnrU - 1.0, f.psnrV - 1.0});
            maxPsnr = std::max({maxPsnr, f.psnrY + 1.0, f.psnrU + 1.0, f.psnrV + 1.0});
            minSsim = std::min({minSsim, f.ssimY - 0.02, f.ssimU - 0.02, f.ssimV - 0.02});
            maxSsim = std::max({maxSsim, f.ssimY + 0.01, f.ssimU + 0.01, f.ssimV + 0.01});
        }
        minSsim = std::max(0.0, minSsim);
        maxSsim = std::min(1.0, maxSsim);

        p.setPen(QColor(210, 210, 210));
        for(int i = 0; i <= 4; ++i) {
            const int gy = plotRect.bottom() - (plotRect.height() * i) / 4;
            p.drawLine(plotRect.left(), gy, plotRect.right(), gy);
            p.setPen(Qt::black);
            p.drawText(QRect(0, gy - 7, leftMargin - 5, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(minPsnr + (maxPsnr - minPsnr) * i / 4, 'f', 0));
            p.drawText(QRect(plotRect.right() + 6, gy - 7, rightMargin - 8, 14), Qt::AlignLeft | Qt::AlignVCenter, QString::number(minSsim + (maxSsim - minSsim) * i / 4, 'f', 2));
            p.setPen(QColor(210, 210, 210));
        }

        const double stepX = double(plotRect.width()) / std::max<std::size_t>(1, frames.size());

        QPainterPath pathPsnrY, pathPsnrU, pathPsnrV;
        QPainterPath pathSsimY, pathSsimU, pathSsimV;
        bool curveStarted = false;

        for(std::size_t i = 0; i < frames.size(); ++i) {
            const auto& f = frames[i];
            if(!f.metricValid) {
                // Missing or incomplete frames must create a visible gap in
                // every series instead of connecting unrelated samples.
                curveStarted = false;
                continue;
            }
            const double cx = plotRect.left() + (i + 0.5) * stepX;
            const auto getY = [&](double val, double minV, double maxV) {
                return plotRect.bottom() - std::clamp((val - minV) / (maxV - minV), 0.0, 1.0) * plotRect.height();
            };

            const double cyPy = getY(f.psnrY, minPsnr, maxPsnr);
            const double cyPu = getY(f.psnrU, minPsnr, maxPsnr);
            const double cyPv = getY(f.psnrV, minPsnr, maxPsnr);

            const double cySy = getY(f.ssimY, minSsim, maxSsim);
            const double cySu = getY(f.ssimU, minSsim, maxSsim);
            const double cySv = getY(f.ssimV, minSsim, maxSsim);

            if(!curveStarted) {
                pathPsnrY.moveTo(cx, cyPy); pathPsnrU.moveTo(cx, cyPu); pathPsnrV.moveTo(cx, cyPv);
                pathSsimY.moveTo(cx, cySy); pathSsimU.moveTo(cx, cySu); pathSsimV.moveTo(cx, cySv);
            } else {
                pathPsnrY.lineTo(cx, cyPy); pathPsnrU.lineTo(cx, cyPu); pathPsnrV.lineTo(cx, cyPv);
                pathSsimY.lineTo(cx, cySy); pathSsimU.lineTo(cx, cySu); pathSsimV.lineTo(cx, cySv);
            }
            curveStarted = true;
        }

        // Draw Curves according to visibility
        if(showSeries[0]) { p.setPen(QPen(QColor(240, 40, 40), 1.5));  p.drawPath(pathPsnrY); } // PSNR Y: Red
        if(showSeries[1]) { p.setPen(QPen(QColor(200, 190, 30), 1.5)); p.drawPath(pathPsnrU); } // PSNR U: Yellow
        if(showSeries[2]) { p.setPen(QPen(QColor(40, 200, 40), 1.5));  p.drawPath(pathPsnrV); } // PSNR V: Green

        if(showSeries[3]) { p.setPen(QPen(QColor(30, 180, 190), 1.5)); p.drawPath(pathSsimY); } // SSIM Y: Cyan
        if(showSeries[4]) { p.setPen(QPen(QColor(40, 50, 200), 1.5));  p.drawPath(pathSsimU); } // SSIM U: Blue
        if(showSeries[5]) { p.setPen(QPen(QColor(190, 30, 190), 1.5)); p.drawPath(pathSsimV); } // SSIM V: Magenta

        // Current Frame Indicator
        if(currentFrame >= 0 && std::size_t(currentFrame) < frames.size()) {
            const int curX = int(plotRect.left() + (currentFrame + 0.5) * stepX);
            p.setPen(QPen(QColor(190, 30, 190), 2.0));
            p.drawLine(curX, plotRect.top(), curX, plotRect.bottom());
            p.setPen(QColor(190, 30, 190));
            p.drawText(curX + 3, plotRect.top() + 10, QString::number(currentFrame));
        }

        // Legend box on top right
        const QRect legendRect(plotRect.right() - 100, plotRect.top() + 5, 95, 100);
        p.fillRect(legendRect, QColor(255, 255, 255, 220));
        p.setPen(QColor(180, 180, 180));
        p.drawRect(legendRect);
        const QString labels[] = {"PSNR Y", "PSNR U", "PSNR V", "SSIM Y", "SSIM U", "SSIM V"};
        const QColor legCols[] = {QColor(240, 40, 40), QColor(200, 190, 30), QColor(40, 200, 40),
                                  QColor(30, 180, 190), QColor(40, 50, 200), QColor(190, 30, 190)};
        for(int k = 0; k < 6; ++k) {
            p.fillRect(legendRect.x() + 5, legendRect.y() + 5 + k * 15, 8, 8, showSeries[k] ? legCols[k] : QColor(180, 180, 180));
            p.setPen(showSeries[k] ? QColor(40, 40, 40) : QColor(150, 150, 150));
            p.drawText(legendRect.x() + 18, legendRect.y() + 13 + k * 15, labels[k]);
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if(frames.empty() || event->button() != Qt::LeftButton) return;
        const int leftMargin = 50, rightMargin = 55;
        const QRect plotRect(leftMargin, 25, width() - leftMargin - rightMargin, height() - 25 - 22);
        const QRect legendRect(plotRect.right() - 100, plotRect.top() + 5, 95, 100);

        if(legendRect.contains(event->pos())) {
            const int itemIdx = (event->pos().y() - (legendRect.y() + 5)) / 15;
            if(itemIdx >= 0 && itemIdx < 6) {
                showSeries[itemIdx] = !showSeries[itemIdx];
                update();
                return;
            }
        }

        const double stepX = double(width() - leftMargin - rightMargin) / std::max<std::size_t>(1, frames.size());
        if(event->pos().x() >= leftMargin && event->pos().x() <= width() - rightMargin) {
            const int idx = qBound(0, int((event->pos().x() - leftMargin) / stepX), int(frames.size() - 1));
            if(frameSelected) frameSelected(idx);
        }
    }
};

// ----------------------------------------------------------------------------
// YuvDiffManager: 调试 YUV 加载与指标计算管理
// ----------------------------------------------------------------------------
class YuvDiffManager {
public:
    QString yuvPath;
    bool isPlanar{true};
    bool isDisplayOrder{true};
    bool useCrop{true};
    int pictureOffset{0};
    int bitDepth{8};
    bool useStreamBitDepth{true};
    std::map<int,ReferenceYuvFormat> frameFormats;
    bool uniformFormatFallback{true};
    bool checkForFileChanges{true};
    QStringList recentFiles;

    YuvDiffManager() {
        loadRecentFiles();
    }

    void loadRecentFiles() {
        QSettings s;
        recentFiles = s.value("recent/yuvFiles").toStringList();
    }

    void saveRecentFiles() {
        QSettings s;
        s.setValue("recent/yuvFiles", recentFiles);
    }

    void addRecentFile(const QString& path) {
        if(path.isEmpty()) return;
        recentFiles.removeAll(path);
        recentFiles.prepend(path);
        while(recentFiles.size() > 10) recentFiles.removeLast();
        saveRecentFiles();
    }

    void clearRecentFiles() {
        recentFiles.clear();
        saveRecentFiles();
    }

    bool isLoaded() const { return !yuvPath.isEmpty() && QFile::exists(yuvPath); }
    bool openYuvFile(const QString& path) {
        if(path.isEmpty() || !QFile::exists(path)) return false;
        yuvPath = path;
        addRecentFile(path);
        return true;
    }
    void close() {
        yuvPath.clear();
    }
    qint64 fileSize() const {
        return QFileInfo(yuvPath).size();
    }

    static double computePsnr(const std::vector<unsigned>& orig, const std::vector<unsigned>& dec, unsigned maxVal) {
        if(orig.empty() || orig.size() != dec.size()) return 0.0;
        double sse = 0.0;
        for(std::size_t i = 0; i < orig.size(); ++i) {
            const double diff = double(orig[i]) - double(dec[i]);
            sse += diff * diff;
        }
        const double mse = sse / orig.size();
        if(mse <= 1e-10) return 100.0;
        return 10.0 * std::log10((double(maxVal) * maxVal) / mse);
    }

    static double computeSsim(const std::vector<unsigned>& orig, const std::vector<unsigned>& dec,
                              int w, int h, unsigned maxVal) {
        if(orig.empty() || orig.size() != dec.size() || w < 8 || h < 8) return 1.0;
        const double c1 = (0.01 * maxVal) * (0.01 * maxVal);
        const double c2 = (0.03 * maxVal) * (0.03 * maxVal);

        double totalSsim = 0.0;
        int blocks = 0;

        for(int y = 0; y + 8 <= h; y += 8) {
            for(int x = 0; x + 8 <= w; x += 8) {
                double sumO = 0.0, sumD = 0.0;
                for(int r = 0; r < 8; ++r) {
                    for(int c = 0; c < 8; ++c) {
                        const int idx = (y + r) * w + (x + c);
                        sumO += orig[idx];
                        sumD += dec[idx];
                    }
                }
                const double muO = sumO / 64.0;
                const double muD = sumD / 64.0;

                double varO = 0.0, varD = 0.0, covOD = 0.0;
                for(int r = 0; r < 8; ++r) {
                    for(int c = 0; c < 8; ++c) {
                        const int idx = (y + r) * w + (x + c);
                        const double dO = orig[idx] - muO;
                        const double dD = dec[idx] - muD;
                        varO += dO * dO;
                        varD += dD * dD;
                        covOD += dO * dD;
                    }
                }
                varO /= 63.0;
                varD /= 63.0;
                covOD /= 63.0;

                const double num = (2.0 * muO * muD + c1) * (2.0 * covOD + c2);
                const double den = (muO * muO + muD * muD + c1) * (varO + varD + c2);
                totalSsim += (den > 0.0 ? num / den : 1.0);
                blocks++;
            }
        }
        return blocks > 0 ? std::clamp(totalSsim / blocks, 0.0, 1.0) : 1.0;
    }

    bool readFrameSamples(int frameIndex, int width, int height,
                          std::vector<unsigned>& outY,
                          std::vector<unsigned>& outU,
                          std::vector<unsigned>& outV) {
        // Metric input currently supports 4:2:0 planar Y/U/V or semiplanar
        // Y/UV (NV12-style) data. Reject unsupported geometry rather than
        // silently interpreting a different layout as valid samples.
        if(!isLoaded() || width <= 0 || height <= 0 || (width & 1) || (height & 1)) return false;
        QFile file(yuvPath);
        if(!file.open(QIODevice::ReadOnly)) return false;

        int sampleBitDepth=bitDepth;
        std::optional<std::int64_t> knownOffset;
        if(!frameFormats.empty()) {
            const auto format=frameFormats.find(frameIndex);
            if(format==frameFormats.end() || format->second.width!=width || format->second.height!=height)return false;
            sampleBitDepth=format->second.bitDepth;
            knownOffset=referenceYuvByteOffset(frameIndex,pictureOffset,frameFormats,uniformFormatFallback);
            if(!knownOffset)return false;
        }
        if(sampleBitDepth<8 || sampleBitDepth>16)return false;
        if(!ReferenceYuvFormat{width,height,sampleBitDepth}.bytes())return false;
        const int bytesPerSample = (sampleBitDepth > 8 ? 2 : 1);
        const qint64 ySize = qint64(width) * height * bytesPerSample;
        const qint64 uvSize = qint64(width / 2) * (height / 2) * bytesPerSample;
        const qint64 frameSize = ySize + 2 * uvSize;

        const qint64 targetIdx = qint64(frameIndex) + pictureOffset;
        if(targetIdx < 0 || (!knownOffset && targetIdx>std::numeric_limits<qint64>::max()/frameSize))return false;
        const qint64 offset=knownOffset?*knownOffset:targetIdx*frameSize;
        if(offset>file.size() || frameSize>file.size()-offset)return false;
        if(!file.seek(offset)) return false;

        QByteArray yData = file.read(ySize);
        QByteArray uData, vData;
        if(isPlanar) {
            uData = file.read(uvSize);
            vData = file.read(uvSize);
            if(uData.size() != uvSize || vData.size() != uvSize) return false;
        } else {
            const QByteArray uvData = file.read(2 * uvSize);
            if(uvData.size() != 2 * uvSize) return false;
            uData.resize(uvSize);
            vData.resize(uvSize);
            // Interleave chroma by sample, not by byte. In a 16-bit
            // container each U/V sample occupies two adjacent bytes.
            const qint64 chromaSamples=uvSize/bytesPerSample;
            for(qint64 i=0;i<chromaSamples;++i) {
                const qint64 componentOffset=i*bytesPerSample;
                const qint64 sourceOffset=2*componentOffset;
                for(int byte=0;byte<bytesPerSample;++byte) {
                    uData[componentOffset+byte]=uvData[sourceOffset+byte];
                    vData[componentOffset+byte]=uvData[sourceOffset+bytesPerSample+byte];
                }
            }
        }
        if(yData.size() != ySize) return false;

        outY.resize(width * height);
        outU.resize((width / 2) * (height / 2));
        outV.resize((width / 2) * (height / 2));

        if(bytesPerSample == 1) {
            for(std::size_t i = 0; i < outY.size(); ++i) outY[i] = static_cast<unsigned char>(yData[i]);
            for(std::size_t i = 0; i < outU.size(); ++i) outU[i] = static_cast<unsigned char>(uData[i]);
            for(std::size_t i = 0; i < outV.size(); ++i) outV[i] = static_cast<unsigned char>(vData[i]);
        } else {
            auto readLe16=[](const QByteArray& data,std::size_t i) {
                const auto lo=static_cast<unsigned char>(data[2*i]);
                const auto hi=static_cast<unsigned char>(data[2*i+1]);
                return unsigned(lo | (unsigned(hi)<<8));
            };
            for(std::size_t i = 0; i < outY.size(); ++i) outY[i] = readLe16(yData,i);
            for(std::size_t i = 0; i < outU.size(); ++i) outU[i] = readLe16(uData,i);
            for(std::size_t i = 0; i < outV.size(); ++i) outV[i] = readLe16(vData,i);
        }
        return true;
    }
};

} // namespace sqa
