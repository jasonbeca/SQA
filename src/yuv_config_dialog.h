#pragma once

#include <QDialog>
#include <QLineEdit>
#include <QComboBox>
#include <QSpinBox>
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QFileInfo>
#include "stream_views.h"

namespace sqa {

class YuvConfigDialog : public QDialog {
    Q_OBJECT
public:
    explicit YuvConfigDialog(QWidget* parent = nullptr);

    void setInitialSettings(const YuvDiffManager& mgr, int streamWidth, int streamHeight, int streamBitDepth);
    void applySettings(YuvDiffManager& mgr) const;

    QString selectedFilePath() const;
    int selectedWidth() const;
    int selectedHeight() const;
    int selectedBitDepth() const;
    bool isPlanar() const;
    bool isDisplayOrder() const;
    int pictureOffset() const;
    bool useCrop() const;

private slots:
    void onBrowseClicked();
    void onResolutionPresetChanged(int index);
    void onParametersChanged();

private:
    void updateFileInfoLabel();

    QLineEdit* m_pathEdit{nullptr};
    QComboBox* m_resPresetCombo{nullptr};
    QSpinBox* m_widthSpin{nullptr};
    QSpinBox* m_heightSpin{nullptr};
    QComboBox* m_formatCombo{nullptr};
    QComboBox* m_bitDepthCombo{nullptr};
    QComboBox* m_orderCombo{nullptr};
    QSpinBox* m_offsetSpin{nullptr};
    QCheckBox* m_useCropCheck{nullptr};
    QLabel* m_infoLabel{nullptr};

    int m_streamWidth{832};
    int m_streamHeight{480};
    int m_streamBitDepth{8};
};

} // namespace sqa
