#pragma once

#include <QWidget>
#include <QStackedWidget>
#include <QScrollArea>
#include <QToolBar>
#include <QToolButton>
#include <QComboBox>
#include <QSpinBox>
#include <QLabel>
#include <QAction>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <vector>
#include "stream_views.h"

namespace sqa {

class StreamDockWidget : public QWidget {
    Q_OBJECT
public:
    explicit StreamDockWidget(QWidget* parent = nullptr);

    void setFrames(const std::vector<StreamFrameItem>& frames, int currentDecodeIndex = -1);
    void setCurrentFrame(int decodeIndex);
    void updateFrameThumbnail(std::size_t index, const QImage& thumb);
    void setFrameCount(int count);
    void clearMetrics();

    int currentModeIndex() const;
    void setModeIndex(int idx);

    bool isDisplayOrder() const;
    void setDisplayOrder(bool displayOrder);

    bool showActiveRefs() const;
    void setShowActiveRefs(bool show);

    ThumbnailsViewWidget* thumbnailsView() const { return m_thumbnailsView; }
    BarsViewWidget* barsView() const { return m_barsView; }
    HierarchyViewWidget* hierarchyView() const { return m_hierarchyView; }
    BufferViewWidget* bufferView() const { return m_bufferView; }
    MetricViewWidget* metricView() const { return m_metricView; }

signals:
    void frameSelected(int decodeIndex);
    void requestRunAnalysis();
    void displayOrderChanged(bool displayOrder);
    void showActiveRefsChanged(bool showActiveRefs);

private:
    void updateToolbarVisibility(int idx);

    QStackedWidget* m_stack{nullptr};
    QComboBox* m_modeCombo{nullptr};
    QSpinBox* m_frameSpinBox{nullptr};

    ThumbnailsViewWidget* m_thumbnailsView{nullptr};
    QScrollArea* m_thumbnailsScroll{nullptr};

    BarsViewWidget* m_barsView{nullptr};
    QScrollArea* m_barsScroll{nullptr};

    HierarchyViewWidget* m_hierarchyView{nullptr};
    QScrollArea* m_hierScroll{nullptr};

    BufferViewWidget* m_bufferView{nullptr};
    MetricViewWidget* m_metricView{nullptr};

    QAction* m_runAnalysisAct{nullptr};
    QAction* m_displayOrderAct{nullptr};
    QAction* m_activeRefsAct{nullptr};
    QAction* m_changeTrackAct{nullptr};
    QAction* m_columnsAct{nullptr};
    QAction* m_hrdAct{nullptr};

    QAction* m_dispBtnAct{nullptr};
    QAction* m_refsBtnAct{nullptr};
    QAction* m_trackBtnAct{nullptr};
    QAction* m_colBtnAct{nullptr};
    QAction* m_hrdBtnAct{nullptr};
    QAction* m_prevAct{nullptr};
    QAction* m_nextAct{nullptr};
    QAction* m_picLabelAct{nullptr};
    QAction* m_frameNumberAct{nullptr};
    QAction* m_sepAct{nullptr};

    QToolButton* m_runAnalysisBtn{nullptr};
    QToolButton* m_dispBtn{nullptr};
    QToolButton* m_refsBtn{nullptr};
    QToolButton* m_trackBtn{nullptr};
    QToolButton* m_colBtn{nullptr};
    QToolButton* m_hrdBtn{nullptr};
    QLabel* m_picLabel{nullptr};

    bool m_showActiveRefs{true};
    int m_currentDecodeIndex{-1};
};

} // namespace sqa
