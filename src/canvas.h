#pragma once

#include <QtWidgets>
#include <cmath>
#include <array>
#include <vector>
#include <memory>
#include <optional>
#include <functional>

#include "decoded_picture_view.h"
#include "detail_scene.h"
#include "interpolation_details.h"
#include "prediction_ui.h"
#include "prediction_details.h"
#include "reference_details.h"

class Canvas final : public QWidget {
public:
    std::array<std::optional<sqa::SamplePlane>,3> samples;
    std::shared_ptr<const sqa::FilteredPicture> filterStages;
    std::vector<sqa::DecodedInterLeaf> interLeaves;
    std::array<std::vector<std::shared_ptr<const sqa::DecodedReferenceFrame>>,2> predictionReferences;
    QVector<sqa::CodingNode> codingNodes;
    std::vector<std::vector<sqa::CodingPathNode>> codingPaths;
    bool cycleSelection{};
    QString mode="Reconstruction", file,decodeState;
    QImage reconstruction,prediction,yuv,deblockedImage,saoImage,residual;
    QVector<TransformBlockView> transforms;
    QVector<MotionVectorView> motionVectors;
    std::optional<QPoint> selectedPixel;
    QVector<DecodedBlockView> blocks;
    std::optional<QRect> selectedBlock;
    std::optional<QRect> hoveredBlock;
    std::optional<QPoint> lastHoverPt;
    bool leftDragging{};
    QPoint dragStartPos;
    std::function<void(const QPoint&)> pixelSelected;
    std::function<void(const std::optional<QPoint>&)> pixelHovered;
    std::function<void(const QString&)> modeRequested;
    DetailScene* details=new DetailScene(this);
    InterpolationPopup* interpolationPopup=new InterpolationPopup(details);
    std::shared_ptr<const sqa::DecodedReferenceFrame> interpolationReference,referenceView;
    QImage referenceImage;
    std::function<void(std::shared_ptr<const sqa::DecodedReferenceFrame>,QPoint)> referenceRequested;
    std::function<void()> returnToPrediction;
    std::function<void(bool)> fullScreenRequested;
    QAction* fsAction = nullptr;
    QAction* referenceBack{};
    QList<QAction*> pictureOnlyControls;
    std::array<QVector<DecodedBlockView>,2> chromaBlocks;
    QTabBar* stages=new QTabBar(this);
    bool detailVisible{};
    QString detailKey;
    bool showPicture=true,showInfo=true;
    bool hexNumbers=false;
    unsigned ctuSize=128;
    int currentQp{28};
    QString selectedComponent="YUV";
    QImage extractComponentImage(const QImage& src, const QString& comp) const;
    enum class TransformTreeFilter { LC = 0, L = 1, C = 2 };
    TransformTreeFilter transformTreeFilter{TransformTreeFilter::LC};
    QTabBar* transformTreeTabBar{nullptr};
    QAction* transformTreeAction{nullptr};
    std::vector<sqa::DecodedChromaLeaf> chromaLeaves;
    QAction *pictureAction{},*infoAction{},*detailAction{},*playAction{};
    void setPlaying(bool playing);
    QMenu* infoMenu=new QMenu(this);
    QToolButton* modeButton=nullptr;
    sqa::EdgeMap edges{0, 0};
    QMap<QString,bool> layers{{"Picture Boundary",true},{"Tile Grid",true},{"Slice Grid",true},{"Block Grid",true},{"Block Split Grid",true},{"Block Info",true},{"MV",true},{"Pixel Grid",false}};
    std::function<void(int)> navigate;
    QString number(int n) const;
    bool layer(const QString& name) const;
    void rebuildInfoMenu();
    QToolBar* controls=new QToolBar(this);
    // Bottom row container: lets the toolbar and the stage tab bar share the
    // width, so QToolBar can fall back to its extension menu instead of
    // clipping the trailing buttons on a narrow window.
    QWidget* bottomBar=nullptr;
    double zoom=1.0;
    QPoint pan,lastPan;
    bool panning{};
    void fitPicture();
    QRect imageViewport() const;
    void zoomAt(const QPoint& anchor, double factor);
    explicit Canvas(QWidget* parent = nullptr);
    std::optional<DetailScene::SampleHit> activePredictionSampleHit;
    void closeInterpolationPopup();
    void positionInterpolationPopup();
    void activatePredictionSample(std::optional<DetailScene::SampleHit> hit);
    void updateDetailControls();
    bool isInterPixel(const QPoint& point) const;
    void updateDetailActionEnabled();
    void closeDetails();
    QRect predictionRegion(const DecodedBlockView& block) const;
    bool openDetails();
    void setMode(const QString& name);
    void layoutDetails();
    void resizeEvent(QResizeEvent* event) override;
    QRect pictureRect() const;
    const QImage* activeImage() const;
    void exportToImage();
    void exportToNonScaledImage();
    void exportToSvg();
    void exportBlockSyntax();
    void clearPicture();
    void setPicture(const DecodedPictureView& picture);
    void paintEvent(QPaintEvent* event) override;
    std::optional<QPoint> picturePoint(const QPoint& widgetPoint) const;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
};

