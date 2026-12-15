#pragma once

#include <QTabWidget>
#include <QTreeWidget>
#include <QTextEdit>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <QComboBox>
#include <QLabel>
#include <QToolButton>
#include <QLineEdit>
#include <QSplitter>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QRegularExpression>
#include <optional>
#include <map>
#include <vector>
#include <memory>

#include "decoded_picture_view.h"
#include "pie_chart_widget.h"
#include "hrd_buffer_widget.h"
#include "qm_visual_widget.h"
#include "core/syntax.h"
#include "core/patch.h"
#include "core/dpb.h"
#include "core/reference_index.h"
#include "core/nal.h"

namespace sqa {

struct SyntaxDataContext {
    const std::vector<sqa::NalUnit>* nals = nullptr;
    const std::map<std::size_t, sqa::Sequence>* sequences = nullptr;
    const std::vector<sqa::PictureIndexEntry>* pictures = nullptr;
    const std::map<std::size_t, sqa::PictureParameters>* parameters = nullptr;
    const std::vector<sqa::PatchIndexEntry>* patches = nullptr;
    const std::map<std::size_t, sqa::SeiReport>* seis = nullptr;
    const std::map<std::size_t, sqa::SurveillanceExtensionReport>* extensions = nullptr;
    const std::vector<DecodedPictureView>* decodedPictures = nullptr;
    const std::shared_ptr<sqa::DecodedPictureBuffer>* dpb = nullptr;
    const std::vector<sqa::PictureReferences>* references = nullptr;
    const std::vector<std::optional<std::int64_t>>* distances = nullptr;
    const std::size_t* decodedPictureCount = nullptr;
    std::function<void(std::size_t)> ensureDecoded;
};

class SyntaxDockWidget : public QTabWidget {
    Q_OBJECT
public:
    explicit SyntaxDockWidget(QWidget* parent = nullptr);

    enum class TransformFilter { All, L, C };

    void setDataContext(const SyntaxDataContext& ctx);
    void buildFullNalSyntaxTree(std::optional<std::size_t> focusNal = std::nullopt);
    void focusNalInSyntaxTree(std::size_t nalIndex);
    void updateDedicatedSyntaxTabs(int picIndex, const std::optional<QRect>& selectedBlock = std::nullopt);
    void updateCuTree(const DecodedPictureView& picView, const std::optional<QRect>& selectedBlock = std::nullopt);
    void updateTuTree(const DecodedPictureView& picView, const std::optional<QRect>& selectedBlock,
                      const std::optional<QPoint>& selectedPixel = std::nullopt,
                      TransformFilter filter = TransformFilter::All);
    void updateQmTable(int size, int pictureIndex);
    void updateRefLists(int picIndex);
    void refreshStatsPieChart(std::size_t pidx);
    void updateStatsTab(int picIndex);
    void updateHrdTab(int picIndex);
    void clear();

    // 辅助获取当前状态
    int currentPictureIndex() const { return m_currentPicIndex; }

signals:
    void highlightHexRequested(const QVariantList& addresses);
    void statusMessageRequested(const QString& message);
    void pictureJumpRequested(int decodeIndex);

private:
    void setupUi();
    void setupNalTab();
    void setupDedicatedTabs();
    void bindHexHighlight(QTreeWidget* tree);

    SyntaxDataContext m_ctx;
    int m_currentPicIndex{-1};

    // NAL Tab
    QTreeWidget* syntaxTree{nullptr};
    QLabel* unitsTotalLabel{nullptr};
    std::vector<QTreeWidgetItem*> nalRoots;

    // Dedicated Tabs
    QTreeWidget* spsTree{nullptr};
    QTreeWidget* ppsTree{nullptr};
    QTreeWidget* phTree{nullptr};
    QTreeWidget* patchTree{nullptr};
    QTreeWidget* seiTreeUpper{nullptr};
    QTreeWidget* seiTreeLower{nullptr};

    // CU Tab
    QTreeWidget* cuTreeUpper{nullptr};
    QTextEdit* cuDetailEdit{nullptr};
    QToolButton* cuHexBtn{nullptr};
    bool cuHexMode{false};
    QToolButton* cuSeBtn{nullptr};
    bool cuSeMode{true};

    // TU Tab
    QTreeWidget* tuTreeUpper{nullptr};
    QTextEdit* tuDetailEdit{nullptr};
    QToolButton* tuHexBtn{nullptr};
    bool tuHexMode{false};
    QToolButton* tuSeBtn{nullptr};
    bool tuSeMode{true};

    // QM Tab
    QComboBox* qmCombo{nullptr};
    QComboBox* qmViewModeCombo{nullptr};
    QTableWidget* qmTable{nullptr};
    QLabel* qmStatusLabel{nullptr};
    QmVisualWidget* qmVisualWidget{nullptr};

    // Ref Lists Tab
    QTreeWidget* refList0{nullptr};
    QTreeWidget* refList1{nullptr};
    QPlainTextEdit* refDpbText{nullptr};
    QToolButton* refHexBtn{nullptr};
    bool refHexMode{false};

    // Stats Tab
    QComboBox* statsCategoryCombo{nullptr};
    QComboBox* statsPatchCombo{nullptr};
    QTextEdit* statsTextEdit{nullptr};
    QComboBox* statsChartCombo{nullptr};
    PieChartWidget* statsPieChart{nullptr};

    // HRD Tab
    QTreeWidget* hrdTree{nullptr};
    QToolButton* hrdHexBtn{nullptr};
    bool hrdHexMode{false};
    HrdBufferWidget* hrdBufferWidget{nullptr};

    // Cache to prevent duplicate tree rebuilds
    const DecodedPictureView* lastCuPic = nullptr;
    std::optional<QRect> lastCuBlock;
    const DecodedPictureView* lastTuPic = nullptr;
    std::optional<QRect> lastTuBlock;
    std::optional<QPoint> lastTuPixel;
};

} // namespace sqa
