#include "yuv_config_dialog.h"
#include <QFormLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFileDialog>
#include <QDialogButtonBox>
#include <QFile>

namespace sqa {

YuvConfigDialog::YuvConfigDialog(QWidget* parent)
    : QDialog(parent) {
    setWindowTitle("Configure Reference YUV Video Source");
    resize(520, 420);
    setStyleSheet("QDialog { background-color: #242730; color: #e0e0e0; font-family: 'Segoe UI', sans-serif; font-size: 11px; } "
                  "QLabel { color: #cfd4dc; } "
                  "QLineEdit, QSpinBox, QComboBox { background-color: #1a1c23; color: #ffffff; border: 1px solid #4a4f63; border-radius: 3px; padding: 4px 6px; } "
                  "QPushButton { background-color: #3b4254; color: #ffffff; border: 1px solid #5a6480; border-radius: 3px; padding: 4px 12px; } "
                  "QPushButton:hover { background-color: #4c556d; } "
                  "QCheckBox { color: #cfd4dc; }");

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(16, 16, 16, 16);
    mainLayout->setSpacing(12);

    auto* form = new QFormLayout();
    form->setSpacing(10);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    // 1. File Path
    auto* pathLayout = new QHBoxLayout();
    m_pathEdit = new QLineEdit(this);
    m_pathEdit->setPlaceholderText("Select external YUV video file...");
    auto* browseBtn = new QPushButton("Browse...", this);
    connect(browseBtn, &QPushButton::clicked, this, &YuvConfigDialog::onBrowseClicked);
    connect(m_pathEdit, &QLineEdit::textChanged, this, &YuvConfigDialog::onParametersChanged);
    pathLayout->addWidget(m_pathEdit);
    pathLayout->addWidget(browseBtn);
    form->addRow("YUV File Path:", pathLayout);

    // 2. Resolution Preset
    m_resPresetCombo = new QComboBox(this);
    m_resPresetCombo->addItems({
        "Match Active Bitstream",
        "3840 x 2160 (4K UHD)",
        "1920 x 1080 (1080p)",
        "1280 x 720 (720p)",
        "832 x 480 (BasketballDrill / Class C)",
        "640 x 360",
        "416 x 240 (BQSquare)",
        "352 x 288 (CIF)",
        "256 x 128",
        "128 x 128",
        "Custom Dimensions"
    });
    connect(m_resPresetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &YuvConfigDialog::onResolutionPresetChanged);
    form->addRow("Resolution Preset:", m_resPresetCombo);

    // Custom Resolution (Width x Height)
    auto* dimLayout = new QHBoxLayout();
    m_widthSpin = new QSpinBox(this);
    m_widthSpin->setRange(16, 16384);
    m_widthSpin->setSingleStep(2);
    m_widthSpin->setValue(832);

    m_heightSpin = new QSpinBox(this);
    m_heightSpin->setRange(16, 16384);
    m_heightSpin->setSingleStep(2);
    m_heightSpin->setValue(480);

    connect(m_widthSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &YuvConfigDialog::onParametersChanged);
    connect(m_heightSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &YuvConfigDialog::onParametersChanged);

    dimLayout->addWidget(new QLabel("W:"));
    dimLayout->addWidget(m_widthSpin);
    dimLayout->addWidget(new QLabel("H:"));
    dimLayout->addWidget(m_heightSpin);
    form->addRow("Dimensions:", dimLayout);

    // 3. Pixel Format
    m_formatCombo = new QComboBox(this);
    m_formatCombo->addItems({"YUV420P (Planar I420)", "NV12 (Semi-Planar Y + UV)"});
    connect(m_formatCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &YuvConfigDialog::onParametersChanged);
    form->addRow("Chroma Format:", m_formatCombo);

    // 4. Bit Depth
    m_bitDepthCombo = new QComboBox(this);
    m_bitDepthCombo->addItems({
        "Match Sequence (Default)",
        "8-bit (Standard)",
        "10-bit (P010 / High Depth)",
        "12-bit",
        "16-bit"
    });
    connect(m_bitDepthCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &YuvConfigDialog::onParametersChanged);
    form->addRow("Bit Depth:", m_bitDepthCombo);

    // 5. Picture Organization Order
    m_orderCombo = new QComboBox(this);
    m_orderCombo->addItems({"Display Order (POC)", "Decode Order (DOI)"});
    form->addRow("Frame Order:", m_orderCombo);

    // 6. Picture Offset
    m_offsetSpin = new QSpinBox(this);
    m_offsetSpin->setRange(-100000, 100000);
    m_offsetSpin->setValue(0);
    form->addRow("Picture Offset:", m_offsetSpin);

    // 7. Crop Dimensions
    m_useCropCheck = new QCheckBox("Use Sequence Conformance Crop Dimensions", this);
    m_useCropCheck->setChecked(true);
    form->addRow("", m_useCropCheck);

    mainLayout->addLayout(form);

    // Info card for Frame Size & Total Frames
    m_infoLabel = new QLabel(this);
    m_infoLabel->setStyleSheet("background-color: #1a1c23; border: 1px solid #363b4a; border-radius: 4px; padding: 8px; color: #32dc32; font-weight: bold;");
    m_infoLabel->setWordWrap(true);
    mainLayout->addWidget(m_infoLabel);

    // Dialog Button Box (OK / Cancel)
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    mainLayout->addWidget(buttons);

    updateFileInfoLabel();
}

void YuvConfigDialog::setInitialSettings(const YuvDiffManager& mgr, int streamWidth, int streamHeight, int streamBitDepth) {
    m_streamWidth = streamWidth > 0 ? streamWidth : 832;
    m_streamHeight = streamHeight > 0 ? streamHeight : 480;
    m_streamBitDepth = streamBitDepth > 0 ? streamBitDepth : 8;

    m_pathEdit->setText(mgr.yuvPath);
    m_widthSpin->setValue(m_streamWidth);
    m_heightSpin->setValue(m_streamHeight);
    m_resPresetCombo->setCurrentIndex(0); // Match Active Bitstream

    m_formatCombo->setCurrentIndex(mgr.isPlanar ? 0 : 1);
    if(mgr.useStreamBitDepth) {
        m_bitDepthCombo->setCurrentIndex(0);
    } else {
        if(mgr.bitDepth == 8) m_bitDepthCombo->setCurrentIndex(1);
        else if(mgr.bitDepth == 10) m_bitDepthCombo->setCurrentIndex(2);
        else if(mgr.bitDepth == 12) m_bitDepthCombo->setCurrentIndex(3);
        else if(mgr.bitDepth == 16) m_bitDepthCombo->setCurrentIndex(4);
    }

    m_orderCombo->setCurrentIndex(mgr.isDisplayOrder ? 0 : 1);
    m_offsetSpin->setValue(mgr.pictureOffset);
    m_useCropCheck->setChecked(mgr.useCrop);

    updateFileInfoLabel();
}

void YuvConfigDialog::applySettings(YuvDiffManager& mgr) const {
    const QString path = selectedFilePath();
    if(!path.isEmpty()) {
        mgr.openYuvFile(path);
    }
    mgr.isPlanar = isPlanar();
    mgr.isDisplayOrder = isDisplayOrder();
    mgr.pictureOffset = pictureOffset();
    mgr.useCrop = useCrop();

    if(m_bitDepthCombo->currentIndex() == 0) {
        mgr.useStreamBitDepth = true;
        mgr.bitDepth = m_streamBitDepth;
    } else {
        mgr.useStreamBitDepth = false;
        mgr.bitDepth = selectedBitDepth();
    }
}

QString YuvConfigDialog::selectedFilePath() const {
    return m_pathEdit->text().trimmed();
}

int YuvConfigDialog::selectedWidth() const {
    return m_widthSpin->value();
}

int YuvConfigDialog::selectedHeight() const {
    return m_heightSpin->value();
}

int YuvConfigDialog::selectedBitDepth() const {
    const int idx = m_bitDepthCombo->currentIndex();
    if(idx == 0) return m_streamBitDepth;
    if(idx == 1) return 8;
    if(idx == 2) return 10;
    if(idx == 3) return 12;
    if(idx == 4) return 16;
    return 8;
}

bool YuvConfigDialog::isPlanar() const {
    return m_formatCombo->currentIndex() == 0;
}

bool YuvConfigDialog::isDisplayOrder() const {
    return m_orderCombo->currentIndex() == 0;
}

int YuvConfigDialog::pictureOffset() const {
    return m_offsetSpin->value();
}

bool YuvConfigDialog::useCrop() const {
    return m_useCropCheck->isChecked();
}

void YuvConfigDialog::onBrowseClicked() {
    const QString file = QFileDialog::getOpenFileName(this, "Select Reference YUV File",
                                                      m_pathEdit->text(), "YUV Files (*.yuv *.bin *.raw);;All Files (*.*)");
    if(!file.isEmpty()) {
        m_pathEdit->setText(file);
        updateFileInfoLabel();
    }
}

void YuvConfigDialog::onResolutionPresetChanged(int index) {
    if(index == 0) { // Match active bitstream
        m_widthSpin->setValue(m_streamWidth);
        m_heightSpin->setValue(m_streamHeight);
    } else if(index == 1) { // 4K
        m_widthSpin->setValue(3840);
        m_heightSpin->setValue(2160);
    } else if(index == 2) { // 1080p
        m_widthSpin->setValue(1920);
        m_heightSpin->setValue(1080);
    } else if(index == 3) { // 720p
        m_widthSpin->setValue(1280);
        m_heightSpin->setValue(720);
    } else if(index == 4) { // 832x480
        m_widthSpin->setValue(832);
        m_heightSpin->setValue(480);
    } else if(index == 5) { // 640x360
        m_widthSpin->setValue(640);
        m_heightSpin->setValue(360);
    } else if(index == 6) { // 416x240
        m_widthSpin->setValue(416);
        m_heightSpin->setValue(240);
    } else if(index == 7) { // 352x288
        m_widthSpin->setValue(352);
        m_heightSpin->setValue(288);
    } else if(index == 8) { // 256x128
        m_widthSpin->setValue(256);
        m_heightSpin->setValue(128);
    } else if(index == 9) { // 128x128
        m_widthSpin->setValue(128);
        m_heightSpin->setValue(128);
    }
    updateFileInfoLabel();
}

void YuvConfigDialog::onParametersChanged() {
    updateFileInfoLabel();
}

void YuvConfigDialog::updateFileInfoLabel() {
    const int w = selectedWidth();
    const int h = selectedHeight();
    const int bd = selectedBitDepth();
    const int bytesPerSample = (bd > 8 ? 2 : 1);
    const qint64 frameSize = qint64(w) * h * bytesPerSample * 3 / 2;

    const QString path = selectedFilePath();
    if(path.isEmpty() || !QFile::exists(path)) {
        m_infoLabel->setText(QString("Frame Size: %1 bytes  |  (No valid YUV file specified)").arg(frameSize));
        return;
    }

    const qint64 fileSize = QFileInfo(path).size();
    if(frameSize > 0) {
        const qint64 totalFrames = fileSize / frameSize;
        const qint64 remainder = fileSize % frameSize;
        if(remainder == 0) {
            m_infoLabel->setText(QString("Frame Size: %1 bytes  |  File Size: %2 bytes\nEstimated Total Frames: %3 (Perfect exact match)")
                                     .arg(frameSize).arg(fileSize).arg(totalFrames));
        } else {
            m_infoLabel->setText(QString("Frame Size: %1 bytes  |  File Size: %2 bytes\nEstimated Total Frames: %3 frames (Remaining: %4 unaligned bytes)")
                                     .arg(frameSize).arg(fileSize).arg(totalFrames).arg(remainder));
        }
    }
}

} // namespace sqa
