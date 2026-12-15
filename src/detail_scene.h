#pragma once
#include <QtWidgets>
#include <cmath>
#include <optional>

// One scene shared by all Details modes. Geometry is in scene coordinates;
// absent decoded stages retain their layout and display an explicit dash.
struct DetailMatrix {
    enum class FillMode { Default, Prediction, Transform, Reconstruction, Reference };
    FillMode fillMode=FillMode::Default;
    QString label;
    QRect block;
    QPointF position;
    QVector<std::optional<qint32>> values;
    QColor color=QColor(150,150,210);
    QString note;
    bool showLabel=true;
    QString missingText=QString::fromUtf8("—");
    QColor missingColor=QColor(110,90,90);
    QColor gridColor=QColor(93,93,157);
    int sampleComponent=-1;
    bool interInterpolation{};
    QVector<bool> used;
    QVector<bool> highlighted;
    QVector<std::optional<qint32>> preFilterValues;
    QVector<QString> sampleTips;
    double noteWidth{0};

    std::optional<QRect> coreRect;
    QColor coreBorderColor=QColor(245, 235, 35);
    QColor paddingTextColor=QColor(150, 155, 165);
    QVector<bool> clampedCells;
    int maxSampleValue{255};

    bool isLevelsMatrix{false};
    bool srccEnabled{false};
    std::optional<QPoint> scanRegion;
    QString headerText;
    QColor headerColor=QColor(245, 235, 35);

    struct BoundaryEdge {
        bool isHor{false};
        int x{0};
        int y{0};
        int length{4};
        QString edgeClass;
        int qp{-1};
        int alphaOffset{};
        int betaOffset{};
        bool parametersAvailable{};
        std::optional<bool> samplesChanged;
        QVector<QString> lineDecisions;
        QVector<std::optional<qint32>> pPre,qPre,pPost,qPost;
    };
    QVector<BoundaryEdge> boundaryEdges;

    struct AlfSubblock {
        int x{0};
        int y{0};
        int width{0};
        int height{0};
        int classification{-1};
        bool enabled{false};
    };
    QVector<AlfSubblock> alfBlocks;
};
class DetailScene final : public QWidget {
public:
    QVector<DetailMatrix> matrices;
    struct Arrow { QPointF from,to;QString text; };
    QVector<Arrow> arrows;
    double scale=1.;
    QPointF offset=QPointF(90,90),last;
    bool dragging=false;
    bool hexNumbers=false;
    QColor backgroundColor=Qt::black;
    struct SampleHit { qsizetype matrix{};QPoint point;bool operator==(const SampleHit&)const=default; };
    std::optional<SampleHit> selectedSample;
    std::optional<SampleHit> hoveredSample;
    std::optional<QPointF> clickedEdgeScenePos;
    QString title;
    std::function<void(std::optional<SampleHit>)> sampleClicked;
    std::function<void(std::optional<SampleHit>)> sampleHovered;
    std::function<void()> viewChanged;
    QPointF pressPosition;
    bool moved=false;
    Qt::MouseButton pressedButton=Qt::NoButton;
    std::function<void()> returnRequested;
    static constexpr double cell=30.;

    QFrame* infoPopup{nullptr};
    QLabel* infoPopupTitle{nullptr};
    QLabel* infoPopupContent{nullptr};

    explicit DetailScene(QWidget* parent=nullptr):QWidget(parent){
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setObjectName("detailScene");

        infoPopup = new QFrame(this);
        infoPopup->setObjectName("infoPopup");
        infoPopup->setStyleSheet("QFrame#infoPopup { background-color: #1a1c20; border: 1.5px solid #606470; border-radius: 4px; } QLabel { color: #f0f0f0; background: transparent; font-family: Consolas, 'Courier New', monospace; }");
        auto* popLayout = new QVBoxLayout(infoPopup);
        popLayout->setContentsMargins(10, 8, 10, 8);
        popLayout->setSpacing(4);
        auto* headLayout = new QHBoxLayout;
        infoPopupTitle = new QLabel(infoPopup);
        infoPopupTitle->setStyleSheet("font-weight: bold; font-size: 11px; color: #f58c1e;");
        auto* closeBtn = new QToolButton(infoPopup);
        closeBtn->setText("×");
        closeBtn->setStyleSheet("color: #aaa; background: transparent; border: none; font-weight: bold; font-size: 14px;");
        connect(closeBtn, &QToolButton::clicked, infoPopup, &QFrame::hide);
        headLayout->addWidget(infoPopupTitle, 1);
        headLayout->addWidget(closeBtn, 0);
        popLayout->addLayout(headLayout);
        infoPopupContent = new QLabel(infoPopup);
        infoPopupContent->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        infoPopupContent->setTextFormat(Qt::PlainText);
        popLayout->addWidget(infoPopupContent);
        infoPopup->hide();
    }
    static inline std::vector<QPoint> getTuDiagonalScan(int width, int height) {
        std::vector<QPoint> scan;
        if(width <= 0 || height <= 0) return scan;
        scan.reserve(width * height);
        const int numLine = width + height - 1;
        for(int l = 0; l < numLine; ++l) {
            if(l % 2 != 0) {
                int x = std::min(l, width - 1);
                int y = std::max(0, l - (width - 1));
                while(x >= 0 && y < height) {
                    scan.push_back(QPoint(x, y));
                    x--;
                    y++;
                }
            } else {
                int y = std::min(l, height - 1);
                int x = std::max(0, l - (height - 1));
                while(y >= 0 && x < width) {
                    scan.push_back(QPoint(x, y));
                    x++;
                    y--;
                }
            }
        }
        return scan;
    }
    struct LevelsScanInfo {
        std::vector<QPoint> fullScan;
        int startIdx{-1};
        int endIdx{-1};
        bool reverse{false};
    };
    static inline LevelsScanInfo levelsScanInfo(const DetailMatrix& m) {
        LevelsScanInfo info;
        const int w = m.block.width();
        const int h = m.block.height();
        if(w <= 0 || h <= 0) return info;
        if(m.srccEnabled) {
            // SRCC (srcc_enable_flag=1): reverse com_init_scan_sr within [0..sr_x] x [0..sr_y],
            // from bottom-right (sr_x, sr_y) down to top-left (0, 0).
            const bool hasRegion = m.scanRegion.has_value();
            const int scanW = hasRegion ? std::clamp(m.scanRegion->x() + 1, 1, w) : w;
            const int scanH = hasRegion ? std::clamp(m.scanRegion->y() + 1, 1, h) : h;
            const auto fwd = getTuDiagonalScan(scanW, scanH);
            const int n = int(fwd.size());
            info.fullScan.resize(n);
            for(int i = 0; i < n; ++i) info.fullScan[i] = fwd[n - 1 - i];
            info.reverse = true;
            if(n == 0) return info;
            if(hasRegion) {
                info.startIdx = 0;
                info.endIdx = n - 1;
            } else {
                for(int i = 0; i < n; ++i) {
                    const QPoint pt = info.fullScan[i];
                    const int idx = pt.y() * w + pt.x();
                    if(idx < m.values.size() && m.values[idx].has_value() && *m.values[idx] != 0) {
                        info.startIdx = i;
                        info.endIdx = n - 1;
                        break;
                    }
                }
            }
        } else {
            // Run-Level (srcc_enable_flag=0): forward diagonal zigzag from top-left (0, 0)
            // up to the last non-zero coefficient (coeff_last=1).
            info.fullScan = getTuDiagonalScan(w, h);
            info.reverse = false;
            const int n = int(info.fullScan.size());
            for(int i = n - 1; i >= 0; --i) {
                const QPoint pt = info.fullScan[i];
                const int idx = pt.y() * w + pt.x();
                if(idx < m.values.size() && m.values[idx].has_value() && *m.values[idx] != 0) {
                    info.startIdx = 0;
                    info.endIdx = i;
                    break;
                }
            }
        }
        return info;
    }
    void clear(){matrices.clear();arrows.clear();selectedSample.reset();hoveredSample.reset();clickedEdgeScenePos.reset();title.clear();if(infoPopup)infoPopup->hide();update();}
    std::optional<SampleHit> sampleAt(QPointF position)const {
        const auto scene=(position-offset)/scale;
        for(qsizetype i=0;i<matrices.size();++i){const auto& m=matrices[i];
            if(!QRectF(m.position,QSizeF(m.block.width()*cell,m.block.height()*cell)).contains(scene))continue;
            const QPoint local(int((scene.x()-m.position.x())/cell),int((scene.y()-m.position.y())/cell));
            if(local.x()<0 || local.y()<0 || local.x()>=m.block.width() || local.y()>=m.block.height())continue;
            const auto index=local.y()*m.block.width()+local.x();
            if(index<m.values.size() && m.values[index])return SampleHit{i,m.block.topLeft()+local};
        }
        return {};
    }
    QPointF samplePosition(const SampleHit& hit)const {
        const auto& m=matrices.at(hit.matrix);const auto local=hit.point-m.block.topLeft();
        return offset+(m.position+QPointF((local.x()+.5)*cell,(local.y()+.5)*cell))*scale;
    }
    void fitContent(){
        if(matrices.isEmpty()){scale=1.;offset=QPointF(90,90);update();return;}
        QRectF bounds=QRectF(matrices.front().position,QSizeF(matrices.front().block.width()*cell,matrices.front().block.height()*cell));
        for(const auto& m:matrices) {
            const double topPad = !m.headerText.isEmpty() ? 42.0 : (m.showLabel ? 24.0 : 0.0);
            const double w = qMax(m.block.width()*cell, m.noteWidth > 0 ? m.noteWidth : 0.0);
            const double h = (m.note.isEmpty() ? (m.block.height()*cell) : (m.block.height()*cell + 160.0)) + topPad;
            bounds=bounds.united(QRectF(QPointF(m.position.x(), m.position.y() - topPad), QSizeF(w, h)));
        }
        if(!title.isEmpty()) {
            const double titleX = matrices.front().position.x();
            bounds = bounds.united(QRectF(titleX, -48.0, double(title.size()) * 9.0, 24.0));
        }
        const double fitScale=qBound(.01,qMin(double(width()-140)/qMax(1.,bounds.width()),double(height()-140)/qMax(1.,bounds.height())),3.0);
        scale=fitScale;offset=QPointF((width()-bounds.width()*scale)/2.-bounds.left()*scale,(height()-bounds.height()*scale)/2.-bounds.top()*scale);update();
    }
    void zoomAt(QPointF position,double factor){
        const double newScale=qBound(.01,scale*factor,3.0);
        if(newScale==scale)return;
        const auto scene=(position-offset)/scale;
        scale=newScale;offset=position-scene*scale;update();
        if(viewChanged)viewChanged();
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);p.fillRect(rect(),backgroundColor);
        p.translate(offset);p.scale(scale,scale);
        if(!title.isEmpty()){
            p.save();
            p.setPen(QColor(220,220,220));
            auto titleFont=QFontDatabase::systemFont(QFontDatabase::FixedFont);
            titleFont.setPixelSize(14);
            p.setFont(titleFont);
            const double titleX = matrices.isEmpty() ? 0.0 : matrices.front().position.x();
            p.drawText(QPointF(titleX, -30), title);
            p.restore();
        }
        const QRectF visibleScene = QRectF(-offset / scale, QSizeF(width() / scale, height() / scale));
        const bool canShowNumber = (cell * scale >= 18.0);
        for(qsizetype mIdx = 0; mIdx < matrices.size(); ++mIdx){
            const auto& m = matrices[mIdx];
            const QRectF matrixScene(m.position.x(), m.position.y(), m.block.width() * cell, m.block.height() * cell);
            const QRectF matrixBounds(m.position.x(), m.position.y() - 40.0,
                                      qMax(m.block.width() * cell, m.noteWidth),
                                      m.block.height() * cell + (m.note.isEmpty() ? 40.0 : 260.0));
            if(!matrixBounds.intersects(visibleScene.adjusted(-120, -120, 120, 120))) continue;
            if(!m.headerText.isEmpty()){
                p.save();
                p.setPen(m.headerColor);
                auto hf = p.font();
                hf.setPixelSize(12);
                hf.setBold(true);
                p.setFont(hf);
                p.drawText(m.position + QPointF(0, -28), m.headerText);
                p.restore();
            }
            if(m.showLabel){p.setPen(QColor(210,210,220));p.drawText(m.position+QPointF(0,-10),m.label);}

            const QRectF isect = matrixScene.intersected(visibleScene);
            const int startX = qBound(0, int(std::floor((isect.left() - m.position.x()) / cell)), m.block.width());
            const int endX = qBound(0, int(std::ceil((isect.right() - m.position.x()) / cell)), m.block.width());
            const int startY = qBound(0, int(std::floor((isect.top() - m.position.y()) / cell)), m.block.height());
            const int endY = qBound(0, int(std::ceil((isect.bottom() - m.position.y()) / cell)), m.block.height());

            for(int y=startY;y<endY;++y)for(int x=startX;x<endX;++x){
                const QRectF r(m.position.x()+x*cell,m.position.y()+y*cell,cell,cell);
                const auto index=y*m.block.width()+x;const auto value=index<m.values.size()?m.values[index]:std::nullopt;
                const bool isPadding = m.coreRect.has_value() && !m.coreRect->contains(x, y);
                const bool isClamped = (index < m.clampedCells.size() && m.clampedCells[index]);
                if(isClamped) {
                    p.fillRect(r, QColor(55, 35, 40, 110));
                } else if(isPadding) {
                    p.fillRect(r, QColor(255, 255, 255, 16));
                }
                p.setPen(QPen(m.gridColor,.7));p.drawRect(r);
                if(canShowNumber){
                    QColor textColor = value
                        ? (index<m.used.size() && !m.used[index]
                            ? QColor(105,105,105)
                            : (isPadding ? m.paddingTextColor : m.color))
                        : m.missingColor;
                    if(index < m.highlighted.size() && m.highlighted[index]) {
                        textColor = QColor(245, 235, 35); // Yellow text for modified pixels!
                    }
                    p.setPen(textColor);
                    const auto text=value?(hexNumbers?(*value<0?"-"+QString::number(-qint64(*value),16):QString::number(*value,16)):QString::number(*value)):m.missingText;
                    p.drawText(r,Qt::AlignCenter,text);
                } else if(value.has_value()){
                    const QRectF inner = (cell * scale >= 8.0) ? r.adjusted(2.0, 2.0, -2.0, -2.0) : r;
                    QColor fill;
                    if(index < m.highlighted.size() && m.highlighted[index]) {
                        fill = QColor(245, 235, 35); // Solid bright yellow for modified pixels in DBK, SAO, ALF!
                    } else if(m.fillMode == DetailMatrix::FillMode::Prediction){
                        double norm = qBound(0.0, double(*value) / 255.0, 1.0);
                        fill = QColor(int(20 + norm * 28), int(30 + norm * 178), int(20 + norm * 28));
                    } else if(m.fillMode == DetailMatrix::FillMode::Transform){
                        if(*value != 0){
                            double norm = qBound(0.0, std::log2(1.0 + std::abs(*value)) / 8.0, 1.0);
                            fill = QColor(int(100 + norm * 155), int(100 + norm * 155), int(20 + norm * 15));
                        }
                    } else if(m.fillMode == DetailMatrix::FillMode::Reference){
                        const double maxVal = double(std::max(1, m.maxSampleValue));
                        const double norm = qBound(0.0, double(*value) / maxVal, 1.0);
                        const int baseR = 24, baseG = 24, baseB = 30;
                        fill = QColor(
                            int(baseR + norm * (m.color.red() - baseR)),
                            int(baseG + norm * (m.color.green() - baseG)),
                            int(baseB + norm * (m.color.blue() - baseB)),
                            isPadding ? 155 : 255
                        );
                    } else if(m.fillMode == DetailMatrix::FillMode::Reconstruction){
                        double norm = qBound(0.0, double(*value) / 255.0, 1.0);
                        fill = QColor(int(40 + norm * 90), int(40 + norm * 90), int(55 + norm * 165));
                    } else {
                        double norm = qBound(0.0, double(*value) / 255.0, 1.0);
                        fill = QColor(int(40 + norm * 90), int(40 + norm * 90), int(55 + norm * 165));
                    }
                    if(fill.isValid()) p.fillRect(inner, fill);
                }
            }

            if(m.coreRect.has_value() && m.coreRect->isValid() &&
               *m.coreRect != QRect(0, 0, m.block.width(), m.block.height())) {
                p.save();
                const QRectF coreScene(
                    m.position.x() + m.coreRect->x() * cell,
                    m.position.y() + m.coreRect->y() * cell,
                    m.coreRect->width() * cell,
                    m.coreRect->height() * cell
                );
                p.setPen(QPen(m.coreBorderColor, 2.0));
                p.setBrush(Qt::NoBrush);
                p.drawRect(coreScene);
                p.restore();
            }

            // Draw retained ALF regions; no synthetic class or orientation markers.
            if(!m.alfBlocks.isEmpty()){
                for(const auto& sub : m.alfBlocks) {
                    const QRectF subRect(m.position.x() + sub.x * cell, m.position.y() + sub.y * cell, sub.width * cell, sub.height * cell);
                    const QColor boxCol = sub.enabled ? QColor(50,220,50) : QColor(100,100,100);
                    p.setPen(QPen(boxCol, 1.0));
                    p.drawRect(subRect);
                    if(subRect.width() > 28 && subRect.height() > 16){
                        p.setPen(boxCol);
                        auto font=p.font(); font.setPixelSize(10); p.setFont(font);
                        if(!canShowNumber) {
                            p.drawText(subRect, Qt::AlignCenter, !sub.enabled ? QString("OFF") : sub.classification>=0 ? QString("C%1").arg(sub.classification) : QString("ON"));
                        } else {
                            p.drawText(subRect.adjusted(3, 2, -3, -2), Qt::AlignTop | Qt::AlignLeft, !sub.enabled ? QString("OFF") : sub.classification>=0 ? QString("C%1").arg(sub.classification) : QString("ON"));
                        }
                    }
                }
            }

            // Draw Loop Filter boundary edges
            if(!m.boundaryEdges.isEmpty()){
                for(const auto& be : m.boundaryEdges) {
                    p.setPen(QPen(QColor(245, 140, 30), 1.5, Qt::DashLine));
                    if(be.isHor) {
                        const QPointF p1(m.position.x() + be.x * cell, m.position.y() + be.y * cell);
                        const QPointF p2(m.position.x() + (be.x + be.length) * cell, m.position.y() + be.y * cell);
                        p.drawLine(p1, p2);
                    } else {
                        const QPointF p1(m.position.x() + be.x * cell, m.position.y() + be.y * cell);
                        const QPointF p2(m.position.x() + be.x * cell, m.position.y() + (be.y + be.length) * cell);
                        p.drawLine(p1, p2);
                    }
                }
            }

            // Draw scan order lines in Levels matrix:
            // - SRCC=1: reverse zigzag within [0..sr_x] x [0..sr_y] from (sr_x, sr_y) to (0, 0).
            // - SRCC=0: forward zigzag from (0, 0) to the last non-zero coefficient.
            if(m.isLevelsMatrix && cell >= 10.0 && m.block.width() > 0 && m.block.height() > 0) {
                p.save();
                p.setRenderHint(QPainter::Antialiasing, true);

                const int w = m.block.width();
                const int h = m.block.height();
                const auto scanInfo = levelsScanInfo(m);
                const int totalCoeffs = int(scanInfo.fullScan.size());

                // Check if currently selected pixel belongs to this matrix
                const bool isMatrixSelected = selectedSample.has_value() && selectedSample->matrix == mIdx;
                const QPoint selLocal = isMatrixSelected ? (selectedSample->point - m.block.topLeft()) : QPoint(-1, -1);

                int selScanIdx = -1;
                if(isMatrixSelected && selLocal.x() >= 0 && selLocal.x() < w &&
                   selLocal.y() >= 0 && selLocal.y() < h) {
                    for(int i = 0; i < totalCoeffs; ++i) {
                        if(scanInfo.fullScan[i] == selLocal) {
                            selScanIdx = i;
                            break;
                        }
                    }
                }

                if(scanInfo.startIdx >= 0 && scanInfo.endIdx > scanInfo.startIdx) {
                    struct HighlightArrow {
                        QPointF from, to;
                        QColor color;
                    };
                    QVector<HighlightArrow> highlights;

                    auto drawArrow = [](QPainter& painter, const QPointF& pt1, const QPointF& pt2, const QColor& color, double penWidth, double arrowLen) {
                        painter.setPen(QPen(color, penWidth));
                        painter.setBrush(color);
                        painter.drawLine(pt1, pt2);
                        const double angle = std::atan2(pt2.y() - pt1.y(), pt2.x() - pt1.x());
                        const QPointF a1 = pt2 - QPointF(arrowLen * std::cos(angle - 0.4), arrowLen * std::sin(angle - 0.4));
                        const QPointF a2 = pt2 - QPointF(arrowLen * std::cos(angle + 0.4), arrowLen * std::sin(angle + 0.4));
                        QPolygonF poly;
                        poly << pt2 << a1 << a2;
                        painter.drawPolygon(poly);
                    };

                    const bool selInActivePath = selScanIdx >= scanInfo.startIdx && selScanIdx <= scanInfo.endIdx;
                    for(int i = scanInfo.startIdx; i < scanInfo.endIdx; ++i) {
                        const QPoint pA = scanInfo.fullScan[i];
                        const QPoint pB = scanInfo.fullScan[i + 1];

                        const QPointF pt1(m.position.x() + (pA.x() + 0.5) * cell, m.position.y() + (pA.y() + 0.5) * cell);
                        const QPointF pt2(m.position.x() + (pB.x() + 0.5) * cell, m.position.y() + (pB.y() + 0.5) * cell);

                        if(selInActivePath) {
                            if(i + 1 == selScanIdx) {
                                // Incoming arrow to selected pixel -> Purple (#e11ee1)
                                highlights.append({pt1, pt2, QColor(225, 30, 225)});
                                continue;
                            } else if(i == selScanIdx) {
                                // Outgoing arrow from selected pixel -> Sky Blue (#00d2e6)
                                highlights.append({pt1, pt2, QColor(0, 210, 230)});
                                continue;
                            }
                        }

                        // Normal scan arrow -> Red (#e62828)
                        drawArrow(p, pt1, pt2, QColor(230, 40, 40), 1.2, 5.0);
                    }

                    // Draw highlighted incoming (purple) and outgoing (sky blue) arrows on top
                    for(const auto& ha : highlights) {
                        drawArrow(p, ha.from, ha.to, ha.color, 2.2, 6.5);
                    }
                }

                p.restore();
            }

            if(!m.note.isEmpty()){
                p.save();
                p.setPen(QColor(230,230,235));
                p.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
                const double nWidth = m.noteWidth > 0 ? m.noteWidth : qMax(460., m.block.width() * cell);
                p.drawText(QRectF(m.position+QPointF(0,m.block.height()*cell+18),QSizeF(nWidth,600)),Qt::AlignLeft|Qt::TextWordWrap,m.note);
                p.restore();
            }
        }
        if(clickedEdgeScenePos) {
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(QColor(225, 30, 225), 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(*clickedEdgeScenePos, 8.0, 8.0);
            p.drawLine(clickedEdgeScenePos->x() - 12, clickedEdgeScenePos->y(), clickedEdgeScenePos->x() + 12, clickedEdgeScenePos->y());
            p.drawLine(clickedEdgeScenePos->x(), clickedEdgeScenePos->y() - 12, clickedEdgeScenePos->x(), clickedEdgeScenePos->y() + 12);
            p.restore();
        }
        if(hoveredSample && hoveredSample->matrix<matrices.size()){
            const auto center=(samplePosition(*hoveredSample)-offset)/scale;
            p.fillRect(QRectF(center-QPointF(cell/2,cell/2),QSizeF(cell,cell)).adjusted(1,1,-1,-1),QColor(70,95,120,180));
        }
        if(selectedSample && selectedSample->matrix<matrices.size()){
            const auto center=(samplePosition(*selectedSample)-offset)/scale;
            p.setPen(QPen(QColor(225,30,225),2));
            p.drawRect(QRectF(center-QPointF(cell/2,cell/2),QSizeF(cell,cell)));
        }
        for(const auto& a : arrows) {
            p.setPen(QPen(QColor(245, 235, 35), 1.5));
            p.setBrush(QColor(245, 235, 35));
            p.drawLine(a.from, a.to);
            QPolygonF head;
            head << a.to << (a.to + QPointF(-4, -9)) << (a.to + QPointF(4, -9));
            p.drawPolygon(head);
            p.setPen(QColor(245, 235, 35));
            p.drawText(QRectF(a.from + QPointF(16, 6), QSizeF(320, 160)), Qt::TextWordWrap, a.text);
        }
        p.setBrush(Qt::NoBrush);
    }
    void wheelEvent(QWheelEvent* e) override {zoomAt(e->position(),std::pow(1.2,e->angleDelta().y()/120.));e->accept();}
    void mousePressEvent(QMouseEvent* e) override {
        if(e->button()==Qt::RightButton){if(returnRequested)returnRequested();return;}
        if(e->button()==Qt::LeftButton || e->button()==Qt::MiddleButton){dragging=true;moved=false;pressedButton=e->button();pressPosition=last=e->position();}
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if(dragging){
            if(!moved && (pressedButton==Qt::MiddleButton || QLineF(pressPosition,e->position()).length()>=QApplication::startDragDistance())){moved=true;last=pressPosition;}
            if(moved){offset+=e->position()-last;setCursor(Qt::ClosedHandCursor);update();if(viewChanged)viewChanged();}
            last=e->position();return;
        }
        const auto hit=sampleAt(e->position());
        if(hit!=hoveredSample){
            hoveredSample=hit;
            update();
            if(sampleHovered)sampleHovered(hit);
        }
        const auto scene=(e->position()-offset)/scale;
        for(const auto& m:matrices)if(QRectF(m.position,QSizeF(m.block.width()*cell,m.block.height()*cell)).contains(scene)){
            setToolTip(m.label+(m.note.isEmpty()?QString():"\n"+m.note));return;
        }
        setToolTip({});
    }
    void leaveEvent(QEvent*) override {
        if(hoveredSample){
            hoveredSample.reset();
            update();
            if(sampleHovered)sampleHovered({});
        }
    }
    void triggerFirstBoundaryClick() {
        for(const auto& m : matrices) {
            for(const auto& be : m.boundaryEdges) {
                QPointF pt;
                if(be.isHor) pt = QPointF(m.position.x() + be.x * cell + be.length * cell * 0.5, m.position.y() + be.y * cell);
                else pt = QPointF(m.position.x() + be.x * cell, m.position.y() + be.y * cell + be.length * cell * 0.5);
                const QPointF widgetPos = pt * scale + offset;
                QMouseEvent pr(QEvent::MouseButtonPress, widgetPos, widgetPos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                mousePressEvent(&pr);
                QMouseEvent rel(QEvent::MouseButtonRelease, widgetPos, widgetPos, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                mouseReleaseEvent(&rel);
                return;
            }
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const bool clicked=dragging && !moved && pressedButton==Qt::LeftButton && e->button()==pressedButton && QLineF(pressPosition,e->position()).length()<QApplication::startDragDistance();
        dragging=false;pressedButton=Qt::NoButton;unsetCursor();
        if(clicked) {
            const auto scene = (e->position() - offset) / scale;
            bool hitEdge = false;
            for(const auto& m : matrices) {
                for(const auto& be : m.boundaryEdges) {
                    QRectF lineR;
                    if(be.isHor) lineR = QRectF(m.position.x() + be.x * cell, m.position.y() + be.y * cell - 12, be.length * cell, 24);
                    else lineR = QRectF(m.position.x() + be.x * cell - 12, m.position.y() + be.y * cell, 24, be.length * cell);
                    if(lineR.contains(scene)) {
                        clickedEdgeScenePos = scene;
                        update();

                        auto grid=[&](const QVector<std::optional<qint32>>& pValues,
                                       const QVector<std::optional<qint32>>& qValues) {
                            QString out;
                            for(int r=0;r<4;++r) {
                                for(int c=0;c<4;++c) {
                                    const int index=r*4+c;
                                    const auto value=index<pValues.size()?pValues[index]:std::nullopt;
                                    out+=value?QString("%1 ").arg(*value,3):QString("— ");
                                }
                                out+="| ";
                                for(int c=0;c<4;++c) {
                                    const int index=r*4+c;
                                    const auto value=index<qValues.size()?qValues[index]:std::nullopt;
                                    out+=value?QString("%1 ").arg(*value,3):QString("— ");
                                }
                                out+="\n";
                            }
                            return out;
                        };
                        const QString sampleGridStr="P (pre-filter)       | Q (pre-filter)\n"+grid(be.pPre,be.qPre)+
                                                    "P (post-filter)      | Q (post-filter)\n"+grid(be.pPost,be.qPost);
                        infoPopupTitle->setText(QString("Deblocking Boundary (%1)").arg(be.isHor ? "Horizontal" : "Vertical"));
                        const auto changedText=be.samplesChanged?(*be.samplesChanged?"YES":"NO"):"N/A";
                        const int lineIndex=be.lineDecisions.isEmpty()?0:(be.isHor?qBound(0,int((scene.x()-(m.position.x()+be.x*cell))/cell),be.lineDecisions.size()-1)
                                                          :qBound(0,int((scene.y()-(m.position.y()+be.y*cell))/cell),be.lineDecisions.size()-1));
                        const QString lineDecision=be.lineDecisions.isEmpty()?"Line decision unavailable":be.lineDecisions[lineIndex];
                        QString content = sampleGridStr +
                                          "-----------------------------\n" +
                                          QString("  Core edge class: %1\n  QP: %2\n  alpha_c_offset: %3\n  beta_offset: %4\n  P/Q support changed: %5\n  %6\n  bS/tC: not used by this SVAC3 core filter")
                                              .arg(be.edgeClass).arg(be.qp>=0?QString::number(be.qp):QString("N/A"))
                                              .arg(be.parametersAvailable?QString::number(be.alphaOffset):QString("N/A"))
                                              .arg(be.parametersAvailable?QString::number(be.betaOffset):QString("N/A"))
                                              .arg(changedText).arg(lineDecision);
                        infoPopupContent->setText(content);
                        infoPopup->adjustSize();
                        QPoint pos = e->position().toPoint() + QPoint(15, 15);
                        if(pos.x() + infoPopup->width() > width()) pos.setX(std::max(10, width() - infoPopup->width() - 10));
                        if(pos.y() + infoPopup->height() > height()) pos.setY(std::max(10, height() - infoPopup->height() - 10));
                        infoPopup->move(pos);
                        infoPopup->show();
                        infoPopup->raise();
                        hitEdge = true;
                        break;
                    }
                }
                if(hitEdge) break;
            }
            if(!hitEdge) {
                clickedEdgeScenePos.reset();
                update();
                const auto hit = sampleAt(e->position());
                if(sampleClicked) sampleClicked(hit);
                if(hit && hit->matrix < matrices.size()) {
                    selectedSample = hit;
                    update();
                    const auto& m = matrices[hit->matrix];
                    const auto local = hit->point - m.block.topLeft();
                    const int index = local.y() * m.block.width() + local.x();
                    infoPopupTitle->setText(QString("Sample Details at (%1, %2)").arg(hit->point.x()).arg(hit->point.y()));
                    QString content;
                    if(index < m.values.size() && m.values[index].has_value()) {
                        const int postVal = *m.values[index];
                        if(index < m.preFilterValues.size() && m.preFilterValues[index].has_value()) {
                            const int preVal = *m.preFilterValues[index];
                            const int delta = postVal - preVal;
                            content += QString("Pre-filter Value:   %1\nPost-filter Value:  %2\nFilter Delta:       %3%4\n")
                                           .arg(preVal).arg(postVal).arg(delta >= 0 ? "+" : "").arg(delta);
                        } else {
                            content += QString("Sample Value:       %1\n").arg(postVal);
                        }
                    }
                    if(!m.label.isEmpty()) content += QString("Matrix: %1\n").arg(m.label);
                    if(!m.note.isEmpty()) content += QString("Note: %1\n").arg(m.note);
                    if(m.isLevelsMatrix && m.block.width() > 0 && m.block.height() > 0) {
                        const auto scanInfo = levelsScanInfo(m);
                        const int totalCoeffs = int(scanInfo.fullScan.size());
                        int scanIdx = -1;
                        for(int k = 0; k < totalCoeffs; ++k) {
                            if(scanInfo.fullScan[k] == local) {
                                scanIdx = k;
                                break;
                            }
                        }
                        if(scanIdx >= 0) {
                            content += QString("Scan Order (%1): %2 / %3\n")
                                           .arg(scanInfo.reverse ? "Reverse" : "Forward")
                                           .arg(scanIdx)
                                           .arg(totalCoeffs - 1);
                        } else if(m.srccEnabled && m.scanRegion.has_value()) {
                            content += QString("Scan Order: Outside scan region (%1, %2)\n").arg(m.scanRegion->x()).arg(m.scanRegion->y());
                        }
                    }
                    if(index < m.sampleTips.size() && !m.sampleTips[index].isEmpty()) content += m.sampleTips[index];

                    infoPopupContent->setText(content.trimmed());
                    infoPopup->adjustSize();
                    QPoint pos = e->position().toPoint() + QPoint(15, 15);
                    if(pos.x() + infoPopup->width() > width()) pos.setX(std::max(10, width() - infoPopup->width() - 10));
                    if(pos.y() + infoPopup->height() > height()) pos.setY(std::max(10, height() - infoPopup->height() - 10));
                    infoPopup->move(pos);
                    infoPopup->show();
                    infoPopup->raise();
                } else {
                    selectedSample.reset();
                    update();
                    if(infoPopup) infoPopup->hide();
                }
            }
        }
    }
};
