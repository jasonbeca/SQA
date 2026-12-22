#include "syntax_dock_widget.h"
#include <QSplitter>
#include <QHeaderView>
#include <QRegularExpression>
#include <QFont>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <limits>

namespace sqa {

namespace {

struct SyntaxClassifier {
    static QString cleanRefName(const QString& raw) {
        static const QRegularExpression refElem(R"(ref\[(\d+)\]\.(.*))");
        auto m = refElem.match(raw);
        if(m.hasMatch()) {
            return QString("%1[%2]").arg(m.captured(2)).arg(m.captured(1));
        }
        return raw;
    }

    struct GroupResult {
        QString groupKey;
        QString displayName;
    };

    static GroupResult classifySps(const QString& qname) {
        static const QRegularExpression rplRegex(R"(layer\[(\d+)\]\.list\[(\d+)\]\.set\[(\d+)\]\.(.*))");
        static const QRegularExpression rplCountRegex(R"(layer\[(\d+)\]\.list\[(\d+)\]\.num_ref_pic_list_set)");
        static const QRegularExpression wqRegex(R"(weight_quant_coeff(\d+)\[(\d+)\])");

        auto matchRpl = rplRegex.match(qname);
        if(matchRpl.hasMatch()) {
            const QString layer = matchRpl.captured(1);
            const QString list = matchRpl.captured(2);
            const QString set = matchRpl.captured(3);
            const QString sub = matchRpl.captured(4);
            return {
                QString("reference_picture_list_set(%1, %2, %3)").arg(layer).arg(list).arg(set),
                cleanRefName(sub)
            };
        }
        auto matchRplCount = rplCountRegex.match(qname);
        if(matchRplCount.hasMatch()) {
            return {"", QString("num_ref_pic_list_set[%1][%2]").arg(matchRplCount.captured(1)).arg(matchRplCount.captured(2))};
        }
        auto matchWq = wqRegex.match(qname);
        if(matchWq.hasMatch()) {
            return {
                QString("weight_quant_data(%1)").arg(matchWq.captured(1)),
                QString("weight_quant_coeff[%1]").arg(matchWq.captured(2))
            };
        }
        return {"", qname};
    }

    static GroupResult classifyPps(const QString& qname) {
        static const QRegularExpression wqRegex(R"(weight_quant_coeff(\d+)\[(\d+)\])");
        auto matchWq = wqRegex.match(qname);
        if(matchWq.hasMatch()) {
            return {
                QString("weight_quant_data(%1)").arg(matchWq.captured(1)),
                QString("weight_quant_coeff[%1]").arg(matchWq.captured(2))
            };
        }
        if(qname.contains("weight_quant_param_delta")) {
            return {"weight_quant_param()", qname};
        }
        return {"", qname};
    }

    static GroupResult classifyPh(const QString& qname) {
        static const QRegularExpression phRplRegex(R"(picture\.list\[?(\d+)?\]?\.(?:set\[(\d+)\]\.)?(.*))");
        auto matchRpl = phRplRegex.match(qname);
        if(matchRpl.hasMatch()) {
            QString listIdx = matchRpl.captured(1);
            if(listIdx.isEmpty()) listIdx = "0";
            QString setIdx = matchRpl.captured(2);
            QString sub = matchRpl.captured(3).isEmpty() ? matchRpl.captured(0) : matchRpl.captured(3);
            QString group = setIdx.isEmpty()
                ? QString("reference_picture_list_set(%1)").arg(listIdx)
                : QString("reference_picture_list_set(%1, %2)").arg(listIdx).arg(setIdx);
            return {group, cleanRefName(sub)};
        }
        if(qname.contains("esao")) {
            static const QRegularExpression esaoComp(R"(.*\[(\d+)\].*)");
            auto mc = esaoComp.match(qname);
            QString c = mc.hasMatch() ? mc.captured(1) : "0";
            QString dname = qname;
            static const QRegularExpression coeffRegex(R"(esao_filter_coeff.*\[(\d+)\]$)");
            auto mcoeff = coeffRegex.match(qname);
            if(mcoeff.hasMatch()) dname = QString("esao_filter_coeff[%1]").arg(mcoeff.captured(1));
            return {QString("esao_parameter(%1)").arg(c), dname};
        }
        if(qname.contains("ccsao")) {
            static const QRegularExpression ccsaoComp(R"(.*\[(\d+)\].*)");
            auto mc = ccsaoComp.match(qname);
            QString c = mc.hasMatch() ? mc.captured(1) : "1";
            QString dname = qname;
            static const QRegularExpression offsetRegex(R"(ccsao_offset.*\[(\d+)\]$)");
            auto moff = offsetRegex.match(qname);
            if(moff.hasMatch()) dname = QString("ccsao_offset[%1]").arg(moff.captured(1));
            return {QString("ccsao_parameter(%1)").arg(c), dname};
        }
        if(qname.contains("alf")) {
            static const QRegularExpression alfComp(R"(.*\[(\d+)\].*)");
            auto mc = alfComp.match(qname);
            QString c = mc.hasMatch() ? mc.captured(1) : "0";
            QString dname = qname;
            static const QRegularExpression coeffRegex(R"(alf_coeff_.*\[(\d+)\]$)");
            auto mcoeff = coeffRegex.match(qname);
            if(mcoeff.hasMatch()) dname = QString("alf_coeff[%1]").arg(mcoeff.captured(1));
            return {QString("alf_parameter(%1)").arg(c), dname};
        }
        if(qname.startsWith("dbr_") || qname.startsWith("picture_dbr_") || qname.contains("alpha_c_offset") || qname.contains("beta_offset")) {
            return {"deblocking_filter_data()", qname};
        }
        return {"", qname};
    }
};

void applyBoldBranches(QTreeWidget* tree, int nameCol = 0) {
    if(!tree) return;
    for(int i = 0; i < tree->topLevelItemCount(); ++i) {
        std::function<void(QTreeWidgetItem*)> styleItem = [&](QTreeWidgetItem* item) {
            if(item->childCount() > 0) {
                QFont f = item->font(nameCol);
                f.setBold(true);
                item->setFont(nameCol, f);
            }
            for(int c = 0; c < item->childCount(); ++c) styleItem(item->child(c));
        };
        styleItem(tree->topLevelItem(i));
    }
}

} // namespace

SyntaxDockWidget::SyntaxDockWidget(QWidget* parent)
    : QTabWidget(parent) {
    setObjectName("syntaxTabs");
    setTabPosition(QTabWidget::South);
    setupUi();
}

void SyntaxDockWidget::setDataContext(const SyntaxDataContext& ctx) {
    m_ctx = ctx;
}

void SyntaxDockWidget::clear() {
    m_currentPicIndex = -1;
    if(syntaxTree) syntaxTree->clear();
    nalRoots.clear();
    if(unitsTotalLabel) unitsTotalLabel->setText("0 units total");
    if(spsTree) spsTree->clear();
    if(ppsTree) ppsTree->clear();
    if(phTree) phTree->clear();
    if(patchTree) patchTree->clear();
    if(seiTreeUpper) seiTreeUpper->clear();
    if(seiTreeLower) seiTreeLower->clear();
    if(cuTreeUpper) cuTreeUpper->clear();
    if(cuDetailEdit) cuDetailEdit->setHtml("<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#888888;padding:8px;'>Select a CU in canvas to inspect syntax</div>");
    if(tuTreeUpper) tuTreeUpper->clear();
    if(tuDetailEdit) tuDetailEdit->setHtml("<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#888888;padding:8px;'>Select a TU in canvas to inspect syntax</div>");
    if(qmTable) qmTable->clear();
    if(qmStatusLabel) qmStatusLabel->setText("Unavailable: no bitstream loaded");
    if(refList0) refList0->clear();
    if(refList1) refList1->clear();
    if(refDpbText) refDpbText->clear();
    if(statsTextEdit) statsTextEdit->clear();
    if(statsPieChart) statsPieChart->setData({});
    if(hrdTree) hrdTree->clear();
}

void SyntaxDockWidget::setupUi() {
    setupNalTab();
    setupDedicatedTabs();
}

void SyntaxDockWidget::setupNalTab() {
    syntaxTree = new QTreeWidget(this);
    syntaxTree->setObjectName("nalSyntaxTree");
    syntaxTree->setHeaderLabels({"Pos", "NAL Idx: Type: Name", "LId", "TId", "Size"});
    syntaxTree->setAlternatingRowColors(false);
    syntaxTree->setStyleSheet(
        "QTreeWidget#nalSyntaxTree {"
        "    background-color: #ffffff;"
        "    alternate-background-color: #ffffff;"
        "}"
        "QTreeWidget#nalSyntaxTree::item:selected {"
        "    background-color: #cce8ff;"
        "    color: #000080;"
        "}"
    );
    syntaxTree->setColumnWidth(0, 55);
    syntaxTree->setColumnWidth(1, 260);
    syntaxTree->setColumnWidth(2, 35);
    syntaxTree->setColumnWidth(3, 50);
    syntaxTree->setColumnWidth(4, 60);
    syntaxTree->header()->setStretchLastSection(false);
    syntaxTree->header()->setSectionResizeMode(1, QHeaderView::Stretch);

    auto* nalPanel = new QWidget(this);
    auto* nalLayout = new QVBoxLayout(nalPanel);
    nalLayout->setContentsMargins(0, 0, 0, 0);
    nalLayout->setSpacing(2);

    auto* nalHeader = new QHBoxLayout;
    unitsTotalLabel = new QLabel("0 units total", nalPanel);
    unitsTotalLabel->setStyleSheet("font-family: monospace; font-weight: bold; color: #333333; padding-left: 4px;");
    auto* nalHex = new QToolButton(nalPanel);
    nalHex->setText("Hex");
    nalHex->setEnabled(true);
    auto* filter = new QLineEdit(nalPanel);
    filter->setPlaceholderText("Filter");
    filter->setObjectName("syntaxFilter");

    nalHeader->addWidget(unitsTotalLabel);
    nalHeader->addStretch();
    nalHeader->addWidget(filter);
    nalHeader->addWidget(nalHex);
    nalLayout->addLayout(nalHeader);
    nalLayout->addWidget(syntaxTree);

    addTab(nalPanel, "NAL");

    connect(filter, &QLineEdit::textChanged, this, [this](const QString& query) {
        if(!syntaxTree) return;
        std::function<bool(QTreeWidgetItem*)> match = [&](QTreeWidgetItem* item) {
            bool visible = query.isEmpty() || item->text(1).contains(query, Qt::CaseInsensitive) || item->text(0).contains(query, Qt::CaseInsensitive);
            for(int i = 0; i < item->childCount(); ++i) visible = match(item->child(i)) || visible;
            item->setHidden(!visible);
            if(visible && !query.isEmpty()) item->setExpanded(true);
            return visible;
        };
        for(int i = 0; i < syntaxTree->topLevelItemCount(); ++i) match(syntaxTree->topLevelItem(i));
    });

    bindHexHighlight(syntaxTree);
}

void SyntaxDockWidget::bindHexHighlight(QTreeWidget* tree) {
    if(!tree) return;
    connect(tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if(!item) {
            emit highlightHexRequested({});
            return;
        }
        const auto addresses = item->data(0, Qt::UserRole).toList();
        emit highlightHexRequested(addresses);
    });
}

void SyntaxDockWidget::focusNalInSyntaxTree(std::size_t nalIndex) {
    if(!syntaxTree) return;
    if(nalIndex < nalRoots.size() && nalRoots[nalIndex]) {
        auto* target = nalRoots[nalIndex];
        syntaxTree->setCurrentItem(target);
        syntaxTree->scrollToItem(target, QAbstractItemView::PositionAtCenter);
    }
}

void SyntaxDockWidget::setupDedicatedTabs() {
    const QString tableStyle =
        "QTreeView { background-color: #ffffff; alternate-background-color: #ffffff; border: none; outline: none; }"
        "QTreeView::item { border-bottom: 1px solid #e2e2e2; padding-top: 1px; padding-bottom: 1px; color: #111111; }"
        "QTreeView::item:hover { background-color: #f2f7ff; }"
        "QTreeView::item:selected { background-color: #0078d7; color: #ffffff; }"
        "QHeaderView::section { background-color: #f6f6f6; color: #222222; padding: 2px 4px; border: 1px solid #dcdcdc; }";

    for(const auto& name : QStringList{"SPS", "PPS", "PH", "Patch", "SEI", "CU", "TU", "QM", "Ref Lists", "Stats", "HRD"}) {
        auto* panel = new QWidget(this);
        auto* layout = new QVBoxLayout(panel);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        auto* header = new QHBoxLayout;
        auto* query = new QLineEdit(panel);
        query->setPlaceholderText("Filter");
        auto* hexBtn = new QToolButton(panel);
        hexBtn->setText("Hex");
        hexBtn->setEnabled(true);
        header->addWidget(query);
        header->addWidget(hexBtn);
        layout->addLayout(header);

        auto* tree = new QTreeWidget(panel);
        tree->setRootIsDecorated(true);
        tree->setAlternatingRowColors(false);
        tree->setStyleSheet(tableStyle);

        if(name == "SPS") {
            spsTree = tree;
            tree->setHeaderLabels({"SE Name", "Value"});
            tree->setToolTip("Sequence Parameter Set syntax tree");
            tree->header()->setStretchLastSection(false);
            tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
            tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
            bindHexHighlight(tree);
            layout->addWidget(tree);
        } else if(name == "PPS") {
            ppsTree = tree;
            tree->setHeaderLabels({"SE Name", "Value"});
            tree->setToolTip("Picture Parameter Set syntax tree");
            tree->header()->setStretchLastSection(false);
            tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
            tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
            bindHexHighlight(tree);
            layout->addWidget(tree);
        } else if(name == "PH") {
            phTree = tree;
            tree->setHeaderLabels({"SE Name", "Value"});
            tree->setToolTip("Picture Header syntax tree");
            tree->header()->setStretchLastSection(false);
            tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
            tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
            bindHexHighlight(tree);
            layout->addWidget(tree);
        } else if(name == "Patch") {
            patchTree = tree;
            tree->setHeaderLabels({"SE Name", "Value"});
            tree->setToolTip("Patch Header syntax tree");
            tree->header()->setStretchLastSection(false);
            tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
            tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
            bindHexHighlight(tree);
            layout->addWidget(tree);
        } else if(name == "SEI") {
            seiTreeUpper = tree;
            tree->setHeaderLabels({"P/S", "Type Name", "Size"});
            tree->setToolTip("SEI messages list");
            auto* split = new QSplitter(Qt::Vertical, panel);
            split->addWidget(tree);
            auto* lower = new QTreeWidget(split);
            lower->setRootIsDecorated(true);
            lower->setAlternatingRowColors(false);
            lower->setStyleSheet(tableStyle);
            lower->setHeaderLabels({"SE Name", "Value", "Bits"});
            seiTreeLower = lower;
            bindHexHighlight(lower);
            split->addWidget(lower);
            split->setSizes({350, 200});
            layout->addWidget(split);

            connect(seiTreeUpper, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
                if(!seiTreeLower) return;
                seiTreeLower->clear();
                if(!item) return;
                const auto pt = item->data(0, Qt::UserRole).toPoint();
                const auto nalIdx = std::size_t(pt.x());
                const auto msgIdx = std::size_t(pt.y());
                const auto& seis = m_ctx.seis ? *m_ctx.seis : std::map<std::size_t, sqa::SeiReport>{};
                if(seis.contains(nalIdx) && msgIdx < seis.at(nalIdx).messages.size()) {
                    const auto& msg = seis.at(nalIdx).messages[msgIdx];
                    auto* typeItem = new QTreeWidgetItem(seiTreeLower, {"payload_type", QString::number(msg.payloadType), ""});
                    QVariantList typeAddresses;
                    std::size_t typeBits = 0;
                    for(const auto& field : msg.payloadTypeFields) {
                        typeBits += field.bitCount;
                        for(auto byte : field.fileBytes) typeAddresses.append(qulonglong(byte));
                    }
                    typeItem->setData(0, Qt::UserRole, typeAddresses);
                    typeItem->setText(2, QString::number(typeBits));
                    auto* sizeItem = new QTreeWidgetItem(seiTreeLower, {"payload_size", QString::number(msg.payloadSize), ""});
                    QVariantList sizeAddresses;
                    std::size_t sizeBits = 0;
                    for(const auto& field : msg.payloadSizeFields) {
                        sizeBits += field.bitCount;
                        for(auto byte : field.fileBytes) sizeAddresses.append(qulonglong(byte));
                    }
                    sizeItem->setData(0, Qt::UserRole, sizeAddresses);
                    sizeItem->setText(2, QString::number(sizeBits));
                    auto* sub = new QTreeWidgetItem(seiTreeLower, {QString::fromStdString(msg.payloadName) + "()", "", ""});
                    sub->setExpanded(true);
                    for(const auto& f : msg.fields) {
                        auto* fitem = new QTreeWidgetItem(sub, {QString::fromStdString(f.name), QString::number(f.value), QString::number(f.bitCount)});
                        QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b));
                        fitem->setData(0, Qt::UserRole, addresses);
                    }
                    const QColor childBg(255, 255, 255);
                    const QColor childFg(0, 0, 220);
                    for(int i = 0; i < seiTreeLower->topLevelItemCount(); ++i) {
                        auto* top = seiTreeLower->topLevelItem(i);
                        for(int c = 0; c < seiTreeLower->columnCount(); ++c) {
                            top->setBackground(c, childBg);
                            top->setForeground(c, childFg);
                            QFont f = top->font(c);
                            if(top->childCount() > 0) f.setBold(true);
                            top->setFont(c, f);
                        }
                        for(int j = 0; j < top->childCount(); ++j) {
                            auto* ch = top->child(j);
                            for(int c = 0; c < seiTreeLower->columnCount(); ++c) {
                                ch->setBackground(c, childBg);
                                ch->setForeground(c, childFg);
                            }
                        }
                    }
                }
            });
        } else if(name == "CU") {
            cuTreeUpper = tree;
            cuHexBtn = hexBtn;
            cuHexBtn->setCheckable(true);
            cuSeBtn = new QToolButton(panel);
            cuSeBtn->setText("SE");
            cuSeBtn->setToolTip("Toggle Syntax Elements only / include derived info");
            cuSeBtn->setCheckable(true);
            cuSeBtn->setChecked(cuSeMode);
            header->addWidget(cuSeBtn);
            tree->setHeaderLabels({"Pos", "R", "V", "SE Name", "Value", "Bits", "Bits, %", "Decoding type", "Ctx Idx", "State before", "State after"});
            tree->setToolTip("Coding Unit syntax tree");
            tree->setRootIsDecorated(false);
            tree->setIndentation(0);
            tree->setColumnWidth(0, 95);
            tree->setColumnWidth(1, 35);
            tree->setColumnWidth(2, 35);
            tree->setColumnWidth(3, 180);
            tree->setColumnWidth(4, 45);
            tree->setColumnWidth(5, 45);
            tree->setColumnWidth(6, 55);
            tree->setColumnWidth(7, 85);
            tree->setColumnWidth(8, 55);
            tree->setColumnWidth(9, 70);
            tree->setColumnWidth(10, 70);
            bindHexHighlight(tree);

            connect(cuSeBtn, &QToolButton::toggled, this, [this](bool checked) {
                cuSeMode = checked;
                if(!cuTreeUpper) return;
                std::function<void(QTreeWidgetItem*)> applyFilter = [&](QTreeWidgetItem* item) {
                    if(!item) return;
                    const bool isSe = item->data(3, Qt::UserRole + 2).toBool();
                    item->setHidden(cuSeMode && !isSe);
                    for(int i = 0; i < item->childCount(); ++i) {
                        applyFilter(item->child(i));
                    }
                };
                for(int i = 0; i < cuTreeUpper->topLevelItemCount(); ++i) {
                    applyFilter(cuTreeUpper->topLevelItem(i));
                }
            });

            connect(cuHexBtn, &QToolButton::toggled, this, [this](bool checked) {
                cuHexMode = checked;
                if(!cuTreeUpper) return;
                std::function<void(QTreeWidgetItem*)> updateHexInPlace = [&](QTreeWidgetItem* item) {
                    if(!item) return;
                    if(item->data(1, Qt::UserRole).isValid()) {
                        int r = item->data(1, Qt::UserRole).toInt();
                        item->setText(1, cuHexMode ? QString::number(r, 16).toUpper() : QString::number(r));
                    }
                    if(item->data(2, Qt::UserRole).isValid()) {
                        int v = item->data(2, Qt::UserRole).toInt();
                        item->setText(2, cuHexMode ? QString::number(v, 16).toUpper() : QString::number(v));
                    }
                    if(item->data(4, Qt::UserRole).isValid()) {
                        QString s = item->data(4, Qt::UserRole).toString();
                        bool ok = false;
                        int iv = s.toInt(&ok);
                        if(ok) {
                            item->setText(4, cuHexMode ? QString::number(iv, 16).toUpper() : s);
                        }
                    }
                    for(int i = 0; i < item->childCount(); ++i) {
                        updateHexInPlace(item->child(i));
                    }
                };
                for(int i = 0; i < cuTreeUpper->topLevelItemCount(); ++i) {
                    updateHexInPlace(cuTreeUpper->topLevelItem(i));
                }
                if(auto* cur = cuTreeUpper->currentItem()) {
                    emit cuTreeUpper->currentItemChanged(cur, nullptr);
                }
            });

            connect(cuTreeUpper, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) {
                if(!item || item->childCount() == 0) return;
                const bool willExpand = !item->isExpanded();
                item->setExpanded(willExpand);
                const QString rawName = item->data(3, Qt::UserRole).toString();
                const int depth = item->data(3, Qt::UserRole + 1).toInt();
                item->setText(3, QString(depth * 4, ' ') + (willExpand ? "⌄ " : "› ") + rawName);
            });

            auto* split = new QSplitter(Qt::Vertical, panel);
            split->addWidget(tree);
            cuDetailEdit = new QTextEdit(split);
            cuDetailEdit->setReadOnly(true);
            cuDetailEdit->setStyleSheet("background-color: #ffffff; border: none; border-top: 1px solid #dcdcdc;");
            cuDetailEdit->setHtml("<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#333333;padding:4px;'>Select a syntax element first</div>");
            split->addWidget(cuDetailEdit);
            split->setSizes({380, 180});
            layout->addWidget(split);

            connect(cuTreeUpper, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
                if(!item || !cuDetailEdit) return;
                if(item->childCount() > 0 && item->text(0).isEmpty()) {
                    cuDetailEdit->setHtml(QString(
                        "<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#111111;line-height:1.6;padding:6px;'>"
                        "<p style='margin:2px 0;'><b>Syntax Node:</b> <span style='color:#0055cc;font-weight:bold;'>%1</span></p>"
                        "<p style='margin:2px 0;'><b>Total Sub-bits:</b> %2 &nbsp; (%3%)</p>"
                        "</div>"
                    ).arg(item->text(3).trimmed()).arg(item->text(5)).arg(item->text(6)));
                    return;
                }
                cuDetailEdit->setHtml(QString(
                    "<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#111111;line-height:1.6;padding:6px;'>"
                    "<p style='margin:2px 0;'><b>Syntax Element:</b> <span style='color:#0055cc;font-weight:bold;'>%1</span></p>"
                    "<p style='margin:2px 0;'><b>Position:</b> %2 &nbsp;&nbsp; <b>Value:</b> <span style='color:#d9534f;font-weight:bold;'>%3</span></p>"
                    "<p style='margin:2px 0;'><b>Bits:</b> %4 &nbsp; (%5%) &nbsp;&nbsp; <b>Decoding Type:</b> %6</p>"
                    "<p style='margin:2px 0;'><b>Context Index:</b> %7 &nbsp;&nbsp; <b>State:</b> %8 &rarr; %9</p>"
                    "</div>"
                ).arg(item->text(3).trimmed()).arg(item->text(0)).arg(item->text(4)).arg(item->text(5)).arg(item->text(6)).arg(item->text(7)).arg(item->text(8)).arg(item->text(9)).arg(item->text(10)));
            });
        } else if(name == "TU") {
            tuTreeUpper = tree;
            tuHexBtn = hexBtn;
            tuHexBtn->setCheckable(true);
            tuSeBtn = new QToolButton(panel);
            tuSeBtn->setText("SE");
            tuSeBtn->setToolTip("Toggle Syntax Elements only / include derived info");
            tuSeBtn->setCheckable(true);
            tuSeBtn->setChecked(tuSeMode);
            header->addWidget(tuSeBtn);
            tree->setHeaderLabels({"Pos", "R", "V", "SE Name", "Value", "Bits", "Bits, %", "Decoding type", "Ctx Idx", "State before", "State after"});
            tree->setToolTip("Transform Unit syntax tree");
            tree->setRootIsDecorated(false);
            tree->setIndentation(0);
            tree->setColumnWidth(0, 95);
            tree->setColumnWidth(1, 35);
            tree->setColumnWidth(2, 35);
            tree->setColumnWidth(3, 180);
            tree->setColumnWidth(4, 45);
            tree->setColumnWidth(5, 45);
            tree->setColumnWidth(6, 55);
            tree->setColumnWidth(7, 85);
            tree->setColumnWidth(8, 55);
            tree->setColumnWidth(9, 70);
            tree->setColumnWidth(10, 70);
            bindHexHighlight(tree);

            connect(tuSeBtn, &QToolButton::toggled, this, [this](bool checked) {
                tuSeMode = checked;
                if(!tuTreeUpper) return;
                std::function<void(QTreeWidgetItem*)> applyFilter = [&](QTreeWidgetItem* item) {
                    if(!item) return;
                    const bool isSe = item->data(3, Qt::UserRole + 2).toBool();
                    item->setHidden(tuSeMode && !isSe);
                    for(int i = 0; i < item->childCount(); ++i) {
                        applyFilter(item->child(i));
                    }
                };
                for(int i = 0; i < tuTreeUpper->topLevelItemCount(); ++i) {
                    applyFilter(tuTreeUpper->topLevelItem(i));
                }
            });

            connect(tuHexBtn, &QToolButton::toggled, this, [this](bool checked) {
                tuHexMode = checked;
                if(!tuTreeUpper) return;
                std::function<void(QTreeWidgetItem*)> updateHexInPlace = [&](QTreeWidgetItem* item) {
                    if(!item) return;
                    if(item->data(1, Qt::UserRole).isValid()) {
                        int r = item->data(1, Qt::UserRole).toInt();
                        item->setText(1, tuHexMode ? QString::number(r, 16).toUpper() : QString::number(r));
                    }
                    if(item->data(2, Qt::UserRole).isValid()) {
                        int v = item->data(2, Qt::UserRole).toInt();
                        item->setText(2, tuHexMode ? QString::number(v, 16).toUpper() : QString::number(v));
                    }
                    if(item->data(4, Qt::UserRole).isValid()) {
                        QString s = item->data(4, Qt::UserRole).toString();
                        bool ok = false;
                        int iv = s.toInt(&ok);
                        if(ok) {
                            item->setText(4, tuHexMode ? QString::number(iv, 16).toUpper() : s);
                        }
                    }
                    for(int i = 0; i < item->childCount(); ++i) {
                        updateHexInPlace(item->child(i));
                    }
                };
                for(int i = 0; i < tuTreeUpper->topLevelItemCount(); ++i) {
                    updateHexInPlace(tuTreeUpper->topLevelItem(i));
                }
                if(auto* cur = tuTreeUpper->currentItem()) {
                    emit tuTreeUpper->currentItemChanged(cur, nullptr);
                }
            });

            connect(tuTreeUpper, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) {
                if(!item || item->childCount() == 0) return;
                const bool willExpand = !item->isExpanded();
                item->setExpanded(willExpand);
                const QString rawName = item->data(3, Qt::UserRole).toString();
                const int depth = item->data(3, Qt::UserRole + 1).toInt();
                item->setText(3, QString(depth * 4, ' ') + (willExpand ? "⌄ " : "› ") + rawName);
            });

            auto* split = new QSplitter(Qt::Vertical, panel);
            split->addWidget(tree);
            tuDetailEdit = new QTextEdit(split);
            tuDetailEdit->setReadOnly(true);
            tuDetailEdit->setStyleSheet("background-color: #ffffff; border: none; border-top: 1px solid #dcdcdc;");
            tuDetailEdit->setHtml("<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#333333;padding:4px;'>Select a syntax element first</div>");
            split->addWidget(tuDetailEdit);
            split->setSizes({380, 180});
            layout->addWidget(split);

            connect(tuTreeUpper, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
                if(!item || !tuDetailEdit) return;
                if(item->childCount() > 0 && item->text(0).isEmpty()) {
                    tuDetailEdit->setHtml(QString(
                        "<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#111111;line-height:1.6;padding:6px;'>"
                        "<p style='margin:2px 0;'><b>Syntax Node:</b> <span style='color:#0055cc;font-weight:bold;'>%1</span></p>"
                        "<p style='margin:2px 0;'><b>Total Sub-bits:</b> %2 &nbsp; (%3%)</p>"
                        "</div>"
                    ).arg(item->text(3).trimmed()).arg(item->text(5)).arg(item->text(6)));
                    return;
                }
                tuDetailEdit->setHtml(QString(
                    "<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#111111;line-height:1.6;padding:6px;'>"
                    "<p style='margin:2px 0;'><b>Syntax Element:</b> <span style='color:#0055cc;font-weight:bold;'>%1</span></p>"
                    "<p style='margin:2px 0;'><b>Position:</b> %2 &nbsp;&nbsp; <b>Value:</b> <span style='color:#d9534f;font-weight:bold;'>%3</span></p>"
                    "<p style='margin:2px 0;'><b>Bits:</b> %4 &nbsp; (%5%) &nbsp;&nbsp; <b>Decoding Type:</b> %6</p>"
                    "<p style='margin:2px 0;'><b>Context Index:</b> %7 &nbsp;&nbsp; <b>State:</b> %8 &rarr; %9</p>"
                    "</div>"
                ).arg(item->text(3).trimmed()).arg(item->text(0)).arg(item->text(4)).arg(item->text(5)).arg(item->text(6)).arg(item->text(7)).arg(item->text(8)).arg(item->text(9)).arg(item->text(10)));
            });
        } else if(name == "QM") {
            delete tree;
            auto* qmBar = new QHBoxLayout();
            qmCombo = new QComboBox(panel);
            qmCombo->addItems({"4x4", "8x8", "16x16", "32x32"});
            qmCombo->setEnabled(true);
            qmBar->addWidget(new QLabel("Size:", panel));
            qmBar->addWidget(qmCombo);

            qmViewModeCombo = new QComboBox(panel);
            qmViewModeCombo->addItems({"Table + 2D Heatmap", "2D Heatmap Only", "3D Topology Only", "Table Only"});
            qmBar->addWidget(new QLabel("View:", panel));
            qmBar->addWidget(qmViewModeCombo);
            layout->addLayout(qmBar);

            qmStatusLabel = new QLabel(panel);
            qmStatusLabel->setWordWrap(true);
            qmStatusLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
            layout->addWidget(qmStatusLabel);

            qmTable = new QTableWidget(4, 4, panel);
            qmTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
            qmTable->setStyleSheet("background-color: #242730; gridline-color: #383c4a; color: #ffffff;");
            layout->addWidget(qmTable, 1);

            qmVisualWidget = new QmVisualWidget(panel);
            layout->addWidget(qmVisualWidget, 1);

            connect(qmViewModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx){
                if(idx == 0) {
                    qmTable->setVisible(true);
                    qmVisualWidget->setVisible(true);
                    qmVisualWidget->setViewMode(sqa::QmViewMode::Heatmap2D);
                } else if(idx == 1) {
                    qmTable->setVisible(false);
                    qmVisualWidget->setVisible(true);
                    qmVisualWidget->setViewMode(sqa::QmViewMode::Heatmap2D);
                } else if(idx == 2) {
                    qmTable->setVisible(false);
                    qmVisualWidget->setVisible(true);
                    qmVisualWidget->setViewMode(sqa::QmViewMode::Topology3D);
                } else {
                    qmTable->setVisible(true);
                    qmVisualWidget->setVisible(false);
                }
            });

            connect(qmCombo, &QComboBox::currentTextChanged, this, [this](const QString& txt) {
                int sz = 4;
                if(txt == "8x8") sz = 8;
                else if(txt == "16x16") sz = 16;
                else if(txt == "32x32") sz = 32;
                updateQmTable(sz, m_currentPicIndex);
            });
        } else if(name == "Ref Lists") {
            delete tree;
            query->setVisible(false);
            refHexBtn = hexBtn;
            refHexBtn->setCheckable(true);
            connect(refHexBtn, &QToolButton::toggled, this, [this](bool checked) {
                refHexMode = checked;
                if(m_currentPicIndex >= 0) updateRefLists(m_currentPicIndex);
            });

            auto makeRefTree = [&](const QStringList& headers, int height) {
                auto* t = new QTreeWidget(panel);
                t->setHeaderLabels(headers);
                t->setRootIsDecorated(false);
                t->setStyleSheet(tableStyle);
                t->setAlternatingRowColors(false);
                t->setMinimumHeight(height);
                t->header()->setStretchLastSection(false);
                for(int c = 0; c < headers.size(); ++c) {
                    t->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
                }
                return t;
            };

            auto* l0Lbl = new QLabel("List 0:", panel);
            l0Lbl->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px; padding: 2px 4px; color: #111111;");
            layout->addWidget(l0Lbl);

            const QStringList refHeaders = {"Idx", "LayerId", "POC", "LT", "W Y", "O Y", "W Cb", "O Cb", "W Cr", "O Cr"};
            refList0 = makeRefTree(refHeaders, 120);
            layout->addWidget(refList0);

            auto* l1Lbl = new QLabel("List 1:", panel);
            l1Lbl->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px; padding: 2px 4px; color: #111111;");
            layout->addWidget(l1Lbl);

            refList1 = makeRefTree(refHeaders, 80);
            layout->addWidget(refList1);

            auto* dpbLbl = new QLabel("DPB Lists:", panel);
            dpbLbl->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px; padding: 2px 4px; color: #111111;");
            layout->addWidget(dpbLbl);

            refDpbText = new QPlainTextEdit(panel);
            refDpbText->setReadOnly(true);
            refDpbText->setStyleSheet("font-family: Consolas, monospace; font-size: 11px; background-color: #ffffff; border: 1px solid #dcdcdc;");
            layout->addWidget(refDpbText);
        } else if(name == "Stats") {
            delete tree;
            query->setVisible(false);
            hexBtn->setVisible(false);

            auto* statsSplitter = new QSplitter(Qt::Vertical, panel);

            auto* upperPanel = new QWidget(statsSplitter);
            auto* upperLayout = new QVBoxLayout(upperPanel);
            upperLayout->setContentsMargins(0, 0, 0, 0);
            upperLayout->setSpacing(2);

            statsCategoryCombo = new QComboBox(upperPanel);
            statsCategoryCombo->addItems({"Picture Stats", "Stream Stats", "Patch Stats"});
            statsCategoryCombo->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px;");
            upperLayout->addWidget(statsCategoryCombo);
            statsPatchCombo = new QComboBox(upperPanel);
            statsPatchCombo->setToolTip("Select the parsed Patch whose header and statistics are shown");
            statsPatchCombo->hide();
            upperLayout->addWidget(statsPatchCombo);

            statsTextEdit = new QTextEdit(upperPanel);
            statsTextEdit->setReadOnly(true);
            statsTextEdit->setLineWrapMode(QTextEdit::NoWrap);
            statsTextEdit->setStyleSheet("font-family: Consolas, monospace; font-size: 11px; background-color: #ffffff; border: 1px solid #dcdcdc;");
            upperLayout->addWidget(statsTextEdit);
            statsSplitter->addWidget(upperPanel);

            auto* lowerPanel = new QWidget(statsSplitter);
            auto* lowerLayout = new QVBoxLayout(lowerPanel);
            lowerLayout->setContentsMargins(0, 0, 0, 0);
            lowerLayout->setSpacing(2);

            auto* chartToolbar = new QHBoxLayout;
            chartToolbar->setContentsMargins(4, 2, 4, 2);
            chartToolbar->setSpacing(4);

            auto* pbBtn = new QToolButton(lowerPanel);
            pbBtn->setText("P/B");
            pbBtn->setCheckable(true);
            pbBtn->setChecked(true);
            pbBtn->setToolTip("Toggle Pie / Bar chart");
            pbBtn->setStyleSheet("font-family: Consolas, monospace; font-size: 11px; padding: 1px 5px;");

            auto* pctBtn = new QToolButton(lowerPanel);
            pctBtn->setText("%");
            pctBtn->setCheckable(true);
            pctBtn->setChecked(false);
            pctBtn->setToolTip("Toggle Percentage / Raw counts");
            pctBtn->setStyleSheet("font-family: Consolas, monospace; font-size: 11px; padding: 1px 5px;");

            auto* normCombo = new QComboBox(lowerPanel);
            normCombo->addItems({"Raw values", "Area normalized", "Bits normalized"});
            normCombo->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px;");

            chartToolbar->addWidget(pbBtn);
            chartToolbar->addWidget(pctBtn);
            chartToolbar->addWidget(normCombo);
            chartToolbar->addStretch();

            statsChartCombo = new QComboBox(lowerPanel);
            statsChartCombo->addItems({
                "Pred mode", "CU sizes", "PU sizes", "Partition types",
                "Intra luma modes", "Intra chroma modes",
                "TU depth (CU 64)", "TU depth (CU 32)", "TU depth (CU 16)", "TU depth (CU 8)"
            });
            statsChartCombo->setCurrentText("CU sizes");
            statsChartCombo->setStyleSheet("font-family: Segoe UI, sans-serif; font-size: 11px;");
            chartToolbar->addWidget(statsChartCombo);
            lowerLayout->addLayout(chartToolbar);

            statsPieChart = new PieChartWidget(lowerPanel);
            statsPieChart->setMinimumHeight(240);
            lowerLayout->addWidget(statsPieChart);
            statsSplitter->addWidget(lowerPanel);

            statsSplitter->setSizes({260, 240});
            layout->addWidget(statsSplitter);

            connect(pbBtn, &QToolButton::toggled, this, [this](bool checked) {
                if(statsPieChart) statsPieChart->setBarMode(checked);
            });
            connect(pctBtn, &QToolButton::toggled, this, [this](bool checked) {
                if(statsPieChart) statsPieChart->setPercentage(checked);
            });
            connect(normCombo, &QComboBox::currentTextChanged, this, [this](const QString& text) {
                if(statsPieChart) statsPieChart->setNormalization(text);
                if(m_currentPicIndex >= 0) refreshStatsPieChart(std::size_t(m_currentPicIndex));
            });
            connect(statsChartCombo, &QComboBox::currentTextChanged, this, [this](const QString&) {
                if(m_currentPicIndex >= 0) refreshStatsPieChart(std::size_t(m_currentPicIndex));
            });
            connect(statsCategoryCombo, &QComboBox::currentTextChanged, this, [this](const QString&) {
                if(m_currentPicIndex >= 0) updateStatsTab(m_currentPicIndex);
            });
            connect(statsPatchCombo, &QComboBox::currentIndexChanged, this, [this](int) {
                if(m_currentPicIndex >= 0) updateStatsTab(m_currentPicIndex);
            });
        } else if(name == "HRD") {
            hrdTree = tree;
            hrdHexBtn = hexBtn;
            hrdHexBtn->setCheckable(true);
            bindHexHighlight(tree);
            tree->setHeaderLabels({"SE Name", "Value"});
            tree->setRootIsDecorated(false);
            tree->setToolTip("Hypothetical Reference Decoder fullness");
            tree->header()->setStretchLastSection(false);
            tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
            layout->addWidget(tree, 2);
            hrdBufferWidget = new HrdBufferWidget(panel);
            layout->addWidget(hrdBufferWidget, 1);
            connect(hrdBufferWidget, &HrdBufferWidget::frameSelected, this, [this](int decIdx){
                emit pictureJumpRequested(decIdx);
            });

            connect(hrdHexBtn, &QToolButton::toggled, this, [this](bool checked) {
                hrdHexMode = checked;
                if(!hrdTree) return;
                for(int i = 0; i < hrdTree->topLevelItemCount(); ++i) {
                    auto* item = hrdTree->topLevelItem(i);
                    const auto var = item->data(1, Qt::UserRole);
                    if(var.isValid()) {
                        quint64 v = var.toULongLong();
                        item->setText(1, hrdHexMode ? QString("0x%1").arg(v, 0, 16) : QString::number(v));
                    }
                }
            });
        } else {
            layout->addWidget(tree);
        }

        connect(query, &QLineEdit::textChanged, this, [tree](const QString& q) {
            if(!tree) return;
            std::function<bool(QTreeWidgetItem*)> match = [&](QTreeWidgetItem* item) {
                bool visible = q.isEmpty();
                for(int c = 0; c < item->columnCount(); ++c) if(item->text(c).contains(q, Qt::CaseInsensitive)) visible = true;
                for(int i = 0; i < item->childCount(); ++i) visible = match(item->child(i)) || visible;
                item->setHidden(!visible);
                if(visible && !q.isEmpty()) item->setExpanded(true);
                return visible;
            };
            for(int i = 0; i < tree->topLevelItemCount(); ++i) match(tree->topLevelItem(i));
        });

        addTab(panel, name);
    }
}

void SyntaxDockWidget::buildFullNalSyntaxTree(std::optional<std::size_t> focusNal) {
    if(!syntaxTree) return;
    syntaxTree->clear();
    const auto& nals = m_ctx.nals ? *m_ctx.nals : std::vector<sqa::NalUnit>{};
    const auto& sequences = m_ctx.sequences ? *m_ctx.sequences : std::map<std::size_t, sqa::Sequence>{};
    const auto& parameters = m_ctx.parameters ? *m_ctx.parameters : std::map<std::size_t, sqa::PictureParameters>{};
    const auto& pictures = m_ctx.pictures ? *m_ctx.pictures : std::vector<sqa::PictureIndexEntry>{};
    const auto& patches = m_ctx.patches ? *m_ctx.patches : std::vector<sqa::PatchIndexEntry>{};
    const auto& seis = m_ctx.seis ? *m_ctx.seis : std::map<std::size_t, sqa::SeiReport>{};
    const auto& extensions = m_ctx.extensions ? *m_ctx.extensions : std::map<std::size_t, sqa::SurveillanceExtensionReport>{};

    nalRoots.assign(nals.size(), nullptr);
    if(unitsTotalLabel) unitsTotalLabel->setText(QString("%1 units total").arg(nals.size()));

    for(std::size_t idx = 0; idx < nals.size(); ++idx) {
        const auto& n = nals[idx];
        auto* root = new QTreeWidgetItem(syntaxTree, {
            QString::number(n.offset),
            QString("%1: %2: %3").arg(idx).arg(sqa::nalName(n.type)).arg(n.completeHeader ? sqa::nalName(n.type) : "Truncated"),
            QString::number(n.layer),
            QString::number(n.temporal),
            QString::number(n.size)
        });
        nalRoots[idx] = root;
        root->setData(0, Qt::UserRole, QVariantList{qulonglong(n.offset)});
        root->setExpanded(false);

        for(const auto& issue : n.issues) {
            new QTreeWidgetItem(root, {"", "Issue", "", "", QString::fromStdString(issue)});
        }

        auto* nalHeader = new QTreeWidgetItem(root, {"", "nal_unit_header()", "", "", ""});
        nalHeader->setExpanded(false);
        if(n.completeHeader) {
            const auto addHeaderField = [&](std::size_t address, const QString& name, unsigned value, unsigned bits) {
                auto* field = new QTreeWidgetItem(nalHeader, {QString::number(address), name, "", QString::number(value), QString::number(bits)});
                field->setData(0, Qt::UserRole, QVariantList{qulonglong(address)});
                field->setToolTip(1, "SVAC 2-byte NAL header field. Click to highlight its source byte.");
            };
            addHeaderField(n.offset, "forbidden_zero_bit", n.forbidden, 1);
            addHeaderField(n.offset, "encryption_flag", n.encryption, 2);
            addHeaderField(n.offset, "authentication_flag", n.authentication, 2);
            addHeaderField(n.offset, "authentication_data_flag", n.authenticationData, 1);
            addHeaderField(n.offset, "layer_id", n.layer, 2);
            addHeaderField(n.offset + 1, "temporal_id", n.temporal, 3);
            addHeaderField(n.offset + 1, "nal_unit_type", n.type, 5);
        } else {
            new QTreeWidgetItem(nalHeader, {"", "Header fields unavailable", "", "", "Truncated NAL header"});
        }

        if(const auto it = sequences.find(idx); it != sequences.end()) {
            const auto& s = it->second;
            std::map<QString, QTreeWidgetItem*> groups;
            for(const auto& f : s.syntax.fields) {
                const QString qname = QString::fromStdString(f.name);
                auto res = SyntaxClassifier::classifySps(qname);
                QTreeWidgetItem* parent = root;
                if(!res.groupKey.isEmpty()) {
                    auto git = groups.find(res.groupKey);
                    if(git == groups.end()) {
                        auto* grp = new QTreeWidgetItem(root, {"", res.groupKey, "", "", ""});
                        grp->setExpanded(false);
                        groups[res.groupKey] = grp;
                        parent = grp;
                    } else {
                        parent = git->second;
                    }
                }
                auto* item = new QTreeWidgetItem(parent, {"", res.displayName, "", QString::number(f.value), QString::number(f.bitCount)});
                QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b)); item->setData(0, Qt::UserRole, addresses);
                item->setToolTip(1, "SVAC specification syntax element. Click to highlight original file bytes.");
            }
            for(const auto& issue : s.syntax.issues) new QTreeWidgetItem(root, {"", "Issue", "", "", QString::fromStdString(issue)});
        }

        if(const auto it = parameters.find(idx); it != parameters.end()) {
            const auto& p = it->second;
            std::map<QString, QTreeWidgetItem*> groups;
            for(const auto& f : p.syntax.fields) {
                const QString qname = QString::fromStdString(f.name);
                auto res = SyntaxClassifier::classifyPps(qname);
                QTreeWidgetItem* parent = root;
                if(!res.groupKey.isEmpty()) {
                    auto git = groups.find(res.groupKey);
                    if(git == groups.end()) {
                        auto* grp = new QTreeWidgetItem(root, {"", res.groupKey, "", "", ""});
                        grp->setExpanded(false);
                        groups[res.groupKey] = grp;
                        parent = grp;
                    } else {
                        parent = git->second;
                    }
                }
                auto* item = new QTreeWidgetItem(parent, {"", res.displayName, "", QString::number(f.value), QString::number(f.bitCount)});
                QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b)); item->setData(0, Qt::UserRole, addresses);
            }
            for(const auto& issue : p.syntax.issues) new QTreeWidgetItem(root, {"", "Issue", "", "", QString::fromStdString(issue)});
        }

        for(const auto& entry : pictures) if(entry.headerNal == idx) {
            const auto& p = entry.prefix;
            new QTreeWidgetItem(root, {"", "Picture header", "", "", p.syntax.complete ? "Complete header parsed" : "Incomplete"});
            new QTreeWidgetItem(root, {"", "Active SPS NAL", "", "", entry.sequenceNal ? QString::number(*entry.sequenceNal) : "Unavailable"});
            new QTreeWidgetItem(root, {"", "Active PPS NAL", "", "", entry.parametersNal ? QString::number(*entry.parametersNal) : "Unavailable"});
            if(!p.referencePrefixComplete) {
                new QTreeWidgetItem(root, {"", "Reference lists", "", "", "Unavailable (picture reference prefix incomplete)"});
            } else if(p.codingType == 1) {
                new QTreeWidgetItem(root, {"", "Reference lists", "", "", "None (I picture)"});
            } else {
                const unsigned listCount = p.codingType == 3 ? 2u : 1u;
                for(unsigned list = 0; list < listCount; ++list) {
                    new QTreeWidgetItem(root, {"", QString("List %1").arg(list), "",
                        QString("%1 active / %2 entries").arg(p.activeReferences[list]).arg(p.references[list].size()), ""});
                }
            }
            for(const auto& issue : entry.contextIssues) new QTreeWidgetItem(root, {"", "Context issue", "", "", QString::fromStdString(issue)});

            std::map<QString, QTreeWidgetItem*> groups;
            for(const auto& f : p.syntax.fields) {
                const QString qname = QString::fromStdString(f.name);
                auto res = SyntaxClassifier::classifyPh(qname);
                QTreeWidgetItem* parent = root;
                if(!res.groupKey.isEmpty()) {
                    auto git = groups.find(res.groupKey);
                    if(git == groups.end()) {
                        auto* grp = new QTreeWidgetItem(root, {"", res.groupKey, "", "", ""});
                        grp->setExpanded(false);
                        groups[res.groupKey] = grp;
                        parent = grp;
                    } else {
                        parent = git->second;
                    }
                }
                auto* item = new QTreeWidgetItem(parent, {"", res.displayName, "", QString::number(f.value), QString::number(f.bitCount)});
                QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b)); item->setData(0, Qt::UserRole, addresses);
            }
            for(const auto& issue : p.syntax.issues) new QTreeWidgetItem(root, {"", "Issue", "", "", QString::fromStdString(issue)});
            break;
        }

        for(const auto& entry : patches) if(entry.nal == idx) {
            const auto& p = entry.header;
            const QString groupKey = QString("patch_header(%1)").arg(p.index);
            auto* patchHeader = new QTreeWidgetItem(root, {"", groupKey, "", "", ""});
            patchHeader->setExpanded(false);
            new QTreeWidgetItem(patchHeader, {"", "Picture index", "", "", entry.picture ? QString::number(*entry.picture) : "Unavailable"});
            for(const auto& f : p.syntax.fields) {
                auto* item = new QTreeWidgetItem(patchHeader, {"", QString::fromStdString(f.name), "", QString::number(f.value), QString::number(f.bitCount)});
                QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b)); item->setData(0, Qt::UserRole, addresses);
            }
            if(p.headerComplete) {
                new QTreeWidgetItem(patchHeader, {"", "Effective patch QP", "", "", QString::number(p.qp)});
                auto* item = new QTreeWidgetItem(patchHeader, {"", "Entropy start byte", "", "", QString::number(*p.entropyFileByte)});
                item->setData(0, Qt::UserRole, QVariantList{qulonglong(*p.entropyFileByte)});
            }
            for(const auto& issue : p.syntax.issues) new QTreeWidgetItem(patchHeader, {"", "Issue", "", "", QString::fromStdString(issue)});
            break;
        }

        if(const auto it = seis.find(idx); it != seis.end()) {
            const auto& s = it->second;
            for(const auto& msg : s.messages) {
                auto* msgItem = new QTreeWidgetItem(root, {"", "sei_message()", "", "", ""});
                msgItem->setExpanded(false);
                auto* typeItem = new QTreeWidgetItem(msgItem, {"", "payload_type", "", QString("%1 (%2)").arg(msg.payloadType).arg(QString::fromStdString(msg.payloadName)), ""});
                QVariantList typeAddresses;
                for(const auto& field : msg.payloadTypeFields) for(auto byte : field.fileBytes) typeAddresses.append(qulonglong(byte));
                typeItem->setData(0, Qt::UserRole, typeAddresses);
                auto* sizeItem = new QTreeWidgetItem(msgItem, {"", "payload_size", "", QString::number(msg.payloadSize), ""});
                QVariantList sizeAddresses;
                for(const auto& field : msg.payloadSizeFields) for(auto byte : field.fileBytes) sizeAddresses.append(qulonglong(byte));
                sizeItem->setData(0, Qt::UserRole, sizeAddresses);
                auto* subFunc = new QTreeWidgetItem(msgItem, {"", QString::fromStdString(msg.payloadName) + "()", "", "", ""});
                subFunc->setExpanded(false);
                for(const auto& f : msg.fields) {
                    auto* item = new QTreeWidgetItem(subFunc, {"", QString::fromStdString(f.name), "", QString::number(f.value), QString::number(f.bitCount)});
                    QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b)); item->setData(0, Qt::UserRole, addresses);
                    item->setToolTip(1, "SVAC SEI message syntax element. Click to highlight original file bytes.");
                }
            }
            for(const auto& issue : s.syntax.issues) new QTreeWidgetItem(root, {"", "Issue", "", "", QString::fromStdString(issue)});
        }

        if(const auto it = extensions.find(idx); it != extensions.end()) {
            const auto& ext = it->second;
            auto* subFunc = new QTreeWidgetItem(root, {"", QString::fromStdString(ext.extensionType) + "()", "", "", ""});
            subFunc->setExpanded(false);
            for(const auto& f : ext.syntax.fields) {
                auto* item = new QTreeWidgetItem(subFunc, {"", QString::fromStdString(f.name), "", QString::number(f.value), QString::number(f.bitCount)});
                QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b)); item->setData(0, Qt::UserRole, addresses);
                item->setToolTip(1, "SVAC surveillance extension syntax element. Click to highlight original file bytes.");
            }
            for(const auto& issue : ext.syntax.issues) new QTreeWidgetItem(root, {"", "Issue", "", "", QString::fromStdString(issue)});
        }

        if(n.type == 11) {
            new QTreeWidgetItem(root, {"", "end_of_stream()", "", "", "End of Stream"});
        } else if(n.type == 16) {
            new QTreeWidgetItem(root, {"", "end_of_seq()", "", "", "End of Sequence"});
        }
    }

    const QColor rootBg(160, 160, 160);
    const QColor rootFg(0, 0, 0);
    const QColor childBg(255, 255, 255);
    const QColor childFg(0, 0, 220);

    auto applyChildStyle = [&](auto& self, QTreeWidgetItem* item) -> void {
        const bool isBranch = item->childCount() > 0;
        QFont f = item->font(1);
        f.setBold(isBranch);
        for(int col = 0; col < syntaxTree->columnCount(); ++col) {
            item->setBackground(col, childBg);
            item->setForeground(col, childFg);
            item->setFont(col, f);
        }
        for(int i = 0; i < item->childCount(); ++i) self(self, item->child(i));
    };

    for(int r = 0; r < syntaxTree->topLevelItemCount(); ++r) {
        auto* root = syntaxTree->topLevelItem(r);
        QFont rootFont = root->font(1);
        rootFont.setBold(true);
        for(int col = 0; col < syntaxTree->columnCount(); ++col) {
            root->setBackground(col, rootBg);
            root->setForeground(col, rootFg);
            root->setFont(col, rootFont);
        }
        for(int i = 0; i < root->childCount(); ++i) {
            applyChildStyle(applyChildStyle, root->child(i));
        }
    }

    if(focusNal && *focusNal < nalRoots.size() && nalRoots[*focusNal]) {
        focusNalInSyntaxTree(*focusNal);
    }
}

void SyntaxDockWidget::updateQmTable(int size, int pictureIndex) {
    if(!qmTable) return;
    qmTable->setRowCount(size);
    qmTable->setColumnCount(size);
    const auto& pictures = m_ctx.pictures ? *m_ctx.pictures : std::vector<sqa::PictureIndexEntry>{};
    const auto& parameters = m_ctx.parameters ? *m_ctx.parameters : std::map<std::size_t, sqa::PictureParameters>{};
    const auto& sequences = m_ctx.sequences ? *m_ctx.sequences : std::map<std::size_t, sqa::Sequence>{};

    const std::vector<unsigned>* matrix = nullptr;
    QString statusText = "Unavailable: no selected picture";
    if(pictureIndex >= 0 && std::size_t(pictureIndex) < pictures.size()) {
        const auto& picture = pictures[std::size_t(pictureIndex)];
        if(!picture.parametersNal || !picture.sequenceNal) {
            statusText = "Unavailable: active picture parameters or sequence header are missing";
        } else {
            const auto param = parameters.find(*picture.parametersNal);
            const auto sequence = sequences.find(*picture.sequenceNal);
            if(param == parameters.end() || sequence == sequences.end() || !param->second.syntax.complete || !sequence->second.syntax.complete) {
                statusText = "Unavailable: active quantization parameters did not parse completely";
            } else if(!param->second.weightQuant) {
                statusText = "Weighted quantization is disabled for this picture";
            } else if(param->second.weightDataIndex == 0) {
                const auto index = size == 4 ? 0u : size == 8 ? 1u : 2u;
                if(index < 2 && sequence->second.weightMatrices[index].size() == std::size_t(size * size)) {
                    matrix = &sequence->second.weightMatrices[index];
                    statusText = QString("Active %1x%1 matrix from SPS").arg(size);
                } else statusText = QString("Unavailable: SPS does not provide a parsed %1x%1 matrix").arg(size);
            } else if(param->second.weightDataIndex == 2 || param->second.weightDataIndex == 1) {
                const auto index = size == 4 ? 0u : size == 8 ? 1u : 2u;
                if(index < 2 && param->second.weightMatrices[index].size() == std::size_t(size * size)) {
                    matrix = &param->second.weightMatrices[index];
                    statusText = param->second.weightDataIndex == 1
                        ? QString("Active %1x%1 matrix derived from picture parameters (model %2)").arg(size).arg(param->second.weightModel)
                        : QString("Active %1x%1 matrix signaled in picture parameters").arg(size);
                } else statusText = QString("Unavailable: picture parameters do not provide a %1x%1 matrix").arg(size);
            } else {
                statusText = "Unavailable: reserved picture_weight_quant_data_index";
            }
        }
    }
    if(qmStatusLabel) qmStatusLabel->setText(statusText);
    unsigned minV = 0, maxV = 255;
    if(matrix && !matrix->empty()) {
        const auto [low, high] = std::minmax_element(matrix->begin(), matrix->end());
        minV = *low;
        maxV = *high;
    }
    const double span = (maxV > minV) ? double(maxV - minV) : 1.0;

    for(int r = 0; r < size; ++r) {
        qmTable->setRowHeight(r, 26);
        for(int c = 0; c < size; ++c) {
            if(r == 0) qmTable->setColumnWidth(c, 36);
            const auto index = std::size_t(r * size + c);
            const bool hasVal = matrix && index < matrix->size();
            const unsigned val = hasVal ? matrix->at(index) : 0;
            auto* item = new QTableWidgetItem(hasVal ? QString::number(val) : QStringLiteral("N/A"));
            item->setTextAlignment(Qt::AlignCenter);
            if(hasVal) {
                const double ratio = double(val - minV) / span;
                const QColor bg = QmVisualWidget::weightColor(ratio);
                item->setBackground(bg);
                item->setForeground(bg.lightness() > 140 ? Qt::black : Qt::white);
                item->setToolTip(QString("QM [%1, %2] = %3 (Normalized: %4%)").arg(r).arg(c).arg(val).arg(int(ratio * 100)));
            }
            qmTable->setItem(r, c, item);
        }
    }
    if(qmVisualWidget) {
        qmVisualWidget->setMatrix(matrix ? *matrix : std::vector<unsigned>{}, size);
    }
}

void SyntaxDockWidget::updateRefLists(int picIndex) {
    if(!refList0 || !refList1 || !refDpbText) return;
    refList0->clear();
    refList1->clear();
    refDpbText->clear();
    const auto& pictures = m_ctx.pictures ? *m_ctx.pictures : std::vector<sqa::PictureIndexEntry>{};
    const auto& references = m_ctx.references ? *m_ctx.references : std::vector<sqa::PictureReferences>{};
    const auto& distances = m_ctx.distances ? *m_ctx.distances : std::vector<std::optional<std::int64_t>>{};

    if(pictures.empty()) return;
    const std::size_t pidx = (picIndex >= 0 && std::size_t(picIndex) < pictures.size()) ? std::size_t(picIndex) : 0;

    auto addRefRow = [this](QTreeWidget* tree, int idx, const QString& layerId, const QString& poc, std::optional<bool> isLt) {
        auto* item = new QTreeWidgetItem(tree);
        item->setText(0, QString::number(idx));
        item->setText(1, layerId);
        item->setText(2, poc);
        item->setText(3, isLt ? (*isLt ? "Y" : "N") : "Unavailable");
        for(int c = 4; c < 10; ++c) item->setText(c, "Unavailable");
        for(int c = 0; c < 10; ++c) item->setTextAlignment(c, Qt::AlignCenter);
    };

    QStringList dpbLines;
    int beforeIdx = 0;
    int afterIdx = 0;
    const auto currentDisplayPoc = sqa::displayPocFromMotionDistance(pidx < distances.size() ? distances[pidx] : std::nullopt);

    if(pidx < references.size()) {
        const auto& r = references[pidx];
        for(std::size_t i = 0; i < r.lists[0].size(); ++i) {
            const auto& entry = r.lists[0][i];
            const std::optional<qint64> resolvedPoc = entry.picture && *entry.picture < distances.size()
                ? sqa::displayPocFromMotionDistance(distances[*entry.picture]) : std::nullopt;
            const QString layerId = entry.picture && *entry.picture < pictures.size()
                ? QString::number(pictures[*entry.picture].prefix.layer) : QString("Unavailable");
            const QString pocStr = !resolvedPoc ? QString("Unavailable") : (refHexMode ? QString("0x%1").arg(*resolvedPoc, 0, 16) : QString::number(*resolvedPoc));
            addRefRow(refList0, int(i), layerId, pocStr, entry.library ? std::nullopt : std::optional<bool>(false));
            const std::optional<qint64> referenceDisplayPoc = entry.picture && *entry.picture < distances.size()
                ? sqa::displayPocFromMotionDistance(distances[*entry.picture]) : std::nullopt;
            const auto pocOrder = sqa::comparePicturePoc(currentDisplayPoc, referenceDisplayPoc);
            if(pocOrder == sqa::PicturePocOrder::Unavailable) {
                dpbLines.append(QString("List0[%1] POC order unavailable").arg(i));
            } else if(pocOrder == sqa::PicturePocOrder::Before) {
                dpbLines.append(QString("PocStCurrBefore[%1] = %2").arg(beforeIdx++).arg(pocStr));
            } else {
                dpbLines.append(QString("PocStCurrAfter[%1] = %2").arg(afterIdx++).arg(pocStr));
            }
        }
        for(std::size_t i = 0; i < r.lists[1].size(); ++i) {
            const auto& entry = r.lists[1][i];
            const std::optional<qint64> resolvedPoc = entry.picture && *entry.picture < distances.size()
                ? sqa::displayPocFromMotionDistance(distances[*entry.picture]) : std::nullopt;
            const QString layerId = entry.picture && *entry.picture < pictures.size()
                ? QString::number(pictures[*entry.picture].prefix.layer) : QString("Unavailable");
            const QString pocStr = !resolvedPoc ? QString("Unavailable") : (refHexMode ? QString("0x%1").arg(*resolvedPoc, 0, 16) : QString::number(*resolvedPoc));
            addRefRow(refList1, int(i), layerId, pocStr, entry.library ? std::nullopt : std::optional<bool>(false));
            const std::optional<qint64> referenceDisplayPoc = entry.picture && *entry.picture < distances.size()
                ? sqa::displayPocFromMotionDistance(distances[*entry.picture]) : std::nullopt;
            const auto pocOrder = sqa::comparePicturePoc(currentDisplayPoc, referenceDisplayPoc);
            if(pocOrder == sqa::PicturePocOrder::Unavailable) {
                dpbLines.append(QString("List1[%1] POC order unavailable").arg(i));
            } else if(pocOrder == sqa::PicturePocOrder::After) {
                dpbLines.append(QString("PocStCurrAfter[%1] = %2").arg(afterIdx++).arg(pocStr));
            }
        }
    } else {
        dpbLines.append("Reference list unavailable for this picture");
    }

    if(dpbLines.isEmpty()) {
        dpbLines.append("No active reference pictures in DPB");
    }
    refDpbText->setPlainText(dpbLines.join("\n"));
}

void SyntaxDockWidget::refreshStatsPieChart(std::size_t pidx) {
    if(!statsPieChart || !statsChartCombo) return;
    const auto& pictures = m_ctx.pictures ? *m_ctx.pictures : std::vector<sqa::PictureIndexEntry>{};
    const auto& decodedPictures = m_ctx.decodedPictures ? *m_ctx.decodedPictures : std::vector<DecodedPictureView>{};
    const auto& sequences = m_ctx.sequences ? *m_ctx.sequences : std::map<std::size_t, sqa::Sequence>{};
    const auto& patches = m_ctx.patches ? *m_ctx.patches : std::vector<sqa::PatchIndexEntry>{};
    const std::size_t decodedPictureCount = m_ctx.decodedPictureCount ? *m_ctx.decodedPictureCount : 0;

    if(statsCategoryCombo && statsCategoryCombo->currentText()=="Stream Stats") {
        const auto capture=streamStatsHistogram(decodedPictures,statsChartCombo->currentText(),
            statsPieChart->normalization=="Area normalized",statsPieChart->normalization=="Bits normalized");
        const QString scope=QString("%1 complete pictures, %2 partial captures, %3 unavailable of %4 indexed pictures")
            .arg(capture.completePictures).arg(capture.partialPictures).arg(capture.unavailablePictures).arg(pictures.size());
        std::vector<std::pair<QString,int>> slices;
        for(const auto& [label,count]:capture.histogram)slices.push_back({label,int(std::min<std::uint64_t>(count,std::uint64_t(std::numeric_limits<int>::max())))});
        std::sort(slices.begin(),slices.end(),[](const auto& a,const auto& b){return a.second>b.second;});
        const QString unavailable=capture.bitAttributionSupported?QString("No retained stream statistics: %1").arg(scope)
            :QString("Unavailable: exact compressed-bit ownership for individual PU/TU statistics is not retained");
        statsPieChart->setEmptyMessage(unavailable);
        statsPieChart->setToolTip(capture.bitAttributionSupported?QString("Stream aggregate from %1. Unavailable pictures contribute no fabricated values; partial captures include only retained data. CU-owned input-bit normalization excludes ancestor/unowned syntax.").arg(scope):unavailable);
        statsPieChart->setData(slices);
        return;
    }
    std::optional<QRect> patchRegion;
    QString scopeLabel="picture";
    if(statsCategoryCombo && statsCategoryCombo->currentText()=="Patch Stats") {
        try {
            if(!statsPatchCombo || statsPatchCombo->currentIndex()<0 || pidx>=pictures.size())
                throw std::runtime_error("No selected Patch");
            const auto& picture=pictures[pidx];
            if(!picture.sequenceNal || !sequences.contains(*picture.sequenceNal))throw std::runtime_error("Patch layout unavailable");
            const auto patchIndex=statsPatchCombo->currentData().toUInt();
            const auto count=std::count_if(patches.begin(),patches.end(),[&](const auto& patch){return patch.picture==pidx;});
            patchRegion=patchStatisticsRegion(sequences.at(*picture.sequenceNal),picture.prefix,patchIndex,std::size_t(count));
            if(pidx<decodedPictures.size())for(const auto& block:decodedPictures[pidx].blocks)(void)statsOwnerInRegion(block.geometry,patchRegion);
            scopeLabel=QString("Patch %1, rectangle (%2,%3) %4x%5").arg(patchIndex).arg(patchRegion->x()).arg(patchRegion->y()).arg(patchRegion->width()).arg(patchRegion->height());
        }catch(const std::exception& error) {
            const QString reason=QString("Unavailable: %1").arg(QString::fromUtf8(error.what()));
            statsPieChart->setToolTip(reason);statsPieChart->setEmptyMessage(reason);statsPieChart->setData({});return;
        }
    }
    const bool bitsNormalized = statsPieChart->normalization == "Bits normalized";
    if(bitsNormalized) {
        if(pidx >= decodedPictureCount || (pidx < decodedPictures.size() && decodedPictures[pidx].reconstruction.isNull())) {
            if(m_ctx.ensureDecoded) m_ctx.ensureDecoded(pidx);
        }
        if(pidx >= decodedPictures.size()) {
            statsPieChart->setEmptyMessage("Unavailable: picture capture has not been decoded");
            statsPieChart->setData({});
            return;
        }
        const auto& picture = decodedPictures[pidx];
        const QString category = statsChartCombo->currentText();
        std::map<QString, std::uint64_t> bitCounts;
        QString unsupportedReason;
        auto categoryForBlock = [&](const DecodedBlockView& block) -> QString {
            if(category == "CU sizes") {
                const int w=block.geometry.width(),h=block.geometry.height();
                return w==h?QString("%1x%1").arg(w):QString("%1x%2").arg(w).arg(h);
            }
            if(category == "Pred mode") {
                const auto cat = predictionModeCategory(block);
                return cat == "Unavailable" ? QString{} : cat;
            }
            if(category == "Partition types") {
                const auto type=predictionPartitionType(block);
                return type == "Unavailable" ? QString{} : type;
            }
            if(category == "Intra chroma modes") {
                if(!isIntraPredictionBlock(block)) return {};
                if(!block.chromaModeLabel.isEmpty()) {
                    QString label=block.chromaModeLabel;
                    if(label.contains("(DM)"))label="DM";
                    return label;
                }
                if(!block.predictionBlocks.empty() && block.predictionBlocks[0].resolvedMode)return "DM";
            }
            return {};
        };
        const bool supportsCuOwnedBits = category=="CU sizes" || category=="Pred mode" ||
                                         category=="Partition types" || category=="Intra chroma modes";
        if(!supportsCuOwnedBits) {
            unsupportedReason=category=="PU sizes" || category=="Intra luma modes" || category.startsWith("TU depth")
                ? "Unavailable: current core capture does not assign compressed bits to individual PU/TU statistics"
                : "Unavailable: compressed-bit attribution is not implemented for this statistic";
        } else {
            for(const auto& block : picture.blocks) {
                if(!statsOwnerInRegion(block.geometry,patchRegion))continue;
                const QString label=categoryForBlock(block);
                if(label.isEmpty())continue;
                const auto attribution=capturedEntropyInputBitsForCu(picture,block.geometry);
                if(attribution && attribution->bits)bitCounts[label]+=attribution->bits;
            }
            if(bitCounts.empty())
                unsupportedReason="Unavailable: no consumed entropy input bits are retained for these statistic owners";
        }
        if(!unsupportedReason.isEmpty()) {
            statsPieChart->setEmptyMessage(unsupportedReason);
            statsPieChart->setToolTip(unsupportedReason);
            statsPieChart->setData({});
        } else {
            std::vector<std::pair<QString,int>> slices;
            for(const auto& [label,bits]:bitCounts)
                slices.push_back({label,int(std::min<std::uint64_t>(bits,std::uint64_t(std::numeric_limits<int>::max())))});
            statsPieChart->setEmptyMessage("No owner-associated input bits in this capture");
            statsPieChart->setToolTip(QString("Bits normalized: actual arithmetic-reader input-bit advances grouped by exact CU owner geometry. Scope: %1 (%2). Ancestor split bits and unowned syntax bits are excluded.").arg(scopeLabel).arg(picture.complete ? "complete decoded capture" : "partial capture"));
            statsPieChart->setData(slices);
        }
        return;
    }
    statsPieChart->setEmptyMessage("No statistics available");
    statsPieChart->setToolTip({});
    if(pidx >= decodedPictureCount || (pidx < decodedPictures.size() && decodedPictures[pidx].reconstruction.isNull())) {
        if(m_ctx.ensureDecoded) m_ctx.ensureDecoded(pidx);
    }
    const QString category = statsChartCombo->currentText();
    std::vector<std::pair<QString, int>> slices;

    if(pidx < decodedPictures.size()) {
        const auto& pv = decodedPictures[pidx];
        const bool areaNorm = (statsPieChart && statsPieChart->normalization == "Area normalized");
        for(const auto& [label,count]:statsHistogram(pv,category,areaNorm,patchRegion))
            slices.push_back({label,int(std::min<std::uint64_t>(count,std::uint64_t(std::numeric_limits<int>::max())))});
        std::sort(slices.begin(),slices.end(),[](const auto& a,const auto& b){return a.second>b.second;});
        const QString scope=scopeLabel+(pv.complete?" (complete decoded capture)":" (partial core capture)");
        statsPieChart->setToolTip(QString("%1 normalized %2 statistics from %3. Unavailable buckets represent missing retained source data.")
            .arg(pv.complete?(patchRegion?"Selected Patch":"Full picture"):"Captured sample")
            .arg(areaNorm?"area":"raw-count")
            .arg(scope));
        statsPieChart->setEmptyMessage(pv.complete
            ? QString("No statistics available for %1").arg(category)
            : QString("No retained %1 statistics in partial picture capture").arg(category));
    } else {
        statsPieChart->setToolTip("Statistics unavailable: the picture has not been decoded");
        statsPieChart->setEmptyMessage("Unavailable: picture capture has not been decoded");
    }
    statsPieChart->setData(slices);
}

void SyntaxDockWidget::updateStatsTab(int picIndex) {
    if(!statsTextEdit || !statsPieChart) return;
    const auto& pictures = m_ctx.pictures ? *m_ctx.pictures : std::vector<sqa::PictureIndexEntry>{};
    const auto& decodedPictures = m_ctx.decodedPictures ? *m_ctx.decodedPictures : std::vector<DecodedPictureView>{};
    const auto& sequences = m_ctx.sequences ? *m_ctx.sequences : std::map<std::size_t, sqa::Sequence>{};
    const auto& patches = m_ctx.patches ? *m_ctx.patches : std::vector<sqa::PatchIndexEntry>{};
    const auto& nals = m_ctx.nals ? *m_ctx.nals : std::vector<sqa::NalUnit>{};
    const std::size_t decodedPictureCount = m_ctx.decodedPictureCount ? *m_ctx.decodedPictureCount : 0;

    if(pictures.empty()) return;
    const std::size_t pidx = (picIndex >= 0 && std::size_t(picIndex) < pictures.size()) ? std::size_t(picIndex) : 0;
    if(pidx >= decodedPictureCount || (pidx < decodedPictures.size() && decodedPictures[pidx].reconstruction.isNull())) {
        if(m_ctx.ensureDecoded) m_ctx.ensureDecoded(pidx);
    }
    const auto& pic = pictures[pidx];
    const QString category = statsCategoryCombo ? statsCategoryCombo->currentText() : "Picture Stats";
    if(statsPatchCombo) {
        const auto previous = statsPatchCombo->currentData();
        const QSignalBlocker blocker(statsPatchCombo);
        statsPatchCombo->clear();
        for(const auto& patch : patches) if(patch.picture == pidx)
            statsPatchCombo->addItem(QString("Patch %1").arg(patch.header.index), patch.header.index);
        const int previousIndex = statsPatchCombo->findData(previous);
        if(previousIndex >= 0) statsPatchCombo->setCurrentIndex(previousIndex);
        statsPatchCombo->setVisible(category == "Patch Stats");
    }

    QString profileStr = "Unavailable";
    QString levelStr = "Unavailable";
    QString chromaStr = "Unavailable";
    if(pic.sequenceNal && sequences.contains(*pic.sequenceNal)) {
        const auto& seq = sequences.at(*pic.sequenceNal);
        switch(seq.profile) {
            case 0x30: profileStr = QString("Main (%1-bit)").arg(seq.bitDepth); break;
            case 0x40: profileStr = QString("Main10 (%1-bit)").arg(seq.bitDepth); break;
            case 0x42: profileStr = QString("Enhanced (%1-bit)").arg(seq.bitDepth); break;
            default: profileStr = QString("Profile 0x%1").arg(seq.profile, 0, 16); break;
        }
        levelStr = QString::number(seq.level);
        chromaStr = QString("chroma_format=%1").arg(seq.chromaFormat);
    }

    if(category == "Stream Stats") {
        quint64 streamTotalBytes = 0;
        for(const auto& nal : nals) streamTotalBytes += nal.size;
        quint64 streamTotalBits = streamTotalBytes * 8;
        int totalPicturesCount = int(pictures.size());
        int decodedCount = int(decodedPictureCount);
        double avgBitsPerPic = totalPicturesCount > 0 ? double(streamTotalBits) / totalPicturesCount : 0.0;
        QString streamStats = QString(
            "Profile: %1\n"
            "Compatible profiles: Unavailable (not retained)\n"
            "Tier: Unavailable (not retained)\n"
            "Level: %2\n"
            "Total pictures: %3\n"
            "Sequential decode progress: %4 pictures\n"
            "Indexed NAL bits (start codes excluded): %5\n"
            "Indexed NAL bytes (start codes excluded): %6\n"
            "Average picture size: %7 bits (%8 bytes)\n"
            "Frame-rate: 25.0 fps (default)\n"
            "Bitrate: %9 kbps\n"
            "Chroma: %10\n"
            "Bit depth: %11\n"
            "Picture structure: Progressive\n"
            "Resolution: %12x%13"
        ).arg(profileStr)
         .arg(levelStr)
         .arg(totalPicturesCount)
         .arg(decodedCount)
         .arg(streamTotalBits)
         .arg(streamTotalBytes)
         .arg(QString::number(avgBitsPerPic, 'f', 1))
         .arg(QString::number(avgBitsPerPic / 8.0, 'f', 1))
         .arg(QString::number((avgBitsPerPic * 25.0) / 1000.0, 'f', 2))
         .arg(chromaStr)
         .arg(pic.sequenceNal && sequences.contains(*pic.sequenceNal) ? QString::number(sequences.at(*pic.sequenceNal).bitDepth) : "Unavailable")
         .arg(pic.prefix.width)
         .arg(pic.prefix.height);

        statsTextEdit->setPlainText(streamStats);
        refreshStatsPieChart(pidx);
        return;
    }

    if(category == "Patch Stats") {
        try {
            if(!statsPatchCombo || statsPatchCombo->currentIndex() < 0 || pidx >= pictures.size())
                throw std::runtime_error("No selected Patch");
            const auto patchIndex = statsPatchCombo->currentData().toUInt();
            const auto count = std::count_if(patches.begin(), patches.end(), [&](const auto& patch){ return patch.picture == pidx; });
            if(!pic.sequenceNal || !sequences.contains(*pic.sequenceNal))
                throw std::runtime_error("Patch layout unavailable");
            const auto region = patchStatisticsRegion(sequences.at(*pic.sequenceNal), pic.prefix, patchIndex, std::size_t(count));
            const auto patchIt = std::find_if(patches.begin(), patches.end(), [&](const auto& patch){
                return patch.picture == pidx && patch.header.index == patchIndex;
            });
            if(patchIt == patches.end()) throw std::runtime_error("Selected patch header was not parsed");
            const auto& phdr = patchIt->header;
            const QString entropyByte = phdr.entropyFileByte ? QString::number(*phdr.entropyFileByte) : QString("Unavailable");
            const QString patchStats = QString(
                "Patch index: %1\n"
                "Patch geometry: (%2, %3) %4x%5\n"
                "Effective patch QP: %6\n"
                "Entropy start file byte: %7\n"
                "Profile: %8\n"
                "Level: %9\n"
                "Chroma: %10\n"
                "Bit depth: %11\n"
                "Header status: %12"
            ).arg(patchIndex)
             .arg(region.x()).arg(region.y()).arg(region.width()).arg(region.height())
             .arg(phdr.qp)
             .arg(entropyByte)
             .arg(profileStr)
             .arg(levelStr)
             .arg(chromaStr)
             .arg(pic.sequenceNal && sequences.contains(*pic.sequenceNal) ? QString::number(sequences.at(*pic.sequenceNal).bitDepth) : "Unavailable")
             .arg(phdr.headerComplete ? "Complete" : "Incomplete");
            statsTextEdit->setPlainText(patchStats);
        } catch(const std::exception& error) {
            statsTextEdit->setPlainText(QString("Patch statistics unavailable: %1").arg(QString::fromUtf8(error.what())));
        }
        refreshStatsPieChart(pidx);
        return;
    }

    const auto& f = pic.prefix;
    QString picType = "Unknown";
    switch(f.codingType) {
        case 1: picType = "I"; break;
        case 2: picType = "P"; break;
        case 3: picType = "B"; break;
        default: break;
    }

    quint64 picBits = 0;
    for(const auto& p : patches) {
        if(p.picture == pidx && p.nal < nals.size()) {
            picBits += nals[p.nal].size * 8;
        }
    }
    if(pic.headerNal < nals.size()) {
        picBits += nals[pic.headerNal].size * 8;
    }

    const auto displayPoc = sqa::displayPocFromMotionDistance(pidx < m_ctx.distances->size() ? (*m_ctx.distances)[pidx] : std::nullopt);
    const QString pocText = displayPoc ? QString::number(*displayPoc) : "Unavailable";

    QString stats = QString(
        "Picture index: %1\n"
        "Profile: %2\n"
        "Compatible profiles: Unavailable (not retained)\n"
        "Tier: Unavailable (not retained)\n"
        "Level: %3\n"
        "Resolution: %4x%5\n"
        "Picture type: %6\n"
        "Display order (POC): %7\n"
        "Decode order (DOI): %8\n"
        "Temporal layer (TId): %9\n"
        "Chroma: %10\n"
        "Bit depth: %11\n"
        "Picture size: %12 bits (%13 bytes)\n"
        "Header status: %14"
    ).arg(pidx)
     .arg(profileStr)
     .arg(levelStr)
     .arg(f.width)
     .arg(f.height)
     .arg(picType)
     .arg(pocText)
     .arg(f.doi)
     .arg(f.layer)
     .arg(chromaStr)
     .arg(pic.sequenceNal && sequences.contains(*pic.sequenceNal) ? QString::number(sequences.at(*pic.sequenceNal).bitDepth) : "Unavailable")
     .arg(picBits)
     .arg(picBits / 8)
     .arg(f.syntax.complete ? "Complete" : "Incomplete");

    statsTextEdit->setPlainText(stats);
    refreshStatsPieChart(pidx);
}

void SyntaxDockWidget::updateHrdTab(int picIndex) {
    if(!hrdTree) return;
    hrdTree->clear();
    const auto& pictures = m_ctx.pictures ? *m_ctx.pictures : std::vector<sqa::PictureIndexEntry>{};
    const auto& sequences = m_ctx.sequences ? *m_ctx.sequences : std::map<std::size_t, sqa::Sequence>{};

    if(pictures.empty()) return;
    if(picIndex < 0 || std::size_t(picIndex) >= pictures.size()) return;
    const auto& picture = pictures[std::size_t(picIndex)];
    auto addField = [&](const sqa::SyntaxField& field){
        auto* item = new QTreeWidgetItem(hrdTree, {QString::fromStdString(field.name), QString::number(field.value)});
        QVariantList addresses; QStringList addressText;
        for(const auto byte : field.fileBytes) { addresses.append(qulonglong(byte)); addressText.append(QString::number(qulonglong(byte))); }
        item->setData(0, Qt::UserRole, addresses);
        item->setData(1, Qt::UserRole, QVariant::fromValue<qulonglong>(qulonglong(field.value)));
        const QString provenance = addressText.isEmpty() ? "No byte provenance retained" : QString("file byte(s): %1").arg(addressText.join(", "));
        item->setToolTip(0, QString("Parsed bitstream syntax; %1; payload bit %2, width %3")
            .arg(provenance).arg(qulonglong(field.payloadBit)).arg(qulonglong(field.bitCount)));
    };
    auto addFields = [&](const sqa::SyntaxReport& syntax, const QStringList& names){
        for(const auto& name : names){
            bool found = false;
            for(const auto& field : syntax.fields) if(name == QString::fromStdString(field.name)){ addField(field); found = true; }
            if(!found) new QTreeWidgetItem(hrdTree, {name, "Unavailable (not present in parsed header)"});
        }
    };
    if(picture.sequenceNal && sequences.contains(*picture.sequenceNal))
        addFields(sequences.at(*picture.sequenceNal).syntax, {"bbv_buffer_size"});
    else new QTreeWidgetItem(hrdTree, {"bbv_buffer_size", "Unavailable (active SPS is not parsed)"});
    addFields(picture.prefix.syntax, {"bbv_delay", "time_code_flag", "time_code", "bbv_check_times"});
    std::int64_t bufferSizeBits = 0;
    if(picture.sequenceNal && sequences.contains(*picture.sequenceNal)) {
        for(const auto& field : sequences.at(*picture.sequenceNal).syntax.fields) {
            if(field.name == "bbv_buffer_size") { bufferSizeBits = field.value * 128 * 8; break; }
        }
    }
    std::int64_t delayTicks = 0;
    for(const auto& field : picture.prefix.syntax.fields) {
        if(field.name == "bbv_delay") { delayTicks = field.value; break; }
    }

    // Build frameBytes, codingTypes, displayOrders for all pictures
    std::vector<std::int64_t> frameBytes(pictures.size(), 0);
    std::vector<int> codingTypes(pictures.size(), 1);
    std::vector<int> displayOrders(pictures.size(), 0);
    const auto& nals = m_ctx.nals ? *m_ctx.nals : std::vector<sqa::NalUnit>{};
    const auto& distances = m_ctx.distances ? *m_ctx.distances : std::vector<std::optional<std::int64_t>>{};

    for(std::size_t i = 0; i < pictures.size(); ++i) {
        codingTypes[i] = pictures[i].prefix.codingType;
        const auto dispPoc = sqa::displayPocFromMotionDistance(i < distances.size() ? distances[i] : std::nullopt);
        displayOrders[i] = dispPoc ? int(*dispPoc) : int(i);

        if(pictures[i].headerNal < nals.size()) {
            const auto startOffset = nals[pictures[i].headerNal].offset;
            const auto endOffset = (i + 1 < pictures.size() && pictures[i + 1].headerNal < nals.size())
                                       ? nals[pictures[i + 1].headerNal].offset
                                       : (nals.empty() ? 0 : nals.back().offset + nals.back().size);
            frameBytes[i] = std::max<std::int64_t>(0, std::int64_t(endOffset - startOffset));
        }
    }

    const auto timeline = sqa::HrdCalculator::computeTimeline(frameBytes, codingTypes, displayOrders, 25.0, bufferSizeBits, delayTicks);

    auto addDerivedField = [&](const QString& name, const QString& valStr, quint64 numVal) {
        auto* item = new QTreeWidgetItem(hrdTree, {name, valStr});
        item->setData(1, Qt::UserRole, QVariant::fromValue<qulonglong>(numVal));
        item->setToolTip(0, QString("HRD Leaky Bucket Derived: %1").arg(valStr));
    };

    if(std::size_t(picIndex) < timeline.size()) {
        const auto& t = timeline[std::size_t(picIndex)];
        addDerivedField("initial arrival time", QString("%1 s (%2 ticks)").arg(QString::number(t.initialArrivalTime, 'f', 4)).arg(quint64(t.initialArrivalTime * 90000)), quint64(t.initialArrivalTime * 90000));
        addDerivedField("final arrival time", QString("%1 s (%2 ticks)").arg(QString::number(t.finalArrivalTime, 'f', 4)).arg(quint64(t.finalArrivalTime * 90000)), quint64(t.finalArrivalTime * 90000));
        addDerivedField("nominal removal time", QString("%1 s (%2 ticks)").arg(QString::number(t.nominalRemovalTime, 'f', 4)).arg(quint64(t.nominalRemovalTime * 90000)), quint64(t.nominalRemovalTime * 90000));
        addDerivedField("removal time", QString("%1 s (%2 ticks)").arg(QString::number(t.removalTime, 'f', 4)).arg(quint64(t.removalTime * 90000)), quint64(t.removalTime * 90000));
        addDerivedField("DPB output time", QString("%1 s (%2 ticks)").arg(QString::number(t.dpbOutputTime, 'f', 4)).arg(quint64(t.dpbOutputTime * 90000)), quint64(t.dpbOutputTime * 90000));
        const QString statusStr = t.overflow ? "Overflow [Risk]" : (t.underflow ? "Underflow [Risk]" : "Normal [Safe]");
        addDerivedField("buffer fullness", QString("%1 bits (%2%) — %3").arg(t.bufferFullnessBits).arg(QString::number(t.fullnessPercentage, 'f', 1)).arg(statusStr), quint64(t.bufferFullnessBits));
    }

    if(hrdBufferWidget) {
        hrdBufferWidget->setTimeline(timeline, bufferSizeBits, picIndex);
    }
}

void SyntaxDockWidget::updateDedicatedSyntaxTabs(int picIndex, const std::optional<QRect>& selectedBlock) {
    const auto& pictures = m_ctx.pictures ? *m_ctx.pictures : std::vector<sqa::PictureIndexEntry>{};
    const auto& sequences = m_ctx.sequences ? *m_ctx.sequences : std::map<std::size_t, sqa::Sequence>{};
    const auto& parameters = m_ctx.parameters ? *m_ctx.parameters : std::map<std::size_t, sqa::PictureParameters>{};
    const auto& patches = m_ctx.patches ? *m_ctx.patches : std::vector<sqa::PatchIndexEntry>{};
    const auto& seis = m_ctx.seis ? *m_ctx.seis : std::map<std::size_t, sqa::SeiReport>{};
    const auto& decodedPictures = m_ctx.decodedPictures ? *m_ctx.decodedPictures : std::vector<DecodedPictureView>{};

    if(pictures.empty()) return;
    const std::size_t pidx = (picIndex >= 0 && std::size_t(picIndex) < pictures.size()) ? std::size_t(picIndex) : 0;
    m_currentPicIndex = int(pidx);
    const auto& picture = pictures[pidx];

    if(spsTree && picture.sequenceNal && sequences.contains(*picture.sequenceNal)) {
        spsTree->clear();
        const auto& s = sequences.at(*picture.sequenceNal);
        std::map<QString, QTreeWidgetItem*> groups;
        for(const auto& f : s.syntax.fields) {
            const QString qname = QString::fromStdString(f.name);
            auto res = SyntaxClassifier::classifySps(qname);
            QTreeWidgetItem* parent = nullptr;
            if(!res.groupKey.isEmpty()) {
                auto it = groups.find(res.groupKey);
                if(it == groups.end()) {
                    auto* grp = new QTreeWidgetItem(spsTree, {res.groupKey, ""});
                    grp->setExpanded(false);
                    groups[res.groupKey] = grp;
                    parent = grp;
                } else {
                    parent = it->second;
                }
            }
            auto* item = parent ? new QTreeWidgetItem(parent, {res.displayName, QString::number(f.value)})
                                : new QTreeWidgetItem(spsTree, {res.displayName, QString::number(f.value)});
            QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b));
            item->setData(0, Qt::UserRole, addresses);
        }
        applyBoldBranches(spsTree, 0);
    }

    if(ppsTree && picture.parametersNal && parameters.contains(*picture.parametersNal)) {
        ppsTree->clear();
        const auto& p = parameters.at(*picture.parametersNal);
        std::map<QString, QTreeWidgetItem*> groups;
        for(const auto& f : p.syntax.fields) {
            const QString qname = QString::fromStdString(f.name);
            auto res = SyntaxClassifier::classifyPps(qname);
            QTreeWidgetItem* parent = nullptr;
            if(!res.groupKey.isEmpty()) {
                auto it = groups.find(res.groupKey);
                if(it == groups.end()) {
                    auto* grp = new QTreeWidgetItem(ppsTree, {res.groupKey, ""});
                    grp->setExpanded(false);
                    groups[res.groupKey] = grp;
                    parent = grp;
                } else {
                    parent = it->second;
                }
            }
            auto* item = parent ? new QTreeWidgetItem(parent, {res.displayName, QString::number(f.value)})
                                : new QTreeWidgetItem(ppsTree, {res.displayName, QString::number(f.value)});
            QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b));
            item->setData(0, Qt::UserRole, addresses);
        }
        applyBoldBranches(ppsTree, 0);
    }

    if(phTree) {
        phTree->clear();
        const auto& p = picture.prefix;
        std::map<QString, QTreeWidgetItem*> groups;
        for(const auto& f : p.syntax.fields) {
            const QString qname = QString::fromStdString(f.name);
            auto res = SyntaxClassifier::classifyPh(qname);
            QTreeWidgetItem* parent = nullptr;
            if(!res.groupKey.isEmpty()) {
                auto it = groups.find(res.groupKey);
                if(it == groups.end()) {
                    auto* grp = new QTreeWidgetItem(phTree, {res.groupKey, ""});
                    grp->setExpanded(false);
                    groups[res.groupKey] = grp;
                    parent = grp;
                } else {
                    parent = it->second;
                }
            }
            auto* item = parent ? new QTreeWidgetItem(parent, {res.displayName, QString::number(f.value)})
                                : new QTreeWidgetItem(phTree, {res.displayName, QString::number(f.value)});
            QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b));
            item->setData(0, Qt::UserRole, addresses);
        }
        applyBoldBranches(phTree, 0);
    }

    if(patchTree) {
        patchTree->clear();
        for(const auto& entry : patches) {
            if(entry.picture != pidx) continue;
            const auto& phdr = entry.header;
            const QString groupKey = QString("patch_header(%1)").arg(phdr.index);
            auto* patchHeader = new QTreeWidgetItem(patchTree, {groupKey, ""});
            patchHeader->setExpanded(true);
            if(!phdr.headerComplete) {
                const QString issue = phdr.syntax.issues.empty() ? QString("Patch header is incomplete") :
                    QString::fromStdString(phdr.syntax.issues.back());
                new QTreeWidgetItem(patchHeader, {"patch_header_status", QString("Incomplete: %1").arg(issue)});
            }

            const sqa::PictureParameters* activePps = nullptr;
            if(picture.parametersNal && parameters.contains(*picture.parametersNal))
                activePps = &parameters.at(*picture.parametersNal);
            const bool activeFixedPictureQp = activePps && activePps->syntax.complete && activePps->fixedQp;

            for(const auto& f : phdr.syntax.fields) {
                const QString qname = QString::fromStdString(f.name);
                if(activeFixedPictureQp && qname == "patch_fixed_picture_qp") continue;
                auto* item = new QTreeWidgetItem(patchHeader, {qname, QString::number(f.value)});
                QVariantList addresses; for(auto b : f.fileBytes) addresses.append(qulonglong(b));
                item->setData(0, Qt::UserRole, addresses);
            }

            if(phdr.headerComplete) {
                new QTreeWidgetItem(patchHeader, {"effective_patch_qp", QString::number(phdr.qp)});
                if(phdr.entropyFileByte) {
                    auto* item = new QTreeWidgetItem(patchHeader, {"entropy_start_file_byte", QString::number(*phdr.entropyFileByte)});
                    item->setData(0, Qt::UserRole, QVariantList{qulonglong(*phdr.entropyFileByte)});
                } else {
                    new QTreeWidgetItem(patchHeader, {"entropy_start_file_byte", "Unavailable (no entropy byte retained)"});
                }
            } else {
                new QTreeWidgetItem(patchHeader, {"effective_patch_qp", "Unavailable (incomplete patch header)"});
                new QTreeWidgetItem(patchHeader, {"entropy_start_file_byte", "Unavailable (incomplete patch header)"});
            }

            for(const auto& issue : phdr.syntax.issues) {
                new QTreeWidgetItem(patchHeader, {"issue", QString::fromStdString(issue)});
            }
        }
        applyBoldBranches(patchTree, 0);
    }

    if(seiTreeUpper && seiTreeLower) {
        seiTreeUpper->clear();
        seiTreeLower->clear();
        for(const auto& [idx, s] : seis) {
            for(std::size_t mi = 0; mi < s.messages.size(); ++mi) {
                const auto& msg = s.messages[mi];
                auto* uitem = new QTreeWidgetItem(seiTreeUpper, {
                    "Prefix",
                    QString::fromStdString(msg.payloadName),
                    QString::number(msg.payloadSize)
                });
                uitem->setData(0, Qt::UserRole, QPoint(int(idx), int(mi)));
            }
        }
        applyBoldBranches(seiTreeUpper);
        if(seiTreeUpper->topLevelItemCount() > 0) {
            seiTreeUpper->setCurrentItem(seiTreeUpper->topLevelItem(0));
        }
    }

    if(pidx < decodedPictures.size()) {
        updateCuTree(decodedPictures[pidx], selectedBlock);
        updateTuTree(decodedPictures[pidx], selectedBlock);
    }

    if(qmCombo) {
        const QString text = qmCombo->currentText();
        const int size = text == "8x8" ? 8 : text == "16x16" ? 16 : text == "32x32" ? 32 : 4;
        updateQmTable(size, int(pidx));
    }

    updateRefLists(int(pidx));
    updateStatsTab(int(pidx));
    updateHrdTab(int(pidx));
}

    void SyntaxDockWidget::updateCuTree(const DecodedPictureView& picView, const std::optional<QRect>& selectedBlock) {
        if(!cuTreeUpper) return;
        if(lastCuPic == &picView && lastCuBlock == selectedBlock) return;
        lastCuPic = &picView;
        lastCuBlock = selectedBlock;
        QSignalBlocker blocker(cuTreeUpper);
        cuTreeUpper->setUpdatesEnabled(false);
        cuTreeUpper->clear();
        if(!selectedBlock) {
            lastCuPic = nullptr;
            lastCuBlock = std::nullopt;
            if(cuDetailEdit) {
                cuDetailEdit->setHtml("<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#888888;padding:8px;'>Select a CU in canvas to inspect syntax</div>");
            }
            cuTreeUpper->setUpdatesEnabled(true);
            return;
        }
        if(cuDetailEdit) {
            cuDetailEdit->setHtml("<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#333333;padding:4px;'>Select a syntax element first</div>");
        }

        const auto cuIt = std::find_if(picView.blocks.begin(), picView.blocks.end(), [&](const auto& b){
            return b.geometry == *selectedBlock;
        });
        const bool hasExactCoreCu = cuIt != picView.blocks.end();
        const int bx = selectedBlock->x();
        const int by = selectedBlock->y();
        const int bw = selectedBlock->width();
        const int bh = selectedBlock->height();
        const QRect cuRect(bx, by, bw, bh);

        const auto interIt = std::find_if(picView.interLeaves.begin(), picView.interLeaves.end(), [&](const auto& il){
            return hasExactCoreCu && il.geometry.x == unsigned(bx) && il.geometry.y == unsigned(by) &&
                   il.geometry.width == unsigned(bw) && il.geometry.height == unsigned(bh);
        });
        const auto cuBitInfo = capturedUnitBitstreamInfoForRegion(picView, cuRect);
        std::vector<const sqa::EntropySymbol*> cuSymbols;
        for(const auto& sym : picView.symbols) {
            if(!sym.owner) continue;
            const auto& o = *sym.owner;
            if(int(o.x) >= cuRect.x() && int(o.y) >= cuRect.y() &&
               int(o.x + o.width) <= cuRect.right() + 1 && int(o.y + o.height) <= cuRect.bottom() + 1) {
                cuSymbols.push_back(&sym);
            }
        }

        cuTreeUpper->setRootIsDecorated(false);
        cuTreeUpper->setIndentation(0);
        auto* root = new QTreeWidgetItem(cuTreeUpper);
        if(cuBitInfo.hasSymbols) {
            root->setText(0, QString("0x%1:%2")
                                 .arg(QString::number(cuBitInfo.startFileByte, 16).toUpper())
                                 .arg(cuBitInfo.startBit));
            root->setText(5, QString::number(cuBitInfo.totalBits));
            root->setText(6, "100.00%");
        } else {
            root->setText(0, "-");
            root->setText(5, "0");
            root->setText(6, "0.00%");
        }
        root->setText(1, "");
        root->setText(2, "");
        root->setText(3, QString("⌄ %1(%2, %3, %4, %5)")
                             .arg(hasExactCoreCu ? "coding_unit" : "selected coding node")
                             .arg(bx).arg(by).arg(bw).arg(bh));
        root->setText(4, "Core data");
        root->setData(3, Qt::UserRole, QString("%1(%2, %3, %4, %5)")
                                          .arg(hasExactCoreCu ? "coding_unit" : "selected coding node")
                                          .arg(bx).arg(by).arg(bw).arg(bh));
        root->setData(3, Qt::UserRole + 1, 0);
        root->setData(3, Qt::UserRole + 2, true);

        auto populateSymbolMetrics = [&](QTreeWidgetItem* item, const QString& seName, const QString& source) {
            if(!cuBitInfo.hasSymbols || cuSymbols.empty()) {
                item->setText(0, "-");
                item->setText(5, "0");
                item->setText(6, "0.00%");
                return;
            }
            std::vector<const sqa::EntropySymbol*> matched;
            const QString lower = seName.toLower();
            for(const auto* sym : cuSymbols) {
                const QString sName = QString::fromStdString(sym->name).toLower();
                if(lower == sName ||
                   (lower.contains("skip") && sName.contains("skip")) ||
                   (lower.contains("ctp_zero") && sName.contains("ctp_zero")) ||
                   (lower.contains("cbf_y") && (sName.contains("ctp_y") || sName.contains("cbf_y"))) ||
                   (lower.contains("cbf_u") && (sName.contains("ctp_u") || sName.contains("cbf_u"))) ||
                   (lower.contains("cbf_v") && (sName.contains("ctp_v") || sName.contains("cbf_v"))) ||
                   (lower.contains("intra") && (sName.contains("intra") || sName.contains("pred_mode"))) ||
                   (lower.contains("mvd_x") && sName.contains("mvd_x")) ||
                   (lower.contains("mvd_y") && sName.contains("mvd_y")) ||
                   (lower.contains("pbt") && sName.contains("pbt")) ||
                   (lower.contains("sbt") && sName.contains("sbt")) ||
                   (lower.contains("affine") && sName.contains("affine"))) {
                    matched.push_back(sym);
                }
            }
            if(!matched.empty()) {
                const auto* first = matched.front();
                const auto* last = matched.back();
                item->setText(0, QString("0x%1:%2").arg(QString::number(first->fileByteBefore, 16).toUpper()).arg(first->fileBitBefore));
                std::size_t bits = (last->readBitsAfter >= first->readBitsBefore) ? (last->readBitsAfter - first->readBitsBefore) : matched.size();
                item->setText(5, QString::number(bits));
                if(cuBitInfo.totalBits > 0) {
                    item->setText(6, QString("%1%").arg(double(bits) * 100.0 / double(cuBitInfo.totalBits), 0, 'f', 2));
                } else {
                    item->setText(6, "0.00%");
                }
                if(matched.size() == 1) {
                    item->setText(1, QString::number(first->value));
                    item->setText(2, QString::number(first->value));
                    item->setData(1, Qt::UserRole, int(first->value));
                    item->setData(2, Qt::UserRole, int(first->value));
                    item->setText(7, first->context ? "CABAC" : "Bypass");
                    if(first->context) item->setText(8, QString::number(*first->context));
                } else {
                    item->setText(7, "CABAC/AEC");
                }
            } else if(source.contains("derived", Qt::CaseInsensitive) || source == "Unavailable") {
                item->setText(0, "-");
                item->setText(5, "0");
                item->setText(6, "0.00%");
            } else {
                item->setText(0, QString("0x%1:%2").arg(QString::number(cuBitInfo.startFileByte, 16).toUpper()).arg(cuBitInfo.startBit));
                item->setText(5, "0");
                item->setText(6, "0.00%");
            }
        };

        auto addNode = [&](QTreeWidgetItem* parent, const QString& name, const QString& source, int depth) {
            auto* item = new QTreeWidgetItem(parent);
            item->setText(1, "");
            item->setText(2, "");
            item->setText(3, QString(depth * 4, ' ') + QStringLiteral("⌄ ") + name);
            item->setData(3, Qt::UserRole, name);
            item->setData(3, Qt::UserRole + 1, depth);
            item->setData(3, Qt::UserRole + 2, true);
            item->setText(4, "");
            item->setText(7, source);
            item->setText(8, "");
            item->setText(9, "");
            item->setText(10, "");
            populateSymbolMetrics(item, name, source);
            item->setExpanded(true);
            return item;
        };
        auto addFactTo = [&](QTreeWidgetItem* parent, const QString& name, const QString& value, const QString& source, int depth, bool isSe = false) {
            auto* item = new QTreeWidgetItem(parent);
            item->setText(1, "");
            item->setText(2, "");
            item->setText(3, QString(depth * 4, ' ') + name);
            item->setData(3, Qt::UserRole, name);
            item->setData(3, Qt::UserRole + 1, depth);
            item->setData(3, Qt::UserRole + 2, isSe);
            item->setData(4, Qt::UserRole, value);
            item->setText(4, value);
            item->setText(7, source);
            item->setText(8, "");
            item->setText(9, "");
            item->setText(10, "");
            populateSymbolMetrics(item, name, source);
            return item;
        };
        auto addFact = [&](const QString& name, const QString& value, const QString& source, bool isSe = false) {
            return addFactTo(root, name, value, source, 1, isSe);
        };

        addFact("Other syntax fields / exact syntax bit offsets",
                "Unavailable: only retained core semantic values are shown below; arithmetic reader consumption does not identify exact syntax-field bit ranges",
                "Partial / unavailable", false);
        if(hasExactCoreCu) {
            const auto qpValue=picView.patchQpKnown
                ? (cuHexMode ? QString::number(picView.qp,16).toUpper() : QString::number(picView.qp))
                : QString("Unavailable: core did not retain the active Patch QP");
            addFact("Patch QP", qpValue, picView.patchQpKnown ? "Core" : "Unavailable", false);
            addFact("Effective CU QP", picView.effectiveCuQpUniformKnown
                        ? qpValue
                        : "Unavailable: PPS/SPS scope is incomplete or CU delta QP is enabled",
                    picView.effectiveCuQpUniformKnown ? "Core-derived uniform value" : "Unavailable", false);
        } else {
            addFact("CU data", "Unavailable: selected geometry is not an exactly retained decoded CU", "Unavailable", false);
        }
        if(interIt != picView.interLeaves.end()) {
            addFact("skip_flag",interIt->predictionClass==sqa::PredictionClass::Skip?"1":"0","Core-derived from decoded prediction class", true);
            if(interIt->ctpZeroFlag)
                addFact("ctp_zero_flag",*interIt->ctpZeroFlag?"1":"0","Core", true);
            const std::array<const char*,3> cbfNames{{"cbf_y (effective)","cbf_u (effective)","cbf_v (effective)"}};
            for(std::size_t component=0;component<interIt->codedBlockFlags.size();++component) {
                if(interIt->codedBlockFlags[component])
                    addFact(cbfNames[component],*interIt->codedBlockFlags[component]?"1":"0",
                            "Core syntax / inferred effective value", true);
            }
            addFact("Prediction mode", interPredictionLabel(*interIt), "Core", false);
            auto* puNode=addNode(root,QString("prediction_unit(%1, %2, %3, %4)")
                                      .arg(bx).arg(by).arg(bw).arg(bh),"Core",1);
            addFactTo(puNode,"Prediction mode",interPredictionLabel(*interIt),"Core",2, false);
            auto* mvdNode=addNode(puNode,"mvd_coding","Core",2);
            if(interIt->motionDerivations.empty()) {
                addFactTo(mvdNode,"mvd_x / mvd_y",
                          "Unavailable: this mode's MVD values are not retained by core","Unavailable",3, false);
            } else {
                for(std::size_t i=0;i<interIt->motionDerivations.size();++i) {
                    const auto& derivation=interIt->motionDerivations[i];
                    auto* vectorNode=addNode(mvdNode,interIt->affine
                        ? QString("control_point[%1]").arg(i) : QString("motion_vector"),"Core",3);
                    addFactTo(vectorNode,"mvd_x",cuHexMode?QString::number(derivation.difference.x,16).toUpper():QString::number(derivation.difference.x),"Core",4, true);
                    addFactTo(vectorNode,"mvd_y",cuHexMode?QString::number(derivation.difference.y,16).toUpper():QString::number(derivation.difference.y),"Core",4, true);
                    addFactTo(vectorNode,"mvp_x",cuHexMode?QString::number(derivation.predictor.x,16).toUpper():QString::number(derivation.predictor.x),"Core-derived",4, false);
                    addFactTo(vectorNode,"mvp_y",cuHexMode?QString::number(derivation.predictor.y,16).toUpper():QString::number(derivation.predictor.y),"Core-derived",4, false);
                    addFactTo(vectorNode,"precision_shift",QString::number(derivation.precisionShift),"Core-derived",4, false);
                }
            }
        } else if(cuIt != picView.blocks.end()) {
            if(cuIt->lumaCbf)
                addFact("cbf_y",*cuIt->lumaCbf?"1":"0","Core syntax", true);
            if(cuIt->cbfU)
                addFact("cbf_u",*cuIt->cbfU?"1":"0","Core syntax", true);
            if(cuIt->cbfV)
                addFact("cbf_v",*cuIt->cbfV?"1":"0","Core syntax", true);
            for(std::size_t i=0;i<cuIt->lumaTransformCbf.size();++i) {
                const auto& tu=cuIt->lumaTransformCbf[i];
                auto* tuNode=addNode(root,QString("transform_unit[%1](%2, %3, %4, %5)")
                    .arg(i).arg(tu.x).arg(tu.y).arg(tu.width).arg(tu.height),"Core syntax",1);
                addFactTo(tuNode,"cbf_y",tu.coded?"1":"0","Core syntax",2, true);
            }
            QString mode = cuIt->predictionMode;
            if(cuIt->intra.size() >= 2 && (mode.isEmpty() || mode == "Unavailable")) {
                mode = QString("SAWP blend: %1 + %2")
                           .arg(prediction_ui::modeLabel(cuIt->intra[0].mode, cuHexMode),
                                prediction_ui::modeLabel(cuIt->intra[1].mode, cuHexMode));
            } else if(!cuIt->predictionBlocks.empty()) {
                QStringList labels;
                for(const auto& block : cuIt->predictionBlocks) {
                    if(block.resolvedMode) labels.append(prediction_ui::modeLabel(*block.resolvedMode, cuHexMode));
                }
                if(!labels.isEmpty()) mode = labels.join(", ");
            }
            if(!mode.isEmpty()) addFact("Prediction mode(s)", mode, "Core", false);
            if(!cuIt->predictionBlocks.empty()) {
                for(const auto& predictionBlock:cuIt->predictionBlocks) {
                    auto* puNode=addNode(root,QString("prediction_unit(%1, %2, %3, %4)")
                        .arg(predictionBlock.x).arg(predictionBlock.y).arg(predictionBlock.width).arg(predictionBlock.height),"Core",1);
                    if(predictionBlock.resolvedMode)
                        addFactTo(puNode,"intra_luma_pred_mode",prediction_ui::modeLabel(*predictionBlock.resolvedMode,cuHexMode),"Core",2, true);
                    else addFactTo(puNode,"intra_luma_pred_mode","Unavailable: resolved mode not retained","Unavailable",2, false);
                }
            }
        }
        for(const auto& mv : picView.motionVectors) {
            if(!hasExactCoreCu) break;
            if(!cuRect.contains(mv.predictionBlock.topLeft())) continue;
            const QString listName = QString("L%1 MV (1/4-pel)").arg(mv.list);
            const QString value = QString("%1, %2; ref_idx=%3")
                                      .arg(cuHexMode ? QString::number(mv.rawMvX, 16).toUpper() : QString::number(mv.rawMvX),
                                           cuHexMode ? QString::number(mv.rawMvY, 16).toUpper() : QString::number(mv.rawMvY))
                                      .arg(cuHexMode ? QString::number(mv.referenceIndex, 16).toUpper() : QString::number(mv.referenceIndex));
            addFact(listName, value, "Core", false);
        }
        for(const auto& transform : picView.transforms) {
            if(!hasExactCoreCu) break;
            if(transform.component > 2) continue;
            const QRect transformInLuma = transform.component == 0
                                              ? transform.geometry
                                              : QRect(transform.geometry.x() * 2, transform.geometry.y() * 2,
                                                      transform.geometry.width() * 2, transform.geometry.height() * 2);
            if(!cuRect.contains(transformInLuma.topLeft())) continue;
            const auto nonzero = std::count_if(transform.stages[0].begin(), transform.stages[0].end(), [](auto value){ return value != 0; });
            addFact(QString("TU %1 %2×%3 nonzero coefficients")
                        .arg(transform.component == 0 ? "Y" : transform.component == 1 ? "Cb" : "Cr")
                        .arg(transform.geometry.width()).arg(transform.geometry.height()),
                    QString::number(nonzero), "Core", false);
        }
        std::function<std::size_t(QTreeWidgetItem*)> aggregateBits = [&](QTreeWidgetItem* item) -> std::size_t {
            if(!item) return 0;
            if(item->childCount() == 0) {
                return item->text(5).toULongLong();
            }
            std::size_t childBitsSum = 0;
            for(int i = 0; i < item->childCount(); ++i) {
                childBitsSum += aggregateBits(item->child(i));
            }
            if(item != root && childBitsSum > 0) {
                item->setText(5, QString::number(childBitsSum));
                if(cuBitInfo.totalBits > 0) {
                    item->setText(6, QString("%1%").arg(double(childBitsSum) * 100.0 / double(cuBitInfo.totalBits), 0, 'f', 2));
                }
                if(item->child(0) && !item->child(0)->text(0).isEmpty() && item->child(0)->text(0) != "-") {
                    item->setText(0, item->child(0)->text(0));
                }
            }
            return (item == root) ? cuBitInfo.totalBits : childBitsSum;
        };
        aggregateBits(root);

        root->setExpanded(true);
        QFont rootFont = root->font(3);
        rootFont.setBold(true);
        root->setFont(3, rootFont);

        const sqa::DecodedChromaLeaf* matchingChromaLeaf = nullptr;
        for(const auto& cl : picView.chromaLeaves) {
            if(int(cl.geometry.x) == selectedBlock->x() && int(cl.geometry.y) == selectedBlock->y() &&
               int(cl.geometry.width) == selectedBlock->width() && int(cl.geometry.height) == selectedBlock->height()) {
                matchingChromaLeaf = &cl;
                break;
            }
        }
        if(!matchingChromaLeaf) {
            for(const auto& cl : picView.chromaLeaves) {
                const QRect clRect(int(cl.geometry.x), int(cl.geometry.y), int(cl.geometry.width), int(cl.geometry.height));
                if(!clRect.contains(*selectedBlock)) continue;
                const DecodedBlockView* lastLumaInCl = nullptr;
                for(const auto& b : picView.blocks) {
                    if(clRect.contains(b.geometry)) {
                        lastLumaInCl = &b;
                    }
                }
                if(lastLumaInCl && lastLumaInCl->geometry == *selectedBlock) {
                    matchingChromaLeaf = &cl;
                    break;
                }
            }
        }

        if(matchingChromaLeaf) {
            const auto& cl = *matchingChromaLeaf;
            std::vector<const sqa::EntropySymbol*> chromaSymbols;
            for(const auto& sym : picView.symbols) {
                if(!sym.owner) continue;
                if(sym.owner->x == cl.geometry.x && sym.owner->y == cl.geometry.y &&
                   sym.owner->width == cl.geometry.width && sym.owner->height == cl.geometry.height) {
                    chromaSymbols.push_back(&sym);
                }
            }

            CapturedUnitBitstreamInfo chromaBitInfo;
            if(!chromaSymbols.empty()) {
                const auto* first = chromaSymbols.front();
                const auto* last = chromaSymbols.back();
                chromaBitInfo.hasSymbols = true;
                chromaBitInfo.startFileByte = first->fileByteBefore;
                chromaBitInfo.startBit = first->fileBitBefore;
                chromaBitInfo.endFileByte = last->fileByteAfter;
                chromaBitInfo.endBit = last->fileBitAfter;
                chromaBitInfo.totalBits = (last->readBitsAfter >= first->readBitsBefore)
                    ? (last->readBitsAfter - first->readBitsBefore) : chromaSymbols.size();
            }

            auto* chromaRoot = new QTreeWidgetItem(cuTreeUpper);
            if(chromaBitInfo.hasSymbols) {
                chromaRoot->setText(0, QString("0x%1:%2")
                                         .arg(QString::number(chromaBitInfo.startFileByte, 16).toUpper())
                                         .arg(chromaBitInfo.startBit));
                chromaRoot->setText(5, QString::number(chromaBitInfo.totalBits));
                chromaRoot->setText(6, "100.00%");
            } else {
                chromaRoot->setText(0, "-");
                chromaRoot->setText(5, "0");
                chromaRoot->setText(6, "0.00%");
            }
            chromaRoot->setText(1, "");
            chromaRoot->setText(2, "");
            chromaRoot->setText(3, QString("⌄ coding_unit(%1, %2, %3, %4)")
                                     .arg(cl.geometry.x).arg(cl.geometry.y).arg(cl.geometry.width).arg(cl.geometry.height));
            chromaRoot->setText(4, "Core data");
            chromaRoot->setData(3, Qt::UserRole, QString("coding_unit(%1, %2, %3, %4)")
                                                    .arg(cl.geometry.x).arg(cl.geometry.y).arg(cl.geometry.width).arg(cl.geometry.height));
            chromaRoot->setData(3, Qt::UserRole + 1, 0);
            chromaRoot->setExpanded(true);

            auto populateChromaSymbolMetrics = [&](QTreeWidgetItem* item, const QString& seName, const QString& source) {
                if(!chromaBitInfo.hasSymbols || chromaSymbols.empty()) {
                    item->setText(0, "-");
                    item->setText(5, "0");
                    item->setText(6, "0.00%");
                    return;
                }
                std::vector<const sqa::EntropySymbol*> matched;
                const QString lower = seName.toLower();
                for(const auto* sym : chromaSymbols) {
                    const QString sName = QString::fromStdString(sym->name).toLower();
                    if(lower == sName ||
                       (lower.contains("cbf_u") && (sName.contains("ctp_u") || sName.contains("cbf_u"))) ||
                       (lower.contains("cbf_v") && (sName.contains("ctp_v") || sName.contains("cbf_v"))) ||
                       (lower.contains("intra") && (sName.contains("intra") || sName.contains("pred_mode"))) ||
                       (lower.contains("chroma_st") && sName.contains("chroma_st"))) {
                        matched.push_back(sym);
                    }
                }
                if(!matched.empty()) {
                    const auto* first = matched.front();
                    const auto* last = matched.back();
                    item->setText(0, QString("0x%1:%2").arg(QString::number(first->fileByteBefore, 16).toUpper()).arg(first->fileBitBefore));
                    std::size_t bits = (last->readBitsAfter >= first->readBitsBefore) ? (last->readBitsAfter - first->readBitsBefore) : matched.size();
                    item->setText(5, QString::number(bits));
                    if(chromaBitInfo.totalBits > 0) {
                        item->setText(6, QString("%1%").arg(double(bits) * 100.0 / double(chromaBitInfo.totalBits), 0, 'f', 2));
                    } else {
                        item->setText(6, "0.00%");
                    }
                    if(matched.size() == 1) {
                        item->setText(1, QString::number(first->value));
                        item->setText(2, QString::number(first->value));
                        item->setData(1, Qt::UserRole, int(first->value));
                        item->setData(2, Qt::UserRole, int(first->value));
                        item->setText(7, first->context ? "CABAC" : "Bypass");
                        if(first->context) item->setText(8, QString::number(*first->context));
                    } else {
                        item->setText(7, "CABAC/AEC");
                    }
                } else if(source.contains("derived", Qt::CaseInsensitive) || source == "Unavailable") {
                    item->setText(0, "-");
                    item->setText(5, "0");
                    item->setText(6, "0.00%");
                } else {
                    item->setText(0, QString("0x%1:%2").arg(QString::number(chromaBitInfo.startFileByte, 16).toUpper()).arg(chromaBitInfo.startBit));
                    item->setText(5, "0");
                    item->setText(6, "0.00%");
                }
            };

            auto addChromaNode = [&](QTreeWidgetItem* parent, const QString& name, const QString& source, int depth) {
                auto* item = new QTreeWidgetItem(parent);
                item->setText(1, "");
                item->setText(2, "");
                item->setText(3, QString(depth * 4, ' ') + QStringLiteral("⌄ ") + name);
                item->setData(3, Qt::UserRole, name);
                item->setData(3, Qt::UserRole + 1, depth);
                item->setData(3, Qt::UserRole + 2, true);
                item->setText(4, "");
                item->setText(7, source);
                item->setText(8, "");
                item->setText(9, "");
                item->setText(10, "");
                populateChromaSymbolMetrics(item, name, source);
                item->setExpanded(true);
                return item;
            };
            auto addChromaFactTo = [&](QTreeWidgetItem* parent, const QString& name, const QString& value, const QString& source, int depth, bool isSe = false) {
                auto* item = new QTreeWidgetItem(parent);
                item->setText(1, "");
                item->setText(2, "");
                item->setText(3, QString(depth * 4, ' ') + name);
                item->setData(3, Qt::UserRole, name);
                item->setData(3, Qt::UserRole + 1, depth);
                item->setData(3, Qt::UserRole + 2, isSe);
                item->setData(4, Qt::UserRole, value);
                item->setText(4, value);
                item->setText(7, source);
                item->setText(8, "");
                item->setText(9, "");
                item->setText(10, "");
                populateChromaSymbolMetrics(item, name, source);
                return item;
            };
            auto addChromaFact = [&](const QString& name, const QString& value, const QString& source, bool isSe = false) {
                return addChromaFactTo(chromaRoot, name, value, source, 1, isSe);
            };

            const unsigned cw = cl.geometry.width / 2;
            const unsigned ch = cl.geometry.height / 2;
            const unsigned cx = cl.geometry.x / 2;
            const unsigned cy = cl.geometry.y / 2;

            if(cl.codedBlockFlags[0])
                addChromaFact("cbf_u", *cl.codedBlockFlags[0] ? "1" : "0", "Core syntax", true);
            if(cl.codedBlockFlags[1])
                addChromaFact("cbf_v", *cl.codedBlockFlags[1] ? "1" : "0", "Core syntax", true);

            auto* tuCbNode = addChromaNode(chromaRoot, QString("transform_unit[Cb](%1, %2, %3, %4)")
                .arg(cx).arg(cy).arg(cw).arg(ch), "Core syntax", 1);
            addChromaFactTo(tuCbNode, "cbf_u", (cl.codedBlockFlags[0] && *cl.codedBlockFlags[0]) ? "1" : "0", "Core syntax", 2, true);

            auto* tuCrNode = addChromaNode(chromaRoot, QString("transform_unit[Cr](%1, %2, %3, %4)")
                .arg(cx).arg(cy).arg(cw).arg(ch), "Core syntax", 1);
            addChromaFactTo(tuCrNode, "cbf_v", (cl.codedBlockFlags[1] && *cl.codedBlockFlags[1]) ? "1" : "0", "Core syntax", 2, true);

            if(cl.chromaPrefix) {
                const QString chromaModeStr = prediction_ui::chromaModeLabel(cl.chromaPrefix->mode, cl.chromaPrefix->lumaMode);
                addChromaFact("Prediction mode(s)", chromaModeStr, "Core", false);
                auto* puNode = addChromaNode(chromaRoot, QString("prediction_unit(%1, %2, %3, %4)")
                    .arg(cx).arg(cy).arg(cw).arg(ch), "Core", 1);
                addChromaFactTo(puNode, "intra_chroma_pred_mode", chromaModeStr, "Core", 2, true);
            } else if(cl.interPrediction) {
                addChromaFact("Prediction mode", "Inter (separate chroma owner)", "Core", false);
                auto* puNode = addChromaNode(chromaRoot, QString("prediction_unit(%1, %2, %3, %4)")
                    .arg(cx).arg(cy).arg(cw).arg(ch), "Core", 1);
                addChromaFactTo(puNode, "Prediction mode", "Inter (separate chroma owner)", "Core", 2, false);
            }

            std::function<std::size_t(QTreeWidgetItem*)> aggregateChromaBits = [&](QTreeWidgetItem* item) -> std::size_t {
                if(!item) return 0;
                if(item->childCount() == 0) {
                    return item->text(5).toULongLong();
                }
                std::size_t childBitsSum = 0;
                for(int i = 0; i < item->childCount(); ++i) {
                    childBitsSum += aggregateChromaBits(item->child(i));
                }
                if(item != chromaRoot && childBitsSum > 0) {
                    item->setText(5, QString::number(childBitsSum));
                    if(chromaBitInfo.totalBits > 0) {
                        item->setText(6, QString("%1%").arg(double(childBitsSum) * 100.0 / double(chromaBitInfo.totalBits), 0, 'f', 2));
                    }
                    if(item->child(0) && !item->child(0)->text(0).isEmpty() && item->child(0)->text(0) != "-") {
                        item->setText(0, item->child(0)->text(0));
                    }
                }
                return (item == chromaRoot) ? chromaBitInfo.totalBits : childBitsSum;
            };
            aggregateChromaBits(chromaRoot);

            QFont chromaRootFont = chromaRoot->font(3);
            chromaRootFont.setBold(true);
            chromaRoot->setFont(3, chromaRootFont);
        }

        std::function<void(QTreeWidgetItem*)> applyCuSeFilter = [&](QTreeWidgetItem* item) {
            if(!item) return;
            const bool isSe = item->data(3, Qt::UserRole + 2).toBool();
            item->setHidden(cuSeMode && !isSe);
            for(int i = 0; i < item->childCount(); ++i) {
                applyCuSeFilter(item->child(i));
            }
        };
        for(int i = 0; i < cuTreeUpper->topLevelItemCount(); ++i) {
            applyCuSeFilter(cuTreeUpper->topLevelItem(i));
        }

        cuTreeUpper->setUpdatesEnabled(true);
    }


    void SyntaxDockWidget::updateTuTree(const DecodedPictureView& picView, const std::optional<QRect>& selectedBlock,
                                  const std::optional<QPoint>& selectedPixel, TransformFilter filter) {
        if(!tuTreeUpper) return;
        if(lastTuPic == &picView && lastTuBlock == selectedBlock && lastTuPixel == selectedPixel) return;
        lastTuPic = &picView;
        lastTuBlock = selectedBlock;
        lastTuPixel = selectedPixel;
        QSignalBlocker blocker(tuTreeUpper);
        tuTreeUpper->setUpdatesEnabled(false);
        tuTreeUpper->clear();
        if(!selectedBlock) {
            lastTuPic = nullptr;
            lastTuBlock = std::nullopt;
            lastTuPixel = std::nullopt;
            if(tuDetailEdit) {
                tuDetailEdit->setHtml("<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#888888;padding:8px;'>Select a TU in canvas to inspect syntax</div>");
            }
            tuTreeUpper->setUpdatesEnabled(true);
            return;
        }
        if(tuDetailEdit) {
            tuDetailEdit->setHtml("<div style='font-family:Segoe UI,sans-serif;font-size:11px;color:#333333;padding:4px;'>Select a syntax element first</div>");
        }

        tuTreeUpper->setRootIsDecorated(false);
        tuTreeUpper->setIndentation(0);
        const auto tuIt = std::find_if(picView.transforms.begin(), picView.transforms.end(), [&](const auto& t){
            return t.component == 0 && (selectedPixel
                ? t.geometry.contains(*selectedPixel)
                : (t.geometry == *selectedBlock || t.geometry.contains(selectedBlock->topLeft()) || selectedBlock->contains(t.geometry.topLeft())));
        });
        const QRect tuGeometry = tuIt != picView.transforms.end() ? tuIt->geometry : *selectedBlock;
        const auto cuIt = std::find_if(picView.blocks.begin(), picView.blocks.end(), [&](const auto& b){
            return b.geometry == *selectedBlock || b.geometry.contains(tuGeometry.topLeft());
        });
        const QRect cuRect = cuIt != picView.blocks.end() ? cuIt->geometry : *selectedBlock;

        const auto interIt = std::find_if(picView.interLeaves.begin(), picView.interLeaves.end(), [&](const auto& il){
            return il.geometry.x == unsigned(cuRect.x()) && il.geometry.y == unsigned(cuRect.y()) &&
                   il.geometry.width == unsigned(cuRect.width()) && il.geometry.height == unsigned(cuRect.height());
        });

        std::vector<const sqa::EntropySymbol*> cuSymbols;
        for(const auto& sym : picView.symbols) {
            if(!sym.owner) continue;
            const auto& o = *sym.owner;
            if(int(o.x) >= cuRect.x() && int(o.y) >= cuRect.y() &&
               int(o.x + o.width) <= cuRect.right() + 1 && int(o.y + o.height) <= cuRect.bottom() + 1) {
                cuSymbols.push_back(&sym);
            }
        }

        std::vector<const sqa::EntropySymbol*> lumaHeaderSymbols;
        std::vector<const sqa::EntropySymbol*> chromaHeaderSymbols;
        std::vector<std::vector<const sqa::EntropySymbol*>> coeffBlocks;
        std::vector<const sqa::EntropySymbol*>* curBlock = nullptr;

        bool inScanRegionX = false;
        for(const auto* sym : cuSymbols) {
            const std::string& name = sym->name;
            if(name == "scan_region_x") {
                if(!inScanRegionX) {
                    coeffBlocks.emplace_back();
                    curBlock = &coeffBlocks.back();
                    inScanRegionX = true;
                }
                curBlock->push_back(sym);
                continue;
            }
            inScanRegionX = false;
            if(name == "coeff_run" && (!curBlock || !curBlock->empty())) {
                coeffBlocks.emplace_back();
                curBlock = &coeffBlocks.back();
                curBlock->push_back(sym);
            } else if(curBlock && (name.rfind("coeff_", 0) == 0 || name == "scan_region_y" || name == "significant_flag" || name == "est_tu_flag")) {
                curBlock->push_back(sym);
            } else if(name == "ctp_zero_flag" || name == "sbt_cu_flag" || name == "sbt_quad_flag" || name == "sbt_dir_flag" || name == "pbt_cu_flag" || name == "cbf_y" || name == "ctp_y") {
                lumaHeaderSymbols.push_back(sym);
            } else if(name == "cbf_u" || name == "ctp_u" || name == "cbf_v" || name == "ctp_v") {
                chromaHeaderSymbols.push_back(sym);
            }
        }

        bool cbfY = false, cbfU = false, cbfV = false;
        if(interIt != picView.interLeaves.end()) {
            if(interIt->codedBlockFlags[0]) cbfY = *interIt->codedBlockFlags[0];
            if(interIt->codedBlockFlags[1]) cbfU = *interIt->codedBlockFlags[1];
            if(interIt->codedBlockFlags[2]) cbfV = *interIt->codedBlockFlags[2];
        } else if(cuIt != picView.blocks.end()) {
            if(cuIt->lumaCbf) cbfY = *cuIt->lumaCbf;
            if(cuIt->cbfU) cbfU = *cuIt->cbfU;
            if(cuIt->cbfV) cbfV = *cuIt->cbfV;
        }
        if(tuIt != picView.transforms.end()) {
            bool hasNonzero = std::any_of(tuIt->stages[0].begin(), tuIt->stages[0].end(), [](auto v){ return v != 0; });
            if(hasNonzero) cbfY = true;
        }

        std::vector<const sqa::EntropySymbol*> ySymbols;
        std::vector<const sqa::EntropySymbol*> cbSymbols;
        std::vector<const sqa::EntropySymbol*> crSymbols;
        std::size_t blkIdx = 0;
        if(cbfY && blkIdx < coeffBlocks.size()) {
            ySymbols = coeffBlocks[blkIdx++];
        }
        if(cbfU && blkIdx < coeffBlocks.size()) {
            cbSymbols = coeffBlocks[blkIdx++];
        }
        if(cbfV && blkIdx < coeffBlocks.size()) {
            crSymbols = coeffBlocks[blkIdx++];
        }
        if(ySymbols.empty() && !coeffBlocks.empty() && blkIdx == 0) {
            ySymbols = coeffBlocks[0];
        }

        std::vector<const sqa::EntropySymbol*> allLumaSymbols = lumaHeaderSymbols;
        allLumaSymbols.insert(allLumaSymbols.end(), ySymbols.begin(), ySymbols.end());

        std::size_t tuTotalBits = 0;
        std::size_t tuStartByte = 0;
        std::size_t tuStartBit = 0;
        if(!allLumaSymbols.empty()) {
            tuStartByte = allLumaSymbols.front()->fileByteBefore;
            tuStartBit = allLumaSymbols.front()->fileBitBefore;
            const auto* lastSym = allLumaSymbols.back();
            tuTotalBits = (lastSym->readBitsAfter >= allLumaSymbols.front()->readBitsBefore)
                ? (lastSym->readBitsAfter - allLumaSymbols.front()->readBitsBefore)
                : allLumaSymbols.size();
        } else {
            const auto cuBitInfo = capturedUnitBitstreamInfoForRegion(picView, cuRect);
            tuStartByte = cuBitInfo.startFileByte;
            tuStartBit = cuBitInfo.startBit;
            tuTotalBits = 0;
        }

        const bool isTransformC = (filter == TransformFilter::C);
        const bool isTransformL = (filter == TransformFilter::L);

        if(!isTransformC) {
            auto* root = new QTreeWidgetItem(tuTreeUpper);
            if(tuTotalBits > 0 || !allLumaSymbols.empty()) {
                root->setText(0, QString("0x%1:%2")
                                     .arg(QString::number(tuStartByte, 16).toUpper())
                                     .arg(tuStartBit));
                root->setText(5, QString::number(tuTotalBits));
                root->setText(6, "100.00%");
            } else {
                root->setText(0, "-");
                root->setText(5, "0");
                root->setText(6, "0.00%");
            }
            root->setText(1, "");
            root->setText(2, "");
            root->setText(3, QString("⌄ transform_unit(%1, %2, %3, %4)")
                              .arg(tuGeometry.x()).arg(tuGeometry.y()).arg(tuGeometry.width()).arg(tuGeometry.height()));
            root->setText(4, "Core data");
            root->setText(7, "Core");
            root->setText(8, "");
            root->setText(9, "");
            root->setText(10, "");
            root->setData(3, Qt::UserRole, QString("transform_unit(%1, %2, %3, %4)")
                              .arg(tuGeometry.x()).arg(tuGeometry.y()).arg(tuGeometry.width()).arg(tuGeometry.height()));
            root->setData(3, Qt::UserRole + 1, 0);
            root->setData(3, Qt::UserRole + 2, true);
            root->setExpanded(true);

            for(const auto* sym : lumaHeaderSymbols) {
                auto* item = new QTreeWidgetItem(root);
                item->setText(0, QString("0x%1:%2").arg(QString::number(sym->fileByteBefore, 16).toUpper()).arg(sym->fileBitBefore));
                item->setText(1, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                item->setText(2, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                item->setText(3, "    " + QString::fromStdString(sym->name));
                item->setText(4, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                std::size_t sBits = (sym->readBitsAfter >= sym->readBitsBefore) ? (sym->readBitsAfter - sym->readBitsBefore) : 1;
                item->setText(5, QString::number(sBits));
                if(tuTotalBits > 0) {
                    item->setText(6, QString("%1%").arg(double(sBits) * 100.0 / double(tuTotalBits), 0, 'f', 2));
                } else {
                    item->setText(6, "0.00%");
                }
                item->setText(7, sym->context ? "CABAC" : "Bypass");
                if(sym->context) item->setText(8, QString::number(*sym->context));
                item->setData(1, Qt::UserRole, int(sym->value));
                item->setData(2, Qt::UserRole, int(sym->value));
                item->setData(3, Qt::UserRole, QString::fromStdString(sym->name));
                item->setData(3, Qt::UserRole + 1, 1);
                item->setData(3, Qt::UserRole + 2, true);
                item->setData(4, Qt::UserRole, QString::number(sym->value));
            }

            if(!ySymbols.empty()) {
                auto* resNode = new QTreeWidgetItem(root);
                resNode->setText(1, "");
                resNode->setText(2, "");
                resNode->setText(3, QString("    ⌄ residual_coding(%1, %2, %3, %4)")
                                         .arg(tuGeometry.x()).arg(tuGeometry.y()).arg(tuGeometry.width()).arg(tuGeometry.height()));
                resNode->setText(4, "Core syntax");
                resNode->setText(7, "Core syntax");
                resNode->setData(3, Qt::UserRole, QString("residual_coding(%1, %2, %3, %4)")
                                         .arg(tuGeometry.x()).arg(tuGeometry.y()).arg(tuGeometry.width()).arg(tuGeometry.height()));
                resNode->setData(3, Qt::UserRole + 1, 1);
                resNode->setData(3, Qt::UserRole + 2, true);
                resNode->setExpanded(true);
                const auto* rFirst = ySymbols.front();
                const auto* rLast = ySymbols.back();
                std::size_t rBits = (rLast->readBitsAfter >= rFirst->readBitsBefore) ? (rLast->readBitsAfter - rFirst->readBitsBefore) : ySymbols.size();
                resNode->setText(0, QString("0x%1:%2").arg(QString::number(rFirst->fileByteBefore, 16).toUpper()).arg(rFirst->fileBitBefore));
                resNode->setText(5, QString::number(rBits));
                if(tuTotalBits > 0) {
                    resNode->setText(6, QString("%1%").arg(double(rBits) * 100.0 / double(tuTotalBits), 0, 'f', 2));
                } else {
                    resNode->setText(6, "100.00%");
                }
                for(const auto* sym : ySymbols) {
                    auto* item = new QTreeWidgetItem(resNode);
                    item->setText(0, QString("0x%1:%2").arg(QString::number(sym->fileByteBefore, 16).toUpper()).arg(sym->fileBitBefore));
                    item->setText(1, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                    item->setText(2, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                    item->setText(3, "        " + QString::fromStdString(sym->name));
                    item->setText(4, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                    std::size_t sBits = (sym->readBitsAfter >= sym->readBitsBefore) ? (sym->readBitsAfter - sym->readBitsBefore) : 1;
                    item->setText(5, QString::number(sBits));
                    if(tuTotalBits > 0) {
                        item->setText(6, QString("%1%").arg(double(sBits) * 100.0 / double(tuTotalBits), 0, 'f', 2));
                    } else {
                        item->setText(6, "0.00%");
                    }
                    item->setText(7, sym->context ? "CABAC" : "Bypass");
                    if(sym->context) item->setText(8, QString::number(*sym->context));
                    item->setData(1, Qt::UserRole, int(sym->value));
                    item->setData(2, Qt::UserRole, int(sym->value));
                    item->setData(3, Qt::UserRole, QString::fromStdString(sym->name));
                    item->setData(3, Qt::UserRole + 1, 2);
                    item->setData(3, Qt::UserRole + 2, true);
                    item->setData(4, Qt::UserRole, QString::number(sym->value));
                }
            }

            auto addFact = [&](const QString& name, const QString& value, const QString& source = "Core-derived") {
                auto* item = new QTreeWidgetItem(root);
                item->setText(0, "-");
                item->setText(1, "");
                item->setText(2, "");
                item->setText(3, "    " + name);
                item->setText(4, value);
                item->setText(5, "0");
                item->setText(6, "0.00%");
                item->setText(7, source);
                item->setText(8, "");
                item->setText(9, "");
                item->setText(10, "");
                item->setData(3, Qt::UserRole, name);
                item->setData(3, Qt::UserRole + 1, 1);
                item->setData(3, Qt::UserRole + 2, false);
                item->setData(4, Qt::UserRole, value);
            };

            if(tuIt == picView.transforms.end()) {
                const auto block = std::find_if(picView.blocks.begin(), picView.blocks.end(), [&](const auto& b){
                    return b.geometry == *selectedBlock || b.geometry.contains(selectedBlock->topLeft());
                });
                const bool noTransform = block != picView.blocks.end() && block->transform.contains("No residual transform", Qt::CaseInsensitive);
                addFact("Transform data", noTransform ? "No residual transform in core" : "Unavailable: no retained TU covers the selected point",
                        noTransform ? "Core" : "Unavailable");
            } else {
                const auto nonzero = std::count_if(tuIt->stages[0].begin(), tuIt->stages[0].end(), [](auto value){ return value != 0; });
                const auto maxMagnitude = tuIt->stages[0].empty() ? 0 : std::accumulate(tuIt->stages[0].begin(), tuIt->stages[0].end(), 0,
                    [](int current, std::int32_t value){ return std::max(current, int(std::min<std::int64_t>(std::abs(std::int64_t(value)), std::numeric_limits<int>::max()))); });
                addFact("Component", tuIt->component == 0 ? "Y" : tuIt->component == 1 ? "Cb" : "Cr");
                addFact("Quantized coefficient samples", QString::number(tuIt->stages[0].size()));
                addFact("Non-zero quantized coefficients", QString::number(nonzero));
                addFact("Maximum absolute quantized coefficient", QString::number(maxMagnitude));
                addFact("Dequantized coefficient samples", QString::number(tuIt->stages[1].size()));
                addFact("Residual samples", QString::number(tuIt->stages[2].size()));
                addFact("Secondary transform", tuIt->hasSecondaryTransform ? "Present in core" : "Not present in retained core data");
                if(tuIt->hasSecondaryTransform)
                    addFact("Secondary transform samples", QString::number(tuIt->secTrans.size()));
            }
            QFont rootFont = root->font(3);
            rootFont.setBold(true);
            root->setFont(0, rootFont);
            root->setFont(3, rootFont);
        }

        // Check if *selectedBlock is a chroma leaf directly, or the last luma CU of a dual-tree chroma leaf
        const sqa::DecodedChromaLeaf* matchingChromaLeaf = nullptr;
        for(const auto& cl : picView.chromaLeaves) {
            if(int(cl.geometry.x) == selectedBlock->x() && int(cl.geometry.y) == selectedBlock->y() &&
               int(cl.geometry.width) == selectedBlock->width() && int(cl.geometry.height) == selectedBlock->height()) {
                matchingChromaLeaf = &cl;
                break;
            }
        }
        if(!matchingChromaLeaf) {
            for(const auto& cl : picView.chromaLeaves) {
                const QRect clRect(int(cl.geometry.x), int(cl.geometry.y), int(cl.geometry.width), int(cl.geometry.height));
                if(!clRect.contains(*selectedBlock)) continue;
                const DecodedBlockView* lastLumaInCl = nullptr;
                for(const auto& b : picView.blocks) {
                    if(clRect.contains(b.geometry)) {
                        lastLumaInCl = &b;
                    }
                }
                if(lastLumaInCl && lastLumaInCl->geometry == *selectedBlock) {
                    matchingChromaLeaf = &cl;
                    break;
                }
            }
        }

        auto populateChromaTu = [&](QTreeWidgetItem* chromaRoot, const QString& compName, int compIdx,
                                    const std::vector<const sqa::EntropySymbol*>& cSymbols,
                                    const std::vector<const sqa::EntropySymbol*>& cHeaderSyms,
                                    const TransformBlockView* chromaTuIt,
                                    bool isCoded, unsigned cx, unsigned cy, unsigned cw, unsigned ch) {
            std::vector<const sqa::EntropySymbol*> allCompSymbols = cHeaderSyms;
            allCompSymbols.insert(allCompSymbols.end(), cSymbols.begin(), cSymbols.end());

            std::size_t cTotalBits = 0;
            if(!allCompSymbols.empty()) {
                const auto* firstSym = allCompSymbols.front();
                const auto* lastSym = allCompSymbols.back();
                cTotalBits = (lastSym->readBitsAfter >= firstSym->readBitsBefore)
                    ? (lastSym->readBitsAfter - firstSym->readBitsBefore)
                    : allCompSymbols.size();
                chromaRoot->setText(0, QString("0x%1:%2").arg(QString::number(firstSym->fileByteBefore, 16).toUpper()).arg(firstSym->fileBitBefore));
                chromaRoot->setText(5, QString::number(cTotalBits));
                chromaRoot->setText(6, "100.00%");
            } else {
                chromaRoot->setText(0, "-");
                chromaRoot->setText(5, "0");
                chromaRoot->setText(6, "0.00%");
            }

            for(const auto* sym : cHeaderSyms) {
                auto* item = new QTreeWidgetItem(chromaRoot);
                item->setText(0, QString("0x%1:%2").arg(QString::number(sym->fileByteBefore, 16).toUpper()).arg(sym->fileBitBefore));
                item->setText(1, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                item->setText(2, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                item->setText(3, "    " + QString::fromStdString(sym->name));
                item->setText(4, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                std::size_t sBits = (sym->readBitsAfter >= sym->readBitsBefore) ? (sym->readBitsAfter - sym->readBitsBefore) : 1;
                item->setText(5, QString::number(sBits));
                if(cTotalBits > 0) {
                    item->setText(6, QString("%1%").arg(double(sBits) * 100.0 / double(cTotalBits), 0, 'f', 2));
                } else {
                    item->setText(6, "0.00%");
                }
                item->setText(7, sym->context ? "CABAC" : "Bypass");
                if(sym->context) item->setText(8, QString::number(*sym->context));
                item->setData(1, Qt::UserRole, int(sym->value));
                item->setData(2, Qt::UserRole, int(sym->value));
                item->setData(3, Qt::UserRole, QString::fromStdString(sym->name));
                item->setData(3, Qt::UserRole + 1, 1);
                item->setData(3, Qt::UserRole + 2, true);
                item->setData(4, Qt::UserRole, QString::number(sym->value));
            }

            if(cHeaderSyms.empty()) {
                auto* item = new QTreeWidgetItem(chromaRoot);
                item->setText(0, "-");
                item->setText(1, isCoded ? "1" : "0");
                item->setText(2, isCoded ? "1" : "0");
                item->setText(3, QString("    %1").arg(compIdx == 1 ? "cbf_u" : "cbf_v"));
                item->setText(4, isCoded ? "1" : "0");
                item->setText(5, "0");
                item->setText(6, "0.00%");
                item->setText(7, "Core syntax");
                item->setData(1, Qt::UserRole, isCoded ? 1 : 0);
                item->setData(2, Qt::UserRole, isCoded ? 1 : 0);
                item->setData(3, Qt::UserRole, QString(compIdx == 1 ? "cbf_u" : "cbf_v"));
                item->setData(3, Qt::UserRole + 1, 1);
                item->setData(3, Qt::UserRole + 2, true);
                item->setData(4, Qt::UserRole, isCoded ? "1" : "0");
            }

            if(!cSymbols.empty()) {
                auto* resNode = new QTreeWidgetItem(chromaRoot);
                resNode->setText(1, "");
                resNode->setText(2, "");
                resNode->setText(3, QString("    ⌄ residual_coding[%1](%2, %3, %4, %5)").arg(compName).arg(cx).arg(cy).arg(cw).arg(ch));
                resNode->setText(4, "Core syntax");
                resNode->setText(7, "Core syntax");
                resNode->setData(3, Qt::UserRole, QString("residual_coding[%1](%2, %3, %4, %5)").arg(compName).arg(cx).arg(cy).arg(cw).arg(ch));
                resNode->setData(3, Qt::UserRole + 1, 1);
                resNode->setData(3, Qt::UserRole + 2, true);
                resNode->setExpanded(true);
                const auto* rFirst = cSymbols.front();
                const auto* rLast = cSymbols.back();
                std::size_t rBits = (rLast->readBitsAfter >= rFirst->readBitsBefore) ? (rLast->readBitsAfter - rFirst->readBitsBefore) : cSymbols.size();
                resNode->setText(0, QString("0x%1:%2").arg(QString::number(rFirst->fileByteBefore, 16).toUpper()).arg(rFirst->fileBitBefore));
                resNode->setText(5, QString::number(rBits));
                if(cTotalBits > 0) {
                    resNode->setText(6, QString("%1%").arg(double(rBits) * 100.0 / double(cTotalBits), 0, 'f', 2));
                } else {
                    resNode->setText(6, "100.00%");
                }
                for(const auto* sym : cSymbols) {
                    auto* item = new QTreeWidgetItem(resNode);
                    item->setText(0, QString("0x%1:%2").arg(QString::number(sym->fileByteBefore, 16).toUpper()).arg(sym->fileBitBefore));
                    item->setText(1, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                    item->setText(2, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                    item->setText(3, "        " + QString::fromStdString(sym->name));
                    item->setText(4, tuHexMode ? QString::number(sym->value, 16).toUpper() : QString::number(sym->value));
                    std::size_t sBits = (sym->readBitsAfter >= sym->readBitsBefore) ? (sym->readBitsAfter - sym->readBitsBefore) : 1;
                    item->setText(5, QString::number(sBits));
                    if(cTotalBits > 0) {
                        item->setText(6, QString("%1%").arg(double(sBits) * 100.0 / double(cTotalBits), 0, 'f', 2));
                    } else {
                        item->setText(6, "0.00%");
                    }
                    item->setText(7, sym->context ? "CABAC" : "Bypass");
                    if(sym->context) item->setText(8, QString::number(*sym->context));
                    item->setData(1, Qt::UserRole, int(sym->value));
                    item->setData(2, Qt::UserRole, int(sym->value));
                    item->setData(3, Qt::UserRole, QString::fromStdString(sym->name));
                    item->setData(3, Qt::UserRole + 1, 2);
                    item->setData(3, Qt::UserRole + 2, true);
                    item->setData(4, Qt::UserRole, QString::number(sym->value));
                }
            }

            auto addChromaTuFact = [&](const QString& name, const QString& value, const QString& source = "Core-derived") {
                auto* item = new QTreeWidgetItem(chromaRoot);
                item->setText(0, "-");
                item->setText(1, "");
                item->setText(2, "");
                item->setText(3, "    " + name);
                item->setText(4, value);
                item->setText(5, "0");
                item->setText(6, "0.00%");
                item->setText(7, source);
                item->setText(8, "");
                item->setText(9, "");
                item->setText(10, "");
                item->setData(3, Qt::UserRole, name);
                item->setData(3, Qt::UserRole + 1, 1);
                item->setData(3, Qt::UserRole + 2, false);
                item->setData(4, Qt::UserRole, value);
            };

            addChromaTuFact("Component", compName);
            if(!chromaTuIt) {
                addChromaTuFact("Transform data", !isCoded ? "No residual transform in core" : "Unavailable: no retained TU covers the selected point",
                                !isCoded ? "Core" : "Unavailable");
            } else {
                const auto nonzero = std::count_if(chromaTuIt->stages[0].begin(), chromaTuIt->stages[0].end(), [](auto value){ return value != 0; });
                const auto maxMagnitude = chromaTuIt->stages[0].empty() ? 0 : std::accumulate(chromaTuIt->stages[0].begin(), chromaTuIt->stages[0].end(), 0,
                    [](int current, std::int32_t value){ return std::max(current, int(std::min<std::int64_t>(std::abs(std::int64_t(value)), std::numeric_limits<int>::max()))); });
                addChromaTuFact("Quantized coefficient samples", QString::number(chromaTuIt->stages[0].size()));
                addChromaTuFact("Non-zero quantized coefficients", QString::number(nonzero));
                addChromaTuFact("Maximum absolute quantized coefficient", QString::number(maxMagnitude));
                addChromaTuFact("Dequantized coefficient samples", QString::number(chromaTuIt->stages[1].size()));
                addChromaTuFact("Residual samples", QString::number(chromaTuIt->stages[2].size()));
                addChromaTuFact("Secondary transform", chromaTuIt->hasSecondaryTransform ? "Present in core" : "Not present in retained core data");
                if(chromaTuIt->hasSecondaryTransform)
                    addChromaTuFact("Secondary transform samples", QString::number(chromaTuIt->secTrans.size()));
            }
            QFont chromaRootFont = chromaRoot->font(3);
            chromaRootFont.setBold(true);
            chromaRoot->setFont(0, chromaRootFont);
            chromaRoot->setFont(3, chromaRootFont);
        };

        if(!isTransformL) {
            if(!picView.chromaLeaves.empty()) {
                if(matchingChromaLeaf) {
                    const auto& cl = *matchingChromaLeaf;
                    std::vector<const sqa::EntropySymbol*> chromaLeafSymbols;
                    for(const auto& sym : picView.symbols) {
                        if(!sym.owner) continue;
                        if(sym.owner->x == cl.geometry.x && sym.owner->y == cl.geometry.y &&
                           sym.owner->width == cl.geometry.width && sym.owner->height == cl.geometry.height) {
                            chromaLeafSymbols.push_back(&sym);
                        }
                    }
                    std::vector<const sqa::EntropySymbol*> clCbHeaderSymbols;
                    std::vector<const sqa::EntropySymbol*> clCrHeaderSymbols;
                    std::vector<std::vector<const sqa::EntropySymbol*>> clCoeffBlocks;
                    std::vector<const sqa::EntropySymbol*>* curClBlock = nullptr;
                    bool inScanRegionX = false;
                    for(const auto* sym : chromaLeafSymbols) {
                        const std::string& name = sym->name;
                        if(name == "scan_region_x") {
                            if(!inScanRegionX) {
                                clCoeffBlocks.emplace_back();
                                curClBlock = &clCoeffBlocks.back();
                                inScanRegionX = true;
                            }
                            curClBlock->push_back(sym);
                            continue;
                        }
                        inScanRegionX = false;
                        if(name == "coeff_run" && (!curClBlock || !curClBlock->empty())) {
                            clCoeffBlocks.emplace_back();
                            curClBlock = &clCoeffBlocks.back();
                            curClBlock->push_back(sym);
                        } else if(curClBlock && (name.rfind("coeff_", 0) == 0 || name == "scan_region_y" || name == "significant_flag" || name == "est_tu_flag")) {
                            curClBlock->push_back(sym);
                        } else if(name == "cbf_u" || name == "ctp_u") {
                            clCbHeaderSymbols.push_back(sym);
                        } else if(name == "cbf_v" || name == "ctp_v") {
                            clCrHeaderSymbols.push_back(sym);
                        }
                    }

                    bool clCbfU = cl.codedBlockFlags.size() > 0 && cl.codedBlockFlags[0].has_value() && *cl.codedBlockFlags[0];
                    bool clCbfV = cl.codedBlockFlags.size() > 1 && cl.codedBlockFlags[1].has_value() && *cl.codedBlockFlags[1];
                    for(const auto* sym : clCbHeaderSymbols) if(sym->value != 0) clCbfU = true;
                    for(const auto* sym : clCrHeaderSymbols) if(sym->value != 0) clCbfV = true;

                    std::vector<const sqa::EntropySymbol*> clCbSymbols;
                    std::vector<const sqa::EntropySymbol*> clCrSymbols;
                    std::size_t clIdx = 0;
                    if(clCbfU && clIdx < clCoeffBlocks.size()) clCbSymbols = clCoeffBlocks[clIdx++];
                    if(clCbfV && clIdx < clCoeffBlocks.size()) clCrSymbols = clCoeffBlocks[clIdx++];
                    if(clCbSymbols.empty() && clCrSymbols.empty() && !clCoeffBlocks.empty()) {
                        if(clCbfU) clCbSymbols = clCoeffBlocks[0];
                        else if(clCbfV) clCrSymbols = clCoeffBlocks[0];
                    }

                    const unsigned cx = cl.geometry.x / 2;
                    const unsigned cy = cl.geometry.y / 2;
                    const unsigned cw = cl.geometry.width / 2;
                    const unsigned ch = cl.geometry.height / 2;
                    const QRect chromaGeometry(cx, cy, cw, ch);

                    for(unsigned c = 0; c < 2; ++c) {
                        const QString compName = (c == 0 ? "Cb" : "Cr");
                        const auto chromaTuIt = std::find_if(picView.transforms.begin(), picView.transforms.end(), [&](const auto& t){
                            return t.component == (c + 1) && (t.geometry == chromaGeometry || t.geometry.contains(chromaGeometry.topLeft()));
                        });
                        const TransformBlockView* tuPtr = (chromaTuIt != picView.transforms.end()) ? &*chromaTuIt : nullptr;

                        auto* chromaRoot = new QTreeWidgetItem(tuTreeUpper);
                        chromaRoot->setText(1, "");
                        chromaRoot->setText(2, "");
                        chromaRoot->setText(3, QString("⌄ transform_unit[%1](%2, %3, %4, %5)")
                                                  .arg(compName).arg(cx).arg(cy).arg(cw).arg(ch));
                        chromaRoot->setText(4, "Core data");
                        chromaRoot->setText(7, "Core");
                        chromaRoot->setText(8, "");
                        chromaRoot->setText(9, "");
                        chromaRoot->setText(10, "");
                        chromaRoot->setData(3, Qt::UserRole, QString("transform_unit[%1](%2, %3, %4, %5)")
                                                  .arg(compName).arg(cx).arg(cy).arg(cw).arg(ch));
                        chromaRoot->setData(3, Qt::UserRole + 1, 0);
                        chromaRoot->setData(3, Qt::UserRole + 2, true);
                        chromaRoot->setExpanded(true);

                        const bool isCoded = (c == 0 ? clCbfU : clCbfV);
                        populateChromaTu(chromaRoot, compName, c + 1,
                                         c == 0 ? clCbSymbols : clCrSymbols,
                                         c == 0 ? clCbHeaderSymbols : clCrHeaderSymbols,
                                         tuPtr, isCoded, cx, cy, cw, ch);
                    }
                }
            } else {
                const unsigned cx = selectedBlock->x() / 2;
                const unsigned cy = selectedBlock->y() / 2;
                const unsigned cw = selectedBlock->width() / 2;
                const unsigned ch = selectedBlock->height() / 2;
                const QRect chromaGeometry(cx, cy, cw, ch);
                for(unsigned c = 0; c < 2; ++c) {
                    const auto chromaTuIt = std::find_if(picView.transforms.begin(), picView.transforms.end(), [&](const auto& t){
                        return t.component == (c + 1) && t.geometry == chromaGeometry;
                    });
                    const TransformBlockView* tuPtr = (chromaTuIt != picView.transforms.end()) ? &*chromaTuIt : nullptr;
                    const bool hasSymbols = (c == 0 ? !cbSymbols.empty() : !crSymbols.empty());
                    if(!tuPtr && !hasSymbols && !(c == 0 ? cbfU : cbfV)) continue;

                    std::vector<const sqa::EntropySymbol*> sHeaderSyms;
                    const std::string cbfName = (c == 0 ? "cbf_u" : "cbf_v");
                    const std::string ctpName = (c == 0 ? "ctp_u" : "ctp_v");
                    for(const auto* sym : chromaHeaderSymbols) {
                        if(sym->name == cbfName || sym->name == ctpName) sHeaderSyms.push_back(sym);
                    }

                    const QString compName = (c == 0 ? "Cb" : "Cr");
                    auto* chromaRoot = new QTreeWidgetItem(tuTreeUpper);
                    chromaRoot->setText(1, "");
                    chromaRoot->setText(2, "");
                    chromaRoot->setText(3, QString("⌄ transform_unit[%1](%2, %3, %4, %5)")
                                              .arg(compName).arg(cx).arg(cy).arg(cw).arg(ch));
                    chromaRoot->setText(4, "Core data");
                    chromaRoot->setText(7, "Core");
                    chromaRoot->setText(8, "");
                    chromaRoot->setText(9, "");
                    chromaRoot->setText(10, "");
                    chromaRoot->setData(3, Qt::UserRole, QString("transform_unit[%1](%2, %3, %4, %5)")
                                              .arg(compName).arg(cx).arg(cy).arg(cw).arg(ch));
                    chromaRoot->setData(3, Qt::UserRole + 1, 0);
                    chromaRoot->setData(3, Qt::UserRole + 2, true);
                    chromaRoot->setExpanded(true);

                    populateChromaTu(chromaRoot, compName, c + 1,
                                     c == 0 ? cbSymbols : crSymbols,
                                     sHeaderSyms,
                                     tuPtr, c == 0 ? cbfU : cbfV, cx, cy, cw, ch);
                }
            }
        }

        std::function<void(QTreeWidgetItem*)> applyTuSeFilter = [&](QTreeWidgetItem* item) {
            if(!item) return;
            const bool isSe = item->data(3, Qt::UserRole + 2).toBool();
            item->setHidden(tuSeMode && !isSe);
            for(int i = 0; i < item->childCount(); ++i) {
                applyTuSeFilter(item->child(i));
            }
        };
        for(int i = 0; i < tuTreeUpper->topLevelItemCount(); ++i) {
            applyTuSeFilter(tuTreeUpper->topLevelItem(i));
        }

        tuTreeUpper->setUpdatesEnabled(true);
    }



} // namespace sqa
