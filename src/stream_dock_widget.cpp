#include "stream_dock_widget.h"
#include <QCoreApplication>

namespace sqa {

StreamDockWidget::StreamDockWidget(QWidget* parent) : QWidget(parent) {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // 1. Initialize Views and ScrollAreas
    m_thumbnailsView = new ThumbnailsViewWidget(this);
    m_thumbnailsScroll = new QScrollArea(this);
    m_thumbnailsScroll->setWidget(m_thumbnailsView);
    m_thumbnailsScroll->setWidgetResizable(true);
    m_thumbnailsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_thumbnailsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_thumbnailsScroll->setStyleSheet("background-color: #ffffff; border: none;");

    m_barsView = new BarsViewWidget(this);
    m_barsScroll = new QScrollArea(this);
    m_barsScroll->setWidget(m_barsView);
    m_barsScroll->setWidgetResizable(true);
    m_barsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_barsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_barsScroll->setStyleSheet("background-color: #ffffff; border: none;");

    m_hierarchyView = new HierarchyViewWidget(this);
    m_hierScroll = new QScrollArea(this);
    m_hierScroll->setWidget(m_hierarchyView);
    m_hierScroll->setWidgetResizable(true);
    m_hierScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_hierScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_hierScroll->setStyleSheet("background-color: #ffffff; border: none;");

    m_bufferView = new BufferViewWidget(this);
    m_metricView = new MetricViewWidget(this);

    // 2. StackedWidget
    m_stack = new QStackedWidget(this);
    m_stack->addWidget(m_thumbnailsScroll); // 0: Thumbnails
    m_stack->addWidget(m_barsScroll);       // 1: Bars
    m_stack->addWidget(m_metricView);       // 2: Metric
    m_stack->addWidget(m_bufferView);       // 3: Buffer
    m_stack->addWidget(m_hierScroll);       // 4: Hierarchy

    // 3. Toolbar
    auto* toolbar = new QToolBar(this);
    toolbar->setStyleSheet("QToolBar { spacing: 4px; padding: 2px; }");

    m_modeCombo = new QComboBox(this);
    m_modeCombo->addItems({"Thumbnails", "Bars", "Metric", "Buffer", "Hierarchy"});
    m_modeCombo->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px;");
    toolbar->addWidget(m_modeCombo);

    m_runAnalysisBtn = new QToolButton(this);
    m_runAnalysisBtn->setText(QString::fromUtf8("📊"));
    m_runAnalysisBtn->setToolTip("Run full stream analysis / Calculate metrics");
    m_runAnalysisBtn->setStyleSheet("font-size: 13px; font-weight: bold; padding: 2px 5px;");
    connect(m_runAnalysisBtn, &QToolButton::clicked, this, &StreamDockWidget::requestRunAnalysis);
    m_runAnalysisAct = toolbar->addWidget(m_runAnalysisBtn);

    m_displayOrderAct = new QAction("Display", this);
    m_displayOrderAct->setCheckable(true);
    m_displayOrderAct->setChecked(false);
    m_displayOrderAct->setToolTip("Toggle Display / Decode picture order");
    m_dispBtn = new QToolButton(this);
    m_dispBtn->setDefaultAction(m_displayOrderAct);
    m_dispBtn->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px; padding: 1px 4px;");
    m_dispBtnAct = toolbar->addWidget(m_dispBtn);

    m_activeRefsAct = new QAction("ActiveRefs", this);
    m_activeRefsAct->setCheckable(true);
    m_activeRefsAct->setChecked(true);
    m_activeRefsAct->setToolTip("Show active reference arrows");
    m_refsBtn = new QToolButton(this);
    m_refsBtn->setDefaultAction(m_activeRefsAct);
    m_refsBtn->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px; padding: 1px 4px;");
    m_refsBtnAct = toolbar->addWidget(m_refsBtn);

    m_changeTrackAct = new QAction("Change Track", this);
    m_changeTrackAct->setEnabled(false);
    m_trackBtn = new QToolButton(this);
    m_trackBtn->setDefaultAction(m_changeTrackAct);
    m_trackBtn->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px; padding: 1px 4px;");
    m_trackBtnAct = toolbar->addWidget(m_trackBtn);

    m_columnsAct = new QAction("Columns", this);
    m_columnsAct->setCheckable(true);
    m_columnsAct->setChecked(true);
    m_columnsAct->setToolTip("Toggle Bitrate columns in Buffer view");
    m_colBtn = new QToolButton(this);
    m_colBtn->setDefaultAction(m_columnsAct);
    m_colBtn->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px; padding: 1px 4px;");
    m_colBtnAct = toolbar->addWidget(m_colBtn);

    m_hrdAct = new QAction("HRD", this);
    m_hrdAct->setCheckable(true);
    m_hrdAct->setChecked(false);
    m_hrdAct->setToolTip("Toggle HRD buffer fullness curve");
    m_hrdBtn = new QToolButton(this);
    m_hrdBtn->setDefaultAction(m_hrdAct);
    m_hrdBtn->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px; padding: 1px 4px;");
    m_hrdBtnAct = toolbar->addWidget(m_hrdBtn);

    m_sepAct = toolbar->addSeparator();

    m_picLabel = new QLabel("Picture: ", this);
    m_picLabelAct = toolbar->addWidget(m_picLabel);

    m_frameSpinBox = new QSpinBox(this);
    m_frameSpinBox->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px;");
    m_frameNumberAct = toolbar->addWidget(m_frameSpinBox);

    m_prevAct = toolbar->addAction("Previous", this, [this]{
        if(m_frameSpinBox->value() > m_frameSpinBox->minimum()) {
            m_frameSpinBox->setValue(m_frameSpinBox->value() - 1);
        }
    });
    m_nextAct = toolbar->addAction("Next", this, [this]{
        if(m_frameSpinBox->value() < m_frameSpinBox->maximum()) {
            m_frameSpinBox->setValue(m_frameSpinBox->value() + 1);
        }
    });

    mainLayout->addWidget(toolbar);
    mainLayout->addWidget(m_stack);

    // 4. Connect Signals and Slots
    auto onFrameSelect = [this](int decIdx){
        if(decIdx >= 0) {
            QSignalBlocker blocker(m_frameSpinBox);
            m_frameSpinBox->setValue(decIdx);
        }
        emit frameSelected(decIdx);
    };

    m_thumbnailsView->frameSelected = onFrameSelect;
    m_barsView->frameSelected = onFrameSelect;
    m_hierarchyView->frameSelected = onFrameSelect;
    m_bufferView->frameSelected = onFrameSelect;
    m_metricView->frameSelected = onFrameSelect;

    connect(m_frameSpinBox, &QSpinBox::valueChanged, this, [this](int val){
        emit frameSelected(val);
    });

    connect(m_modeCombo, &QComboBox::currentIndexChanged, this, [this](int idx){
        m_stack->setCurrentIndex(idx);
        updateToolbarVisibility(idx);
        if(idx == 0) {
            if(m_thumbnailsView) { m_thumbnailsView->setCurrentFrame(m_currentDecodeIndex); m_thumbnailsView->update(); }
        } else if(idx == 1) {
            if(m_barsView) { m_barsView->setCurrentFrame(m_currentDecodeIndex); m_barsView->update(); }
        } else if(idx == 2) {
            if(m_metricView) { m_metricView->setCurrentFrame(m_currentDecodeIndex); m_metricView->update(); }
        } else if(idx == 3) {
            if(m_bufferView) { m_bufferView->setCurrentFrame(m_currentDecodeIndex); m_bufferView->update(); }
        } else if(idx == 4) {
            if(m_hierarchyView) { m_hierarchyView->setCurrentFrame(m_currentDecodeIndex); m_hierarchyView->update(); }
        }
    });

    connect(m_displayOrderAct, &QAction::toggled, this, [this](bool chk){
        if(m_thumbnailsView) m_thumbnailsView->setDisplayOrder(chk);
        if(m_barsView) m_barsView->setDisplayOrder(chk);
        emit displayOrderChanged(chk);
    });

    connect(m_activeRefsAct, &QAction::toggled, this, [this](bool chk){
        m_showActiveRefs = chk;
        if(m_thumbnailsView) m_thumbnailsView->setShowActiveRefs(chk);
        if(m_barsView) m_barsView->setShowActiveRefs(chk);
        emit showActiveRefsChanged(chk);
    });

    connect(m_columnsAct, &QAction::toggled, this, [this](bool chk){
        if(m_bufferView) m_bufferView->setShowColumns(chk);
    });

    connect(m_hrdAct, &QAction::toggled, this, [this](bool chk){
        if(m_bufferView) m_bufferView->setShowHrd(chk);
    });

    updateToolbarVisibility(0);
}

void StreamDockWidget::updateToolbarVisibility(int idx) {
    const bool isThumbOrBars = (idx == 0 || idx == 1);
    m_refsBtnAct->setVisible(false);
    m_trackBtnAct->setVisible(false);
    m_colBtnAct->setVisible(false);
    m_hrdBtnAct->setVisible(false);
    m_refsBtn->setVisible(false);
    m_trackBtn->setVisible(false);
    m_colBtn->setVisible(false);
    m_hrdBtn->setVisible(false);

    m_dispBtnAct->setVisible(isThumbOrBars);
    m_dispBtn->setVisible(isThumbOrBars);
    m_runAnalysisAct->setVisible(isThumbOrBars);
    m_runAnalysisBtn->setVisible(isThumbOrBars);
    m_prevAct->setVisible(isThumbOrBars);
    m_nextAct->setVisible(isThumbOrBars);
    m_sepAct->setVisible(true);
    m_picLabelAct->setVisible(true);
    m_picLabel->setVisible(true);
    m_frameNumberAct->setVisible(true);
    m_frameSpinBox->setVisible(true);
}

void StreamDockWidget::setFrames(const std::vector<StreamFrameItem>& frames, int currentDecodeIndex) {
    m_currentDecodeIndex = currentDecodeIndex;
    if(m_thumbnailsView) m_thumbnailsView->setFrames(frames, currentDecodeIndex);
    if(m_barsView) m_barsView->setFrames(frames, currentDecodeIndex);
    if(m_hierarchyView) m_hierarchyView->setFrames(frames, currentDecodeIndex);
    if(m_bufferView) m_bufferView->setFrames(frames, currentDecodeIndex);
    if(m_metricView) m_metricView->setFrames(frames, currentDecodeIndex);

    if(!frames.empty()) {
        m_frameSpinBox->setRange(0, int(frames.size() - 1));
        if(currentDecodeIndex >= 0) {
            QSignalBlocker blocker(m_frameSpinBox);
            m_frameSpinBox->setValue(currentDecodeIndex);
        }
    }
}

void StreamDockWidget::setCurrentFrame(int decodeIndex) {
    m_currentDecodeIndex = decodeIndex;
    if(decodeIndex >= 0) {
        QSignalBlocker blocker(m_frameSpinBox);
        m_frameSpinBox->setValue(decodeIndex);
    }
    if(m_thumbnailsView) {
        m_thumbnailsView->setCurrentFrame(decodeIndex);
        const auto order = m_thumbnailsView->sortedIndices();
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            if(int(order[pos]) == decodeIndex && m_thumbnailsScroll) {
                const QRect r = m_thumbnailsView->cardRectForPos(pos);
                m_thumbnailsScroll->ensureVisible(r.center().x(), r.center().y(), r.width() / 2 + 10, 0);
                break;
            }
        }
    }
    if(m_barsView) {
        m_barsView->setCurrentFrame(decodeIndex);
        const auto order = m_barsView->sortedIndices();
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            if(int(order[pos]) == decodeIndex && m_barsScroll) {
                const int x = 10 + int(pos) * (m_barsView->itemWidth + m_barsView->itemSpacing);
                m_barsScroll->ensureVisible(x + m_barsView->itemWidth / 2, m_barsView->height() / 2, m_barsView->itemWidth, 0);
                break;
            }
        }
    }
    if(m_hierarchyView) {
        m_hierarchyView->setCurrentFrame(decodeIndex);
        const auto order = m_hierarchyView->displayIndices();
        for(std::size_t pos = 0; pos < order.size(); ++pos) {
            if(int(order[pos]) == decodeIndex && m_hierScroll) {
                const int cx = 24 + int(pos) * m_hierarchyView->colWidth;
                m_hierScroll->ensureVisible(cx, m_hierarchyView->height() / 2, m_hierarchyView->colWidth, 0);
                break;
            }
        }
    }
    if(m_bufferView) m_bufferView->setCurrentFrame(decodeIndex);
    if(m_metricView) m_metricView->setCurrentFrame(decodeIndex);
}

void StreamDockWidget::updateFrameThumbnail(std::size_t index, const QImage& thumb) {
    if(m_thumbnailsView) {
        m_thumbnailsView->setThumbnail(index, thumb);
        m_thumbnailsView->update();
    }
}

void StreamDockWidget::setFrameCount(int count) {
    if(count > 0) {
        m_frameSpinBox->setRange(0, count - 1);
        m_frameSpinBox->setEnabled(true);
    } else {
        m_frameSpinBox->setRange(0, 0);
        m_frameSpinBox->setEnabled(false);
    }
}

void StreamDockWidget::clearMetrics() {
    if(m_metricView) {
        m_metricView->clearMetrics();
    }
}

int StreamDockWidget::currentModeIndex() const {
    return m_modeCombo ? m_modeCombo->currentIndex() : 0;
}

void StreamDockWidget::setModeIndex(int idx) {
    if(m_modeCombo && idx >= 0 && idx < m_modeCombo->count()) {
        m_modeCombo->setCurrentIndex(idx);
    }
}

bool StreamDockWidget::isDisplayOrder() const {
    return m_displayOrderAct ? m_displayOrderAct->isChecked() : false;
}

void StreamDockWidget::setDisplayOrder(bool displayOrder) {
    if(m_displayOrderAct) m_displayOrderAct->setChecked(displayOrder);
}

bool StreamDockWidget::showActiveRefs() const {
    return m_showActiveRefs;
}

void StreamDockWidget::setShowActiveRefs(bool show) {
    m_showActiveRefs = show;
    if(m_activeRefsAct) m_activeRefsAct->setChecked(show);
}

} // namespace sqa
