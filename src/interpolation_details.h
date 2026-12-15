#pragma once
#include "detail_scene.h"
#include "prediction_ui.h"
#include "core/inter_prediction.h"

// Keep the whole calculation in Details coordinates, including text and buttons.
// A proxy widget provides native button behavior under the same view transform.
class InterpolationPopup final : public QGraphicsView {
public:
    QFrame* panel=new QFrame;
    DetailScene* inputs=new DetailScene(panel);
    QLabel* title=new QLabel(panel);
    QLabel* calculationText=new QLabel(panel);
    QToolButton* referenceButton=new QToolButton(panel);
    QToolButton* closeButton=new QToolButton(panel);
    std::function<void()> referenceRequested,closeRequested;
    std::function<void(QPointF,double)> zoomRequested;
    std::optional<sqa::InterSampleAnalysis> analysis;
    explicit InterpolationPopup(QWidget* parent):QGraphicsView(parent){
        setObjectName("interpolationPopup");setFrameShape(QFrame::NoFrame);
        setScene(new QGraphicsScene(this));scene()->addWidget(panel);
        setAlignment(Qt::AlignLeft|Qt::AlignTop);setTransformationAnchor(QGraphicsView::NoAnchor);setResizeAnchor(QGraphicsView::NoAnchor);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setBackgroundBrush(QColor(32,34,38));
        panel->setObjectName("calculationPanel");panel->setFixedWidth(600);
        panel->setStyleSheet("QFrame#calculationPanel { background:#202226; border:1px solid #93999f; } QLabel { color:#dadde0; background:transparent; } QToolButton { color:#e8d9ad; background:#34383d; padding:4px; }");
        auto* layout=new QVBoxLayout(panel);layout->setContentsMargins(10,8,10,8);
        auto* heading=new QHBoxLayout;title->setTextFormat(Qt::PlainText);title->setWordWrap(true);heading->addWidget(title,1);
        referenceButton->setText("Open reference");referenceButton->setObjectName("openPredictionReference");heading->addWidget(referenceButton);
        closeButton->setText("×");closeButton->setToolTip("Close sample calculation");heading->addWidget(closeButton);layout->addLayout(heading);
        inputs->setFixedSize(578,340);inputs->backgroundColor=QColor(32,34,38);inputs->setAttribute(Qt::WA_TransparentForMouseEvents);layout->addWidget(inputs);
        calculationText->setTextFormat(Qt::PlainText);calculationText->setWordWrap(true);calculationText->setAlignment(Qt::AlignLeft|Qt::AlignTop);
        auto font=QFontDatabase::systemFont(QFontDatabase::FixedFont);font.setPixelSize(12);calculationText->setFont(font);layout->addWidget(calculationText);
        connect(closeButton,&QToolButton::clicked,this,[this]{if(closeRequested)closeRequested();});
        connect(referenceButton,&QToolButton::clicked,this,[this]{if(referenceRequested)referenceRequested();});
        hide();
    }
    void updateContentGeometry(){
        panel->ensurePolished();panel->layout()->invalidate();
        const int height=panel->layout()->totalHeightForWidth(panel->width());
        panel->resize(panel->width(),height>0?height:panel->sizeHint().height());panel->layout()->activate();
        setSceneRect(QRectF(panel->rect()));
    }
    QSize scaledSize(double scale){
        setTransform(QTransform::fromScale(scale,scale));
        return QSize(qCeil(sceneRect().width()*scale),qCeil(sceneRect().height()*scale));
    }
    void wheelEvent(QWheelEvent* event)override {
        if(zoomRequested)zoomRequested(mapToParent(event->position().toPoint()),std::pow(1.2,event->angleDelta().y()/120.));
        event->accept();
    }
    void resizeEvent(QResizeEvent* event)override {QGraphicsView::resizeEvent(event);horizontalScrollBar()->setValue(0);verticalScrollBar()->setValue(0);}
    void present(sqa::InterSampleAnalysis value,unsigned frame,unsigned component,QPoint sample,bool hex,QString limitation={}){
        analysis=std::move(value);const auto& a=*analysis;const auto& c=a.calculation;
        const QString name=QStringList{"Y","Cb","Cr"}.value(int(component));
        title->setText(QString("%1 (%2, %3) · L%4 / ref %5 · Frame %6").arg(name).arg(sample.x()).arg(sample.y()).arg(a.region.list).arg(a.region.referenceIndex).arg(frame));
        inputs->clear();inputs->hexNumbers=hex;inputs->offset=QPointF(15,25);inputs->scale=1.;
        inputs->show();
        const int tapCount = int(c.taps > 0 ? c.taps : 8);
        inputs->setFixedHeight(tapCount * 30 + 40);
        inputs->setFixedWidth(qMax(300, tapCount * 30 * 2 + 50));

        DetailMatrix m;m.label=QString(a.awp&&a.awp->available?"AWP candidate 0 · L0[%1] reference inputs":"L0[%1] reference inputs").arg(a.region.referenceIndex);m.block=QRect(a.anchorX-int(c.origin),a.anchorY-int(c.origin),tapCount,tapCount);m.position={};
        m.color=QColor(245,140,30);m.gridColor=QColor(50,80,120);
        for(auto v:c.inputs)m.values.append(v?std::optional<qint32>(*v):std::nullopt);
        for(bool used:c.used)m.used.append(used);
        inputs->matrices.append(std::move(m));

        DetailMatrix mL1;mL1.label=a.awp&&a.awp->available?QString("AWP candidate 1 · L0[%1] reference inputs").arg(a.awp->candidate1ReferenceIndex):QString("L1 reference inputs");
        const int candidate1TapCount=a.awp&&a.awp->available?int(a.awp->candidate1Calculation.taps):tapCount;
        mL1.block=a.awp&&a.awp->available
            ?QRect(a.awp->candidate1AnchorX-int(a.awp->candidate1Calculation.origin),a.awp->candidate1AnchorY-int(a.awp->candidate1Calculation.origin),candidate1TapCount,candidate1TapCount)
            :QRect(0,0,tapCount,tapCount);
        mL1.position=QPointF(tapCount*DetailScene::cell+15,0);mL1.color=a.awp&&a.awp->available?QColor(255,190,90):prediction_ui::l1;mL1.gridColor=QColor(40,65,95);
        if(a.awp&&a.awp->available){for(auto v:a.awp->candidate1Calculation.inputs)mL1.values.append(v?std::optional<qint32>(*v):std::nullopt);for(bool used:a.awp->candidate1Calculation.used)mL1.used.append(used);}
        else for(int i=0;i<tapCount*tapCount;++i)mL1.values.append(std::nullopt);
        inputs->matrices.append(std::move(mL1));
        inputs->update();

        auto numbers=[](const auto& values){QStringList out;for(auto v:values)out.append(QString::number(v));return out.join(", ");};

        auto optionalNumbers=[](const auto& values){QStringList out;for(const auto& value:values)out.append(value?QString::number(*value):"N/A");return out.join(", ");};
        const auto maximum=(1u<<c.bitDepth)-1;
        QString formula=QString("<span style='color:#f58c1e; font-size:14pt; font-weight:bold;'>%1</span><br><br>").arg(c.sum);
        if(c.dx && c.dy) {
            formula+=QString("Horizontal sums: %1<br>Horizontal intermediates = sums &gt;&gt; %2: %3<br>")
                .arg(optionalNumbers(c.horizontalSums)).arg(c.horizontalShift).arg(optionalNumbers(c.horizontalIntermediates));
        }
        formula+=QString("SVAC3 interpolation: sum=%1, rounding=%2, finalShift=%3<br>"
                         "before Clip3 = (sum + rounding) &gt;&gt; finalShift = %4<br>"
                         "pred[%5][%6] = Clip3(0, %7, %4) = %8<br><br>"
                         "MV (%9 luma sample): %10, %11 | Integer source: (%12, %13)<br>"
                         "Phase: H=%14/%16, V=%15/%16<br>"
                         "H coefficients: %17<br>V coefficients: %18")
            .arg(c.sum).arg(c.rounding).arg(c.finalShift).arg(c.beforeClip)
            .arg(sample.x()).arg(sample.y()).arg(maximum).arg(c.output)
            .arg(a.region.affine ? "1/16" : "1/4")
            .arg(a.region.motion.x).arg(a.region.motion.y)
            .arg(a.anchorX).arg(a.anchorY).arg(c.dx).arg(c.dy).arg(c.phases)
            .arg(numbers(c.horizontalCoefficients)).arg(numbers(c.verticalCoefficients));
        formula+=a.awp&&a.awp->available?"<br><br>Base interpolation output = "+QString::number(c.output):"<br><br>Base interpolation output";
        if(a.awp&&a.awp->available){
            const auto& other=a.awp->candidate1Calculation;
            const unsigned blended=(a.awp->candidate0*a.awp->weight0+a.awp->candidate1*a.awp->weight1+4)>>3;
            const QString stageName=a.usesPostFilter?"pre-filter prediction sample":"final decoded prediction sample";
            formula+=QString("<br><br>AWP candidate 1 base interpolation output = %1<br>AWP weights: candidate 0 = %2/8, candidate 1 = %3/8<br>Blend = (%4 × %2 + %1 × %3 + 4) >> 3 = %5<br>%6 = %7 (%8)")
                .arg(a.awp->candidate1).arg(a.awp->weight0).arg(a.awp->weight1).arg(a.awp->candidate0).arg(blended)
                .arg(stageName).arg(a.decodedPreFilterPrediction?QString::number(*a.decodedPreFilterPrediction):"Unavailable")
                .arg(a.decodedPreFilterPrediction?(a.awp->matchesDecodedPrediction?"matches":"MISMATCH"):"comparison unavailable");
            formula+=QString("<br>Candidate 1 MV: %1, %2 | Integer source: (%3, %4)<br>Phase: H=%5/%6, V=%7/%6<br>H coefficients: %8<br>V coefficients: %9")
                .arg(a.awp->candidate1Motion.x).arg(a.awp->candidate1Motion.y).arg(a.awp->candidate1AnchorX).arg(a.awp->candidate1AnchorY)
                .arg(other.dx).arg(other.phases).arg(other.dy).arg(numbers(other.horizontalCoefficients)).arg(numbers(other.verticalCoefficients));
        }else if(a.awp&&!a.awp->available&&a.awp->unavailableReason){
            formula+=QString("<br>%1").arg(QString::fromUtf8(a.awp->unavailableReason).toHtmlEscaped());
        }
        if(a.ipf&&a.ipf->available){
            const auto& f=*a.ipf;
            if(f.filterIndex==2)formula+=QString("<br><br>IPF index 2: input %1; top=%2, left=%3; coefficients (top,left,current)=(%4,%5,%6)<br>Clip3((%5×%3 + %4×%2 + %6×%1 + 32) >> 6) = %7")
                .arg(f.before).arg(f.sourceTop).arg(f.sourceLeft).arg(f.coefficientTop).arg(f.coefficientLeft).arg(f.coefficientCurrent).arg(f.after);
            else formula+=QString("<br><br>IPF index %1: input %2; top=%3, left=%4<br>predV=%5, predH=%6, predP1=(predV+predH+1)>>1=%7<br>Clip3((%2×5 + %7×3 + 4) >> 3) = %8")
                .arg(f.filterIndex).arg(f.before).arg(f.sourceTop).arg(f.sourceLeft).arg(f.predVertical).arg(f.predHorizontal).arg(f.predCombined).arg(f.after);
            formula+=QString("<br>IPF top boundary: %1<br>IPF left boundary: %2").arg(numbers(f.above)).arg(numbers(f.left));
        }
        if(a.ipc&&a.ipc->available){
            const auto& f=*a.ipc;QString expression;
            if(component==0)expression=QString("Clip3((%1×%2 >> %3) + %4) = %5").arg(f.a).arg(f.before).arg(f.shift).arg(f.b).arg(f.after);
            else if(f.a==0)expression=QString("Clip3(b=%1) = %2").arg(f.b).arg(f.after);
            else expression=QString("chroma path leaves sample unchanged = %1").arg(f.after);
            formula+=QString("<br><br>IPC index %1: a=%2, b=%3, shift=%4; input=%5<br>%6<br>IPC top boundary: %7<br>IPC left boundary: %8")
                .arg(f.filterIndex).arg(f.a).arg(f.b).arg(f.shift).arg(f.before).arg(expression).arg(numbers(f.above)).arg(numbers(f.left));
        }
        if(a.postFilterStagesAvailable&&a.matchesDecodedPrediction&&(a.ipf||a.ipc))
            formula+=QString("<br>Recomputed post-filter sample = %1 (matches final decoded Prediction)").arg(a.finalCalculatedPrediction);
        if(!a.awp && !a.matchesDecodedPrediction && !a.postFilterStagesAvailable) {
            const int difference=int(a.decodedPrediction)-int(c.output);
            formula += QString("Final decoded prediction sample = %1 (difference from base interpolation: %2)")
                .arg(a.decodedPrediction).arg(difference);
        }
        if(!limitation.isEmpty())formula+=QString("<br>%1").arg(limitation.toHtmlEscaped());

        calculationText->setTextFormat(Qt::RichText);
        calculationText->setText(formula);
        referenceButton->setEnabled(true);
        updateContentGeometry();
    }
    void presentError(QString message){analysis.reset();inputs->clear();inputs->hide();title->setText("Prediction calculation unavailable");calculationText->setText(message);referenceButton->setEnabled(false);updateContentGeometry();}
};
