#pragma once
#include <QtWidgets>
#include "stream_views.h"
#include <vector>
#include <string>
#include <optional>
#include <algorithm>

#include "decoded_picture_view.h"

namespace sqa {

// ----------------------------------------------------------------------------
// UnitInfoWidget: 展示当前选中 CU 的语法与熵编码比特信息
// 对齐 unit_info.png
// ----------------------------------------------------------------------------
class UnitInfoWidget final : public QWidget {
public:
    explicit UnitInfoWidget(QWidget* parent = nullptr) : QWidget(parent) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(6, 6, 6, 6);
        textEdit = new QPlainTextEdit(this);
        textEdit->setReadOnly(true);
        textEdit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        textEdit->setStyleSheet("QPlainTextEdit { background-color: #f6f6f6; color: #1e1e1e; border: 1px solid #d0d0d0; }");
        layout->addWidget(textEdit);
        setEmpty();
    }

    void setEmpty() {
        textEdit->setPlainText("No block selected.\nSelect a block in the main view to inspect bitstream unit info.");
    }

    void clear() {
        setEmpty();
    }

    void setUnitUnavailable(int x, int y, int width, int height) {
        QString text;
        text += QString("CU at x,y %1,%2 (%3x%4)\n").arg(x).arg(y).arg(width).arg(height);
        text += "Total bits: Unavailable\n";
        text += "Total bins: Unavailable\n";
        text += "Bypass bins: Unavailable\n";
        text += "Starting byte:bit (dec): Unavailable\n";
        text += "Starting byte:bit (hex): Unavailable\n";
        text += "CU bitstream slice: Unavailable\n";
        text += "Reason: core entropy symbols are not associated with this CU's consumed bit range.";

        textEdit->setPlainText(text);
    }

    void setUnitBitstreamInfo(int x, int y, int width, int height,
                              const CapturedUnitBitstreamInfo& info,
                              const QByteArray& bitstream,
                              bool pictureComplete,
                              const QString& unitType = "CU") {
        if(!info.hasSymbols) {
            setUnitUnavailable(x, y, width, height);
            return;
        }

        QString sliceText;
        if(!bitstream.isEmpty() && info.startFileByte < quint64(bitstream.size())) {
            const quint64 maxEnd = std::min(info.endFileByte, quint64(bitstream.size() - 1));
            QString hexBytes;
            const quint64 showBytes = (maxEnd >= info.startFileByte) ? (maxEnd - info.startFileByte + 1) : 0;
            const quint64 limit = std::min(showBytes, quint64(256));
            for(quint64 i = 0; i < limit; ++i) {
                const unsigned char b = static_cast<unsigned char>(bitstream[int(info.startFileByte + i)]);
                if(!hexBytes.isEmpty()) hexBytes += " ";
                hexBytes += QString("%1").arg(b, 2, 16, QChar('0'));
            }
            if(showBytes > limit) hexBytes += " ...";
            sliceText = QString("(%1)%2(%3)").arg(info.startBit).arg(hexBytes).arg(info.endBit);
        } else {
            sliceText = "Unavailable";
        }

        QString text;
        text += QString("%1 at x,y %2,%3  Total bits: %4 (%5 bytes)  Total bins: %6 ( %7 bins per bit)  Bypass bins: %8 (%9%)  Starting at position [byte:bit] %10:%11 (0x%12:%11) in file: %13\n\n")
            .arg(unitType).arg(x).arg(y)
            .arg(info.totalBits).arg(info.totalBytes)
            .arg(info.bins).arg(QString::number(info.binsPerBit, 'f', 3))
            .arg(info.bypassBins).arg(QString::number(info.bypassPercent, 'f', 1))
            .arg(info.startFileByte).arg(info.startBit)
            .arg(QString("%1").arg(info.startFileByte, 0, 16))
            .arg(sliceText);

        text += QString("%1 at x,y %2,%3 (%4x%5)\n").arg(unitType).arg(x).arg(y).arg(width).arg(height);
        text += QString("Total bits: %1 (%2 bytes)\n").arg(info.totalBits).arg(info.totalBytes);
        text += QString("Total bins: %1 (%2 bins per bit)\n").arg(info.bins).arg(QString::number(info.binsPerBit, 'f', 3));
        text += QString("Bypass bins: %1 (%2%)\n").arg(info.bypassBins).arg(QString::number(info.bypassPercent, 'f', 1));
        text += QString("Starting byte:bit (dec): %1:%2\n").arg(info.startFileByte).arg(info.startBit);
        text += QString("Starting byte:bit (hex): 0x%1:%2\n").arg(QString("%1").arg(info.startFileByte, 0, 16)).arg(info.startBit);
        text += QString("Ending byte:bit (dec): %1:%2\n").arg(info.endFileByte).arg(info.endBit);
        text += QString("Ending byte:bit (hex): 0x%1:%2\n").arg(QString("%1").arg(info.endFileByte, 0, 16)).arg(info.endBit);
        text += QString("CU bitstream slice: %1\n").arg(sliceText);

        textEdit->setPlainText(text);
    }

    void setUnitBinSummary(int x, int y, int width, int height, std::size_t bins, std::size_t bypassBins,
                           std::size_t inputBitAdvances, bool pictureComplete, const QString& unitType="CU") {
        CapturedUnitBitstreamInfo info;
        info.bins = bins;
        info.bypassBins = bypassBins;
        info.inputBits = inputBitAdvances;
        info.hasSymbols = (bins > 0);
        setUnitBitstreamInfo(x, y, width, height, info, QByteArray{}, pictureComplete, unitType);
    }

private:
    QPlainTextEdit* textEdit{nullptr};
};

// ----------------------------------------------------------------------------
// HexViewWidget: 十六进制码流查看与位级高亮
// 对齐 hex_view.png
// ----------------------------------------------------------------------------
class HexViewWidget final : public QWidget {
public:
    QByteArray bitstream;
    quint64 selectedStartByte{0};
    quint64 selectedEndByte{0};
    int selectedStartBit{0};
    int selectedEndBit{0};
    bool hasSelection{false};
    QSet<quint64> selectedExactBytes;
    bool hasExactByteSelection{false};

    quint64 currentAddress{0};
    std::vector<quint64> addressHistory;
    bool bitMode{false};

    explicit HexViewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setupLayout();
    }

    void setBitstream(const QByteArray& data) {
        bitstream = data;
        updateScrollRange();
        update();
    }

    void setSelectedRange(quint64 startByte, quint64 endByte, int startBit, int endBit) {
        hasExactByteSelection = false;
        selectedExactBytes.clear();
        selectedStartByte = startByte;
        selectedEndByte = endByte;
        selectedStartBit = startBit;
        selectedEndBit = endBit;
        hasSelection = true;
        jumpTo(selectedStartByte);
    }

    void setSelectedBytes(const QList<quint64>& addresses) {
        selectedExactBytes.clear();
        for(const auto address : addresses) selectedExactBytes.insert(address);
        if(selectedExactBytes.isEmpty()) {
            clearSelection();
            return;
        }
        selectedStartByte = *std::min_element(selectedExactBytes.cbegin(), selectedExactBytes.cend());
        selectedEndByte = *std::max_element(selectedExactBytes.cbegin(), selectedExactBytes.cend());
        selectedStartBit = 0;
        selectedEndBit = 7;
        hasSelection = true;
        hasExactByteSelection = true;
        jumpTo(selectedStartByte);
    }

    void setSelectedRange(quint64 startBitTotal, quint64 bitCount) {
        quint64 sByte = startBitTotal / 8;
        int sBit = int(startBitTotal % 8);
        quint64 endBitTotal = startBitTotal + (bitCount > 0 ? bitCount - 1 : 0);
        quint64 eByte = endBitTotal / 8;
        int eBit = int(endBitTotal % 8);
        setSelectedRange(sByte, eByte, sBit, eBit);
    }

    void clearSelection() {
        hasSelection = false;
        hasExactByteSelection = false;
        selectedExactBytes.clear();
        update();
    }

    int bytesPerLine() const { return bitMode ? 8 : 16; }

    void jumpTo(quint64 addr) {
        if(!bitstream.isEmpty() && addr >= quint64(bitstream.size())) {
            addr = quint64(bitstream.size() - 1);
        }
        const int bpl = bytesPerLine();
        addr = (addr / bpl) * bpl;
        if(currentAddress != addr) {
            addressHistory.push_back(currentAddress);
            currentAddress = addr;
        }
        if(scrollBar) {
            scrollBar->setValue(int(currentAddress / bpl));
        }
        update();
    }

    void goBack() {
        if(!addressHistory.empty()) {
            currentAddress = addressHistory.back();
            addressHistory.pop_back();
            if(scrollBar) scrollBar->setValue(int(currentAddress / bytesPerLine()));
            update();
        }
    }

protected:
    void setupLayout() {
        auto* mainLayout = new QHBoxLayout(this);
        mainLayout->setContentsMargins(0, 0, 0, 0);
        mainLayout->setSpacing(0);

        // Left vertical toolbar
        toolbarWidget = new QWidget(this);
        toolbarWidget->setFixedWidth(28);
        toolbarWidget->setStyleSheet("background-color: #f0f0f0; border-right: 1px solid #dcdcdc;");
        auto* toolLayout = new QVBoxLayout(toolbarWidget);
        toolLayout->setContentsMargins(2, 4, 2, 4);
        toolLayout->setSpacing(4);

        auto makeBtn = [this](const QString& text, const QString& tip) {
            auto* b = new QToolButton(toolbarWidget);
            b->setText(text);
            b->setToolTip(tip);
            b->setFixedSize(24, 22);
            b->setStyleSheet("QToolButton { background-color: #f8f8f8; border: 1px solid #c0c0c0; border-radius: 2px; font-weight: bold; font-size: 11px; } QToolButton:hover { background-color: #e6e6e6; }");
            return b;
        };

        btnMode = makeBtn("B", "Toggle Byte / Bit (Binary) view mode");
        btnUp   = makeBtn(QString::fromUtf8("▲"), "Page Up");
        btnDown = makeBtn(QString::fromUtf8("▼"), "Page Down");
        btnFind = makeBtn(QString::fromUtf8("🔍"), "Find hex or ASCII text in bitstream");
        btnGoto = makeBtn(QString::fromUtf8("➔"), "Go to byte address");
        btnBack = makeBtn(QString::fromUtf8("←"), "Back to previous address");

        toolLayout->addWidget(btnMode);
        toolLayout->addWidget(btnUp);
        toolLayout->addWidget(btnDown);
        toolLayout->addWidget(btnFind);
        toolLayout->addWidget(btnGoto);
        toolLayout->addWidget(btnBack);
        toolLayout->addStretch(1);

        connect(btnMode, &QToolButton::clicked, this, [this]{
            bitMode = !bitMode;
            btnMode->setStyleSheet(bitMode ? "QToolButton { background-color: #d2e8ff; border: 1px solid #3080e0; font-weight: bold; }"
                                           : "QToolButton { background-color: #f8f8f8; border: 1px solid #c0c0c0; font-weight: bold; }");
            updateScrollRange();
            canvasWidget->update();
        });
        connect(btnUp, &QToolButton::clicked, this, [this]{
            int lines = visibleLines();
            const int bpl = bytesPerLine();
            if(currentAddress >= quint64(lines * bpl)) jumpTo(currentAddress - lines * bpl);
            else jumpTo(0);
        });
        connect(btnDown, &QToolButton::clicked, this, [this]{
            int lines = visibleLines();
            jumpTo(currentAddress + lines * bytesPerLine());
        });
        connect(btnFind, &QToolButton::clicked, this, &HexViewWidget::showFindDialog);
        connect(btnGoto, &QToolButton::clicked, this, &HexViewWidget::showGotoDialog);
        connect(btnBack, &QToolButton::clicked, this, &HexViewWidget::goBack);

        mainLayout->addWidget(toolbarWidget);

        // Drawing area for hex table
        canvasWidget = new QWidget(this);
        canvasWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        canvasWidget->installEventFilter(this);
        mainLayout->addWidget(canvasWidget);

        // Scrollbar
        scrollBar = new QScrollBar(Qt::Vertical, this);
        scrollBar->setRange(0, 0);
        connect(scrollBar, &QScrollBar::valueChanged, this, [this](int val){
            currentAddress = quint64(val) * bytesPerLine();
            canvasWidget->update();
        });
        mainLayout->addWidget(scrollBar);
    }

    int visibleLines() const {
        return std::max(1, (canvasWidget ? canvasWidget->height() : height()) / lineHeight);
    }

    void updateScrollRange() {
        if(!scrollBar) return;
        const int bpl = bytesPerLine();
        const int totalLines = int((bitstream.size() + bpl - 1) / bpl);
        const int vLines = visibleLines();
        scrollBar->setRange(0, std::max(0, totalLines - vLines));
        scrollBar->setPageStep(vLines);
    }

    void showGotoDialog() {
        bool ok = false;
        QString text = QInputDialog::getText(this, "Go to Address", "Enter byte address (hex or dec):",
                                             QLineEdit::Normal, QString("0x%1").arg(currentAddress, 0, 16), &ok);
        if(ok && !text.trimmed().isEmpty()) {
            text = text.trimmed();
            quint64 addr = 0;
            if(text.startsWith("0x", Qt::CaseInsensitive)) {
                addr = text.mid(2).toULongLong(&ok, 16);
            } else {
                addr = text.toULongLong(&ok, 10);
            }
            if(ok) jumpTo(addr);
        }
    }

    void showFindDialog() {
        bool ok = false;
        QString text = QInputDialog::getText(this, "Find", "Enter hex bytes (e.g. 00 00 01) or ASCII string:",
                                             QLineEdit::Normal, "", &ok);
        if(ok && !text.trimmed().isEmpty()) {
            text = text.trimmed();
            QByteArray needle;
            if(text.contains(" ") || text.size() % 2 == 0) {
                // Try parse as hex
                QString clean = text;
                clean.remove(' ');
                needle = QByteArray::fromHex(clean.toLatin1());
            }
            if(needle.isEmpty()) needle = text.toUtf8();

            int idx = bitstream.indexOf(needle, int(currentAddress + 1));
            if(idx < 0) idx = bitstream.indexOf(needle, 0);
            if(idx >= 0) {
                jumpTo(quint64(idx));
            } else {
                QMessageBox::information(this, "Find", "Pattern not found in bitstream.");
            }
        }
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if(watched == canvasWidget) {
            if(event->type() == QEvent::Paint) {
                paintCanvas();
                return true;
            }
            if(event->type() == QEvent::Resize) {
                updateScrollRange();
                return false;
            }
            if(event->type() == QEvent::Wheel) {
                auto* we = static_cast<QWheelEvent*>(event);
                int delta = we->angleDelta().y();
                const int step = bytesPerLine() * 3;
                if(delta > 0) jumpTo(currentAddress > quint64(step) ? currentAddress - step : 0);
                else jumpTo(currentAddress + step);
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }

    const int lineHeight = 20;
    const int addrColW = 92;

    static QString superscriptDigit(int d) {
        switch(d) {
            case 0: return QString::fromUtf8("⁰");
            case 1: return QString::fromUtf8("¹");
            case 2: return QString::fromUtf8("²");
            case 3: return QString::fromUtf8("³");
            case 4: return QString::fromUtf8("⁴");
            case 5: return QString::fromUtf8("⁵");
            case 6: return QString::fromUtf8("⁶");
            case 7: return QString::fromUtf8("⁷");
            default: return "";
        }
    }

    void paintCanvas() {
        QPainter p(canvasWidget);
        p.fillRect(canvasWidget->rect(), Qt::white);

        // 1. Left green vertical indicator strip
        p.fillRect(0, 0, 3, canvasWidget->height(), QColor(40, 160, 40));

        // 2. Address column background (gray)
        const QRect addrRect(3, 0, addrColW, canvasWidget->height());
        p.fillRect(addrRect, QColor(176, 176, 176));
        p.setPen(QColor(140, 140, 140));
        p.drawLine(3 + addrColW, 0, 3 + addrColW, canvasWidget->height());

        const int bpl = bytesPerLine();
        const int byteSpacing = bitMode ? 74 : 24;

        // Vertical divider before ASCII
        const int dataAreaW = bpl * byteSpacing + 12;
        const int asciiLeft = 3 + addrColW + dataAreaW + 4;
        p.setPen(QColor(160, 160, 160));
        p.drawLine(asciiLeft - 4, 0, asciiLeft - 4, canvasWidget->height());

        auto monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        monoFont.setPixelSize(12);
        p.setFont(monoFont);

        const int vLines = visibleLines() + 1;
        const quint64 startLineAddr = (currentAddress / bpl) * bpl;

        for(int l = 0; l < vLines; ++l) {
            const quint64 lineAddr = startLineAddr + l * bpl;
            if(!bitstream.isEmpty() && lineAddr >= quint64(bitstream.size())) break;

            const int y = l * lineHeight;
            const QRect lineRow(0, y, canvasWidget->width(), lineHeight);

            // Draw address
            p.setPen(Qt::black);
            const QString addrStr = QString("%1").arg(lineAddr, 8, 16, QChar('0'));
            p.drawText(QRect(8, y, addrColW - 10, lineHeight), Qt::AlignLeft | Qt::AlignVCenter, addrStr);

            // Draw bytes (hex or binary)
            for(int b = 0; b < bpl; ++b) {
                const quint64 bytePos = lineAddr + b;
                if(bytePos >= quint64(bitstream.size())) break;

                const unsigned char val = static_cast<unsigned char>(bitstream[int(bytePos)]);
                const int bx = 3 + addrColW + 8 + b * byteSpacing;
                const QRect byteRect(bx - 2, y + 1, byteSpacing, lineHeight - 2);

                const bool isSelected = hasSelection && (hasExactByteSelection
                    ? selectedExactBytes.contains(bytePos)
                    : bytePos >= selectedStartByte && bytePos <= selectedEndByte);
                if(isSelected) {
                    p.fillRect(byteRect, QColor(255, 255, 150)); // Yellow highlight
                }

                // Format text with bit superscripts
                QString text = bitMode ? QString("%1").arg(val, 8, 2, QChar('0'))
                                       : QString("%1").arg(val, 2, 16, QChar('0'));
                if(isSelected && !hasExactByteSelection && bytePos == selectedStartByte && selectedStartBit > 0) {
                    text = superscriptDigit(selectedStartBit) + text;
                }
                if(isSelected && !hasExactByteSelection && bytePos == selectedEndByte && selectedEndBit < 7) {
                    text = text + superscriptDigit(selectedEndBit);
                }

                p.setPen(Qt::black);
                p.drawText(byteRect, Qt::AlignCenter, text);

                // Draw ASCII char
                const int ax = asciiLeft + b * 10;
                const QRect asciiRect(ax, y + 1, 10, lineHeight - 2);
                if(isSelected) {
                    p.fillRect(asciiRect, QColor(255, 255, 150));
                }
                const char ch = (val >= 32 && val <= 126) ? char(val) : '.';
                p.setPen(QColor(40, 40, 40));
                p.drawText(asciiRect, Qt::AlignCenter, QString(ch));
            }
        }
    }

private:
    QWidget* toolbarWidget{nullptr};
    QWidget* canvasWidget{nullptr};
    QScrollBar* scrollBar{nullptr};

    QToolButton* btnMode{nullptr};
    QToolButton* btnUp{nullptr};
    QToolButton* btnDown{nullptr};
    QToolButton* btnFind{nullptr};
    QToolButton* btnGoto{nullptr};
    QToolButton* btnBack{nullptr};
};

// ----------------------------------------------------------------------------
// DpbInfoWidget: Decoded Picture Buffer (DPB) 参考帧列表
// 对齐 dpb_info.png
// ----------------------------------------------------------------------------
struct DpbFrameCard {
    int decodeIndex{0};
    int displayIndex{0};
    int codingType{2}; // 1: I, 2: P, 3: B
    int poc{0};
    bool pocKnown{false};
    bool displayOrderKnown{false};
    bool libraryPicture{false};
    std::optional<unsigned> libraryIndex;
    bool isLongTerm{false};
    std::optional<bool> isPast; // known only when both display POCs are resolved
    // bit0 = referenced from list0, bit1 = referenced from list1.
    int referenceListMask{0};
    QImage thumbnail;
};

inline std::vector<DpbFrameCard> dpbCardsForReferences(const std::vector<StreamFrameItem>& streamFrames,int curDecIdx,const std::vector<std::size_t>& refIndices) {
        std::vector<DpbFrameCard> cards;
        int curDisp = curDecIdx;
        bool currentDisplayOrderKnown = false;
        if(curDecIdx >= 0 && std::size_t(curDecIdx) < streamFrames.size()) {
            curDisp = streamFrames[curDecIdx].displayIndex;
            currentDisplayOrderKnown = streamFrames[curDecIdx].displayOrderKnown;
        }
        for(std::size_t r : refIndices) {
            if(r < streamFrames.size()) {
                const auto& sf = streamFrames[r];
                DpbFrameCard c;
                c.decodeIndex = sf.decodeIndex;
                c.displayIndex = sf.displayIndex;
                c.codingType = sf.codingType;
                c.poc = sf.poc;
                c.pocKnown = sf.pocKnown;
                c.isLongTerm = false;
                c.displayOrderKnown=sf.displayOrderKnown;
                c.libraryPicture=sf.libraryPicture;
                c.libraryIndex=sf.libraryIndex;
                const std::optional<std::int64_t> currentPoc = currentDisplayOrderKnown
                    ? std::optional<std::int64_t>(curDisp) : std::nullopt;
                const std::optional<std::int64_t> referencePoc = sf.displayOrderKnown
                    ? std::optional<std::int64_t>(sf.displayIndex) : std::nullopt;
                c.isPast = referenceIsBeforeDisplayPoc(currentPoc, referencePoc);
                c.thumbnail = sf.thumbnail;
                for(auto r0 : sf.referencesList0) if(r0 == r) c.referenceListMask |= 1;
                for(auto r1 : sf.referencesList1) if(r1 == r) c.referenceListMask |= 2;
                cards.push_back(std::move(c));
            }
        }
        return cards;
}

class DpbInfoWidget final : public QWidget {
public:
    std::vector<DpbFrameCard> dpbFrames;
    int currentFrameDisplayIdx{0};
    std::function<void(int)> frameSelected;

    explicit DpbInfoWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setMinimumHeight(105);
    }

    void setDpb(const std::vector<DpbFrameCard>& frames, int currentDisp) {
        dpbFrames = frames;
        currentFrameDisplayIdx = currentDisp;
        updateLayout();
        update();
    }

    void setDpb(const std::vector<StreamFrameItem>& streamFrames, int curDecIdx, const std::vector<std::size_t>& refIndices) {
        auto cards=dpbCardsForReferences(streamFrames,curDecIdx,refIndices);
        const int curDisp=curDecIdx>=0 && std::size_t(curDecIdx)<streamFrames.size()?streamFrames[curDecIdx].displayIndex:curDecIdx;
        setDpb(cards, curDisp);
    }

    const int cardW = 90;
    const int cardH = 75;
    const int cardSpacing = 10;

    void updateLayout() {
        const int totalW = int(dpbFrames.size()) * (cardW + cardSpacing) + 24;
        setMinimumWidth(totalW);
        resize(totalW, height());
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(246, 246, 246));

        if(dpbFrames.empty()) {
            p.setPen(QColor(128, 128, 128));
            p.drawText(rect(), Qt::AlignCenter, "No reference frames in DPB for current picture");
            return;
        }

        auto font = p.font();
        font.setPixelSize(11);
        p.setFont(font);

        for(std::size_t i = 0; i < dpbFrames.size(); ++i) {
            const auto& f = dpbFrames[i];
            const int x = 12 + int(i) * (cardW + cardSpacing);
            const int y = 10;
            const QRect cardRect(x, y, cardW, cardH);

            // Card background and border (2px black outline)
            p.fillRect(cardRect, Qt::white);
            p.setPen(QPen(Qt::black, 2.0));
            p.drawRect(cardRect);

            // Left 4px vertical color strip
            const QColor stripCol = (f.codingType == 1) ? QColor(160, 32, 32)
                                  : (f.codingType == 3) ? QColor(32, 160, 32)
                                  : QColor(32, 48, 160);
            p.fillRect(QRect(x + 2, y + 2, 4, cardH - 4), stripCol);

            // Header text: dec/disp
            p.setPen(Qt::black);
            p.drawText(QRect(x + 8, y + 3, cardW - 12, 14), Qt::AlignCenter, QString("%1/%2").arg(f.decodeIndex).arg(f.displayOrderKnown?QString::number(f.displayIndex):QStringLiteral("N/A")));

            // Thumbnail image in middle
            const QRect thumbRect(x + 8, y + 18, cardW - 14, 38);
            if(!f.thumbnail.isNull()) {
                p.drawImage(thumbRect, f.thumbnail);
            } else {
                p.fillRect(thumbRect, QColor(220, 220, 220));
            }

            // Bottom info: arrow, ST/LT, POC
            const QRect bottomRect(x + 8, y + 57, cardW - 12, 16);
            p.setPen(!f.isPast ? QColor(110, 110, 110) : *f.isPast ? QColor(30, 80, 220) : QColor(30, 180, 30));
            const QString direction = !f.isPast ? QStringLiteral("?")
                                      : *f.isPast ? QString::fromUtf8("←") : QString::fromUtf8("→");
            p.drawText(bottomRect, Qt::AlignLeft | Qt::AlignVCenter, direction);

            p.setPen(Qt::black);
            const QString pocText = f.pocKnown ? QString("POC=%1").arg(f.poc) : QStringLiteral("POC=N/A");
            p.drawText(bottomRect.adjusted(14, 0, -22, 0), Qt::AlignLeft | Qt::AlignVCenter, pocText);
            p.drawText(bottomRect, Qt::AlignRight | Qt::AlignVCenter, f.libraryPicture ? "LIB" : f.isLongTerm ? "LT" : "ST");

            // Reference-list membership: orange = L0, blue = L1, both = bi.
            if(f.referenceListMask & 1) p.fillRect(QRect(x + cardW - 17, y + 6, 5, 5), QColor(245, 140, 30));
            if(f.referenceListMask & 2) p.fillRect(QRect(x + cardW - 10, y + 6, 5, 5), QColor(60, 150, 230));
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if(dpbFrames.empty() || event->button() != Qt::LeftButton) return;
        for(std::size_t i = 0; i < dpbFrames.size(); ++i) {
            const int x = 12 + int(i) * (cardW + cardSpacing);
            const int y = 10;
            const QRect cardRect(x, y, cardW, cardH);
            if(cardRect.contains(event->pos())) {
                if(frameSelected) frameSelected(dpbFrames[i].decodeIndex);
                break;
            }
        }
    }
};

} // namespace sqa
