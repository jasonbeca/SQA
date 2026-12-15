#pragma once

#include <QtWidgets>
#include <QtConcurrent>
#include <cmath>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#endif

#include "core/lcu.h"
#include "core/filter_pipeline.h"
#include "core/dpb.h"
#include "core/reference_index.h"
#include "core/frame_cache_manager.h"
#include "prediction_ui.h"
#include "prediction_details.h"
#include "interpolation_details.h"
#include "stream_views.h"
#include "unit_info_dock.h"
#include "syntax_dock_widget.h"
#include "stream_dock_widget.h"
#include "decode_manager.h"
#include "report_exporter.h"
#include "diff_view_dialog.h"
#include "yuv_config_dialog.h"
#include "i18n_manager.h"
#include "decoded_picture_view.h"
#include "hex_model.h"
#include "pie_chart_widget.h"
#include "canvas.h"

class MainWindow final : public QMainWindow {
    std::vector<sqa::PatchIndexEntry> patches;
    Canvas* canvas=new Canvas;
    HexModel* hex=new HexModel(this);
    QTreeWidget* syntax=new QTreeWidget;
    QLabel* unitsTotalLabel=nullptr;
    std::vector<QTreeWidgetItem*> nalRoots;
    QPlainTextEdit* status=new QPlainTextEdit;
    QListWidget* frames=new QListWidget;
    QTableWidget* selection=new QTableWidget(0,2);
    std::array<QLabel*,24> selectionValues{};
    std::optional<QPoint> currentHoverPixel;
    void updateHoverPixel(const std::optional<QPoint>& pt);
    void refreshSelectionPanel();
    QMenu* recentMenu=nullptr;
    void addRecentFile(const QString& path);
    void updateRecentFilesMenu();
    QFutureWatcher<LoadedStream> loader;
    QString pendingFile;
    std::vector<sqa::NalUnit> nals;
    std::map<std::size_t,sqa::Sequence> sequences;
    std::vector<sqa::PictureIndexEntry> pictures;
    std::map<std::size_t,sqa::PictureParameters> parameters;
    std::map<std::size_t,sqa::SeiReport> seis;
    std::map<std::size_t,sqa::SurveillanceExtensionReport> extensions;
    sqa::SyntaxDockWidget* syntaxDockWidget=nullptr;
    sqa::DecodeManager decodeManager;
    std::vector<DecodedPictureView>& decodedPictures() { return decodeManager.decodedPictures(); }
    const std::vector<DecodedPictureView>& decodedPictures() const { return decodeManager.decodedPictures(); }
    std::shared_ptr<sqa::DecodedPictureBuffer> dpb() const { return decodeManager.dpb(); }
    std::vector<sqa::PictureReferences> references;
    std::vector<std::optional<std::int64_t>> distances;
    sqa::YuvDiffManager yuvDiff;
    std::vector<sqa::StreamFrameItem> streamFrames;
    sqa::StreamDockWidget* streamViewWidget{nullptr};
    QDockWidget* streamDockWidget{nullptr};
    QDockWidget* syntaxDock{nullptr};
    QDockWidget* selectionDock{nullptr};
    QDockWidget* unitDock{nullptr};
    QDockWidget* statusDock{nullptr};
    QMenu* recentYuvMenu{nullptr};
    std::uint64_t streamLoadGeneration{0};

    void updateRecentYuvMenu();

    void updateStreamFrames();

    void runFullStreamAnalysis();
    void exportStreamCsvReport();
    void exportStreamHtmlReport();
    void exportCurrentFrameMatrix();
    void showDiffViewDialog();
    void configureReferenceYuv();

    QTableView* hexTable=nullptr;
    sqa::UnitInfoWidget* unitInfoWidget=nullptr;
    sqa::HexViewWidget* hexViewWidget=nullptr;
    sqa::DpbInfoWidget* dpbInfoWidget=nullptr;
    QByteArray defaultLayout;
    int selectionBaseRows{};
    void addSelection(const QString& key, const QString& value);
    void focusNalInSyntaxTree(std::size_t nalIndex);
    void buildFullNalSyntaxTree(std::optional<std::size_t> focusNal = std::nullopt);
    void updateCuTree(const DecodedPictureView& picView, const std::optional<QRect>& selectedBlock = std::nullopt);
    void updateTuTree(const DecodedPictureView& picView, const std::optional<QRect>& selectedBlock,
                      const std::optional<QPoint>& selectedPixel = std::nullopt);

    void decodePictureUpTo(std::size_t targetIndex);

    void updateQmTable(int size, int pictureIndex=-1);

    void updateRefLists(int picIndex);

    void refreshStatsPieChart(std::size_t pidx);

    void updateStatsTab(int picIndex);

    void updateHrdTab(int picIndex);

    void updateDedicatedSyntaxTabs(int picIndex = -1);
    void showPicture(int row);
    int currentDecodePictureIndex() const;
    int rowForDecodePictureIndex(int decodeIndex) const;
    void inspectPixel(const QPoint& point);
    void populateStrip(bool preserveCurrentDecodeIndex = false);
    QDockWidget* dock(const QString& title,const QString& name,QWidget* widget,Qt::DockWidgetArea area);
    void adjustDockProportions();
    void reDock(QDockWidget* d);
    void reattachAllDocks();
    void ensureBottomDocksLayout();
    void showDockContextMenu(QDockWidget* d, const QPoint& globalPos);
    QMenu* createPopupMenu() override;
    void resizeEvent(QResizeEvent* event) override;
    QByteArray savedDockState;
    bool savedMenuBarVisible = true;
    void toggleAppFullScreen(bool on);
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* obj, QEvent* event) override;
public:
    MainWindow();
    void chooseFile();
    void openFile(const QString& path);
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;
    void closeEvent(QCloseEvent* e) override;

public:
    void runAutomatedSnapshot(const QString& bitstreamPath, const QString& outputDir);
};
