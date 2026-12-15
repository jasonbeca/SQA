#include "core/deblocking_edge_summary.h"
#include "canvas.h"
#include "canvas_renderers.h"
#include "core/filter_sample_comparison.h"
#include "core/inter_prediction.h"
#include <QtWidgets>
#include <cmath>
#include <algorithm>

    QImage Canvas::extractComponentImage(const QImage& src, const QString& comp) const {
        if(comp == "YUV" || comp.isEmpty()) return src;
        QImage out(src.size(), QImage::Format_RGB32);
        const int w = src.width(), h = src.height();
        for(int y = 0; y < h; ++y) {
            const QRgb* srcLine = reinterpret_cast<const QRgb*>(src.constScanLine(y));
            QRgb* dstLine = reinterpret_cast<QRgb*>(out.scanLine(y));
            for(int x = 0; x < w; ++x) {
                const QRgb rgb = srcLine[x];
                const int r = qRed(rgb), g = qGreen(rgb), b = qBlue(rgb);
                if(comp == "Y") {
                    const int yVal = qBound(0, (77 * r + 150 * g + 29 * b + 128) >> 8, 255);
                    dstLine[x] = qRgb(yVal, yVal, yVal);
                } else if(comp == "Cb") {
                    const int cbVal = qBound(0, 128 + ((-43 * r - 85 * g + 128 * b + 128) >> 8), 255);
                    dstLine[x] = qRgb(cbVal, cbVal, cbVal);
                } else if(comp == "Cr") {
                    const int crVal = qBound(0, 128 + ((128 * r - 107 * g - 21 * b + 128) >> 8), 255);
                    dstLine[x] = qRgb(crVal, crVal, crVal);
                } else {
                    dstLine[x] = rgb;
                }
            }
        }
        return out;
    }

    void Canvas::setPlaying(bool playing) {
        if(playAction) {
            playAction->setText(playing ? "■" : "▶");
            playAction->setToolTip(playing ? "Stop playback" : "Start playback");
        }
    }

    QString Canvas::number(int n) const {return hexNumbers?(n<0?"-"+QString::number(-n,16):QString::number(n,16)):QString::number(n);}

    bool Canvas::layer(const QString& name) const {return showInfo && layers.value(name);}

    void Canvas::rebuildInfoMenu(){
        infoMenu->clear();infoMenu->addSection("SVAC: "+mode);
        QStringList names={"Picture Boundary","Tile Grid","Slice Grid","Block Grid","Block Split Grid"};
        if(mode=="YUV")names.removeAll("Slice Grid");
        if(mode=="Simple Motion")names.removeAll("Tile Grid");
        if(mode=="Prediction" || mode=="Ref" || mode=="Transform" || mode=="CodingFlow" || mode=="Reconstruction" || mode=="SAO Filter" || mode=="Adaptive Filter")names<<"Block Info";
        if(mode=="Prediction" || mode=="Ref" || mode=="Simple Motion")names<<"MV";
        names<<"Pixel Grid";
        for(const auto& name:names){
            auto* row=new QWidgetAction(infoMenu);auto* check=new QCheckBox(name,infoMenu);check->setChecked(layers.value(name));
            check->setContentsMargins(12,3,12,3);row->setDefaultWidget(check);infoMenu->addAction(row);
            connect(check,&QCheckBox::toggled,this,[this,name](bool on){layers[name]=on;update();});
        }
    }

    void Canvas::fitPicture(){zoom=1.0;pan={};panning=false;leftDragging=false;lastHoverPt.reset();unsetCursor();update();}

    QRect Canvas::imageViewport() const {return rect().adjusted(0,40,0,0);}

    void Canvas::zoomAt(const QPoint& anchor,double factor){
        const auto before=pictureRect();if(before.isEmpty() || detailVisible)return;
        const double u=double(anchor.x()-before.x())/before.width(),v=double(anchor.y()-before.y())/before.height();
        zoom=std::clamp(zoom*factor,0.05,64.0);
        const auto after=pictureRect();
        lastHoverPt.reset();
        pan+=QPoint(qRound(anchor.x()-after.x()-u*after.width()),qRound(anchor.y()-after.y()-v*after.height()));update();
    }

Canvas::Canvas(QWidget* parent):QWidget(parent) {
        setObjectName("pictureCanvas");setMinimumSize(400,250);setMouseTracking(true);setFocusPolicy(Qt::StrongFocus);
        details->hide();details->returnRequested=[this]{closeDetails();};
        details->sampleClicked=[this](auto hit){
            if(hit && activePredictionSampleHit && activePredictionSampleHit->matrix == hit->matrix && activePredictionSampleHit->point == hit->point){
                closeInterpolationPopup();
                details->selectedSample.reset();
                return;
            }
            details->selectedSample=hit;
            details->update();
            activatePredictionSample(hit);
        };
        details->sampleHovered=[this](auto hit){
            if(!detailVisible || mode!="Prediction")return;
            if(hit){
                activatePredictionSample(hit);
            }else{
                const auto localPos=details->mapFromGlobal(QCursor::pos());
                if(!interpolationPopup->geometry().contains(localPos)){
                    closeInterpolationPopup();
                }
            }
        };
        details->viewChanged=[this]{positionInterpolationPopup();update();};
        interpolationPopup->zoomRequested=[this](QPointF anchor,double factor){details->zoomAt(anchor,factor);};
        interpolationPopup->closeRequested=[this]{closeInterpolationPopup();};
        interpolationPopup->referenceRequested=[this]{
            if(!interpolationReference || !interpolationPopup->analysis || !referenceRequested)return;
            const auto component=details->selectedSample?details->matrices[details->selectedSample->matrix].sampleComponent:0;
            const auto& analysis=*interpolationPopup->analysis;
            const int multiplier=component?2:1;
            const QPoint point(qBound(0,analysis.anchorX*multiplier,int(interpolationReference->y.width())-1),qBound(0,analysis.anchorY*multiplier,int(interpolationReference->y.height())-1));
            referenceRequested(interpolationReference,point);
        };
        stages->addTab("Main");stages->addTab("Levels");stages->addTab("Coeffs");stages->addTab("Residuals");stages->hide();
        connect(stages,&QTabBar::currentChanged,this,[this]{if(detailVisible)openDetails();});
        controls->setObjectName("canvasControls");controls->setIconSize(QSize(12,12));
        controls->setStyleSheet("QToolBar { background: #eeeeee; spacing: 0px; } QToolButton { color: #252525; padding: 1px 3px; border: 0; } QToolButton:checked { background: #c7e5ff; } QToolButton:disabled { color: #999999; }");
        auto* exportBtn = new QToolButton(controls);
        exportBtn->setText("≡");
        exportBtn->setToolTip("Export options");
        exportBtn->setPopupMode(QToolButton::InstantPopup);
        auto* exportMenu = new QMenu(exportBtn);
        exportMenu->addAction("Export to image", this, [this]{ exportToImage(); });
        exportMenu->addAction("Export to non-scaled image", this, [this]{ exportToNonScaledImage(); });
        exportMenu->addAction("Export to SVG", this, [this]{ exportToSvg(); });
        exportMenu->addAction("Export block syntax", this, [this]{ exportBlockSyntax(); });
        exportBtn->setMenu(exportMenu);
        controls->addWidget(exportBtn);

        fsAction = controls->addAction("FS");
        fsAction->setCheckable(true);
        fsAction->setObjectName("fsToggle");
        fsAction->setToolTip("Toggle full screen canvas inside window");
        connect(fsAction, &QAction::toggled, this, [this](bool on){
            if(fullScreenRequested) fullScreenRequested(on);
        });

        controls->addAction("−",this,[this]{if(detailVisible)details->zoomAt(details->rect().center(),.8);else zoomAt(pictureRect().center(),.8);});
        controls->addAction("+",this,[this]{if(detailVisible)details->zoomAt(details->rect().center(),1.25);else zoomAt(pictureRect().center(),1.25);});
        controls->addAction("R",this,[this]{if(detailVisible)details->fitContent();else fitPicture();});
        auto* component=new QToolButton;component->setText("YUV");component->setPopupMode(QToolButton::InstantPopup);auto* componentMenu=new QMenu(component);
        for(const auto& name:QStringList{"YUV","Y","Cb","Cr"}){
            auto* a=componentMenu->addAction(name);
            connect(a,&QAction::triggered,this,[this,component,name]{
                selectedComponent=name;
                component->setText(name);
                update();
            });
        }
        component->setMenu(componentMenu);pictureOnlyControls.append(controls->addWidget(component));component->setObjectName("componentSelector");
        auto* pic=controls->addAction("Pic");pic->setCheckable(true);pic->setChecked(true);connect(pic,&QAction::toggled,this,[this](bool on){showPicture=on;update();});
        pic->setObjectName("showPicture");
        auto* info=controls->addAction("Info");info->setCheckable(true);info->setChecked(true);connect(info,&QAction::toggled,this,[this](bool on){showInfo=on;update();});
        pictureAction=pic;infoAction=info;info->setObjectName("showInfo");
        pictureOnlyControls.append(pic);pictureOnlyControls.append(info);
        connect(pic,&QAction::toggled,this,[this](bool on){if(!on && !showInfo)infoAction->setChecked(true);});
        connect(info,&QAction::toggled,this,[this](bool on){if(!on && !showPicture)pictureAction->setChecked(true);});
        auto* infoButton=qobject_cast<QToolButton*>(controls->widgetForAction(info));infoButton->setMenu(infoMenu);infoButton->setPopupMode(QToolButton::MenuButtonPopup);rebuildInfoMenu();

        transformTreeTabBar = new QTabBar(controls);
        transformTreeTabBar->setObjectName("transformTreeTabBar");
        transformTreeTabBar->addTab("LC");
        transformTreeTabBar->addTab("L");
        transformTreeTabBar->addTab("C");
        transformTreeTabBar->setTabToolTip(0, "LC: Show all blocks (overview) with YUV silkscreen");
        transformTreeTabBar->setTabToolTip(1, "L: Show L blocks with Y silkscreen");
        transformTreeTabBar->setTabToolTip(2, "C: Show C blocks with C silkscreen");
        transformTreeTabBar->setStyleSheet(
            "QTabBar { background: transparent; } "
            "QTabBar::tab { background: #e0e0e0; color: #202020; padding: 2px 8px; font-size: 11px; border: 1px solid #b0b0b0; margin-top: 1px; } "
            "QTabBar::tab:selected { background: #c7e5ff; font-weight: bold; border-color: #3b82f6; } "
            "QTabBar::tab:hover:!selected { background: #eaeaea; }"
        );
        connect(transformTreeTabBar, &QTabBar::currentChanged, this, [this](int idx){
            transformTreeFilter = static_cast<TransformTreeFilter>(idx);
            if(selectedPixel && pixelSelected) {
                pixelSelected(*selectedPixel);
            }
            update();
        });
        transformTreeAction = controls->addWidget(transformTreeTabBar);
        transformTreeAction->setVisible(mode == "Transform" && !detailVisible);

        auto* detail=controls->addAction("Details");detail->setCheckable(true);connect(detail,&QAction::triggered,this,[this]{if(detailVisible)closeDetails();else if(!openDetails())detailAction->setChecked(false);});
        detailAction=detail;
        referenceBack=controls->addAction("Back",this,[this]{auto back=returnToPrediction;if(back)back();});
        referenceBack->setObjectName("returnToPrediction");referenceBack->setToolTip("Return to the prediction sample");referenceBack->setVisible(false);
        auto* hex=controls->addAction("H");hex->setObjectName("mainHex");connect(hex,&QAction::triggered,this,[this,hex]{hexNumbers=!hexNumbers;details->hexNumbers=hexNumbers;interpolationPopup->inputs->hexNumbers=hexNumbers;interpolationPopup->inputs->update();details->update();hex->setText(hexNumbers?"D":"H");update();});
        hex->setShortcuts({QKeySequence("H"),QKeySequence("D")});hex->setToolTip("Hexadecimal / decimal (H or D)");
        controls->addAction("Δ")->setEnabled(false);
        auto* go=controls->addAction("Go",this,[this]{
            QDialog dlg(this);
            dlg.setWindowTitle("Goto block");
            dlg.setWindowFlags(dlg.windowFlags() & ~Qt::WindowContextHelpButtonHint);
            auto* mainLayout = new QVBoxLayout(&dlg);
            mainLayout->setContentsMargins(14, 12, 14, 12);
            mainLayout->setSpacing(10);

            auto* inputLayout = new QHBoxLayout;
            inputLayout->setSpacing(6);
            auto* label = new QLabel("Find block by pixel:", &dlg);
            auto* spinX = new QSpinBox(&dlg);
            auto* spinY = new QSpinBox(&dlg);

            const auto* img = activeImage();
            const int maxX = (img && !img->isNull()) ? qMax(0, img->width() - 1) : 8192;
            const int maxY = (img && !img->isNull()) ? qMax(0, img->height() - 1) : 8192;
            spinX->setRange(0, maxX);
            spinY->setRange(0, maxY);
            if(selectedPixel) {
                spinX->setValue(qBound(0, selectedPixel->x(), maxX));
                spinY->setValue(qBound(0, selectedPixel->y(), maxY));
            } else {
                spinX->setValue(0);
                spinY->setValue(0);
            }
            spinX->setFixedWidth(64);
            spinY->setFixedWidth(64);

            inputLayout->addWidget(label);
            inputLayout->addWidget(spinX);
            inputLayout->addWidget(spinY);
            mainLayout->addLayout(inputLayout);

            auto* btnLayout = new QHBoxLayout;
            btnLayout->setSpacing(10);
            auto* okBtn = new QPushButton("OK", &dlg);
            auto* cancelBtn = new QPushButton("Cancel", &dlg);
            okBtn->setDefault(true);
            btnLayout->addWidget(okBtn);
            btnLayout->addWidget(cancelBtn);
            mainLayout->addLayout(btnLayout);

            connect(okBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
            connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);

            if(dlg.exec() == QDialog::Accepted) {
                const QPoint pt(spinX->value(), spinY->value());
                if(pixelSelected) {
                    cycleSelection = false;
                    pixelSelected(pt);
                }
            }
        });
        go->setObjectName("goToPicture");pictureOnlyControls.append(go);
        const QStringList nav={"|◀","◀◀","▶","▶▶","▶|"};
        for(int i=0;i<nav.size();++i){
            auto* a=controls->addAction(nav[i],this,[this,i]{if(navigate)navigate(-i-1);});
            if(i==2)playAction=a;
        }
        modeButton=new QToolButton(this);
        modeButton->setObjectName("bottomModeSelector");
        modeButton->setText(mode);
        modeButton->setPopupMode(QToolButton::InstantPopup);
        auto* bottomModeMenu=new QMenu(modeButton);
        const QStringList mNames={"CodingFlow","Prediction","Ref","Transform","Reconstruction","Loop Filter","SAO Filter","Adaptive Filter","YUV","Info Overlays","Simple Motion"};
        for(const auto& name:mNames){
            auto* a=bottomModeMenu->addAction(name);
            connect(a,&QAction::triggered,this,[this,name]{if(modeRequested)modeRequested(name);});
        }
        modeButton->setMenu(bottomModeMenu);
        controls->addWidget(modeButton);
    }

    void Canvas::closeInterpolationPopup(){
        interpolationPopup->hide();
        interpolationPopup->analysis.reset();
        interpolationReference.reset();
        activePredictionSampleHit.reset();
        details->selectedSample.reset();
        details->update();
    }

    void Canvas::positionInterpolationPopup(){
        if(!interpolationPopup->isVisible() || !activePredictionSampleHit)return;
        const auto anchor=details->samplePosition(*activePredictionSampleHit).toPoint();
        const auto desired=interpolationPopup->scaledSize(details->scale);
        const int w=qMin(desired.width(),qMax(1,details->width()-20)),h=qMin(desired.height(),qMax(1,details->height()-20));
        int x=anchor.x()-w/2,y=anchor.y()-h-20;
        if(y<10)y=anchor.y()+20;
        if(y+h>details->height()-10){y=qBound(10,anchor.y()-h/2,qMax(10,details->height()-h-10));x=anchor.x()+20;if(x+w>details->width()-10)x=anchor.x()-w-20;}
        interpolationPopup->setGeometry(qBound(10,x,qMax(10,details->width()-w-10)),qBound(10,y,qMax(10,details->height()-h-10)),w,h);
        interpolationPopup->raise();
    }

    void Canvas::activatePredictionSample(std::optional<DetailScene::SampleHit> hit){
        if(!hit || mode!="Prediction"){closeInterpolationPopup();return;}
        if(hit->matrix<0 || hit->matrix>=details->matrices.size())return;
        if(!details->matrices[hit->matrix].interInterpolation){closeInterpolationPopup();return;}
        const int component=details->matrices[hit->matrix].sampleComponent;
        if(component<0 || component>2)return;
        activePredictionSampleHit=hit;
        details->selectedSample=hit;
        try{
            const int divisor=component?2:1;const auto lumaPoint=hit->point*divisor;
            const auto leaf=std::find_if(interLeaves.begin(),interLeaves.end(),[&](const auto& l){return QRect(l.geometry.x,l.geometry.y,l.geometry.width,l.geometry.height).contains(lumaPoint);});
            const sqa::InterPredictedBlock* prediction=nullptr;QPoint predictionOrigin;
            if(component){
                const auto& owners=chromaBlocks[component-1];
                const auto owner=std::find_if(owners.begin(),owners.end(),[&](const auto& b){return b.geometry.contains(hit->point);});
                if(owner!=owners.end() && owner->independentInterPrediction){prediction=&*owner->independentInterPrediction;predictionOrigin=owner->geometry.topLeft();}
            }
            if(!prediction && leaf!=interLeaves.end() && (component==0 || !leaf->prediction.lumaOnly)){
                prediction=&leaf->prediction;predictionOrigin=QPoint(leaf->geometry.x/divisor,leaf->geometry.y/divisor);
            }
            if(!prediction)throw std::runtime_error("Decoded inter prediction owner is unavailable");
            const unsigned x=unsigned(hit->point.x()-predictionOrigin.x()),y=unsigned(hit->point.y()-predictionOrigin.y());
            const auto& region=sqa::interPredictionRegion(*prediction,unsigned(component),x,y);
            if(region.list>=predictionReferences.size() || region.referenceIndex>=predictionReferences[region.list].size() || !predictionReferences[region.list][region.referenceIndex])throw std::runtime_error("Decoded filtered reference is unavailable");
            interpolationReference=predictionReferences[region.list][region.referenceIndex];const auto& ref=*interpolationReference;
            sqa::ReferencePictureSamples detailReferences;
            for(const auto& frame:predictionReferences[0]) {
                sqa::ReferencePictureSamples samples;
                if(frame){samples.y=&frame->y;samples.u=&frame->u;samples.v=&frame->v;samples.stage=sqa::ReferenceSampleStage::Filtered;samples.intraPicture=frame->codingType==1;}
                detailReferences.list0.push_back(samples);
            }
            auto analysis=sqa::analyzeInterSample(*prediction,unsigned(component),x,y,detailReferences);
            QString limitation;
            if(prediction->awp && analysis.awp && !analysis.awp->available)
                limitation=QString("AWP candidate sample calculation unavailable: %1").arg(QString::fromUtf8(analysis.awp->unavailableReason?analysis.awp->unavailableReason:"candidate data unavailable"));
            QString statusNote;
            switch(sqa::interSampleMatchStatus(analysis)){
            case sqa::InterSampleMatchStatus::BaseUnavailable:statusNote="Interpolation comparison unavailable: retained pre-filter prediction or AWP candidate data is missing.";break;
            case sqa::InterSampleMatchStatus::BaseMismatch:statusNote="MISMATCH: calculated interpolation/AWP differs from the retained pre-filter prediction sample.";break;
            case sqa::InterSampleMatchStatus::PostUnavailable:statusNote="Inter Prediction Filter/Correction stage inputs are unavailable for this sample.";break;
            case sqa::InterSampleMatchStatus::FinalMismatch:statusNote="MISMATCH: recomputed final sample differs from decoded Prediction.";break;
            case sqa::InterSampleMatchStatus::Matched:break;
            }
            if(!statusNote.isEmpty()){if(!limitation.isEmpty())limitation+=" ";limitation+=statusNote;}
            interpolationPopup->present(std::move(analysis),ref.frameIndex,unsigned(component),hit->point,hexNumbers,limitation);
        }catch(const std::exception& e){interpolationReference.reset();interpolationPopup->presentError(QString::fromUtf8(e.what()));}
        interpolationPopup->show();positionInterpolationPopup();details->update();
    }

    void Canvas::updateDetailControls(){for(auto* action:pictureOnlyControls)action->setEnabled(!detailVisible);}

    bool Canvas::isInterPixel(const QPoint& point) const {
        return std::any_of(interLeaves.begin(), interLeaves.end(), [&](const auto& l) {
            const auto& g = l.geometry;
            return QRect(int(g.x), int(g.y), int(g.width), int(g.height)).contains(point);
        });
    }

    void Canvas::updateDetailActionEnabled() {
        if(!detailAction) return;
        if(mode=="Simple Motion" || mode=="Info Overlays" || mode=="CodingFlow") {
            detailAction->setEnabled(false);
            return;
        }
        if(mode=="Ref") {
            const bool enabled = !interLeaves.empty() && (!selectedPixel || isInterPixel(*selectedPixel));
            detailAction->setEnabled(enabled);
            return;
        }
        detailAction->setEnabled(true);
    }

    void Canvas::closeDetails() {closeInterpolationPopup();detailVisible=false;updateDetailControls();if(detailAction)detailAction->setChecked(false);details->hide();stages->hide();if(transformTreeAction)transformTreeAction->setVisible(mode=="Transform");update();}

    QRect Canvas::predictionRegion(const DecodedBlockView& block) const {
        if(selectedPixel){
            for(const auto& pb:block.predictionBlocks){
                const QRect r(int(pb.x),int(pb.y),int(pb.width),int(pb.height));
                if(r.contains(*selectedPixel))return r;
            }
            for(const auto& inter:interLeaves){
                if(inter.geometry.x == unsigned(block.geometry.x()) && inter.geometry.y == unsigned(block.geometry.y()) &&
                   inter.geometry.width == unsigned(block.geometry.width()) && inter.geometry.height == unsigned(block.geometry.height())){
                    const auto region=interPredictionRegionAt(inter,*selectedPixel);
                    if(region.isValid())return region;
                }
            }
        }
        return block.geometry;
    }

    bool Canvas::openDetails() {
        if(!selectedPixel || !selectedBlock) return false;
        if(!(mode=="Prediction" || mode=="Ref" || mode=="Transform" || mode=="Reconstruction" || mode=="Loop Filter" || mode=="SAO Filter" || mode=="Adaptive Filter" || mode=="YUV"))return false;
        closeInterpolationPopup();details->clear();

        if(mode == "Ref") {
            const auto inter = std::find_if(interLeaves.begin(), interLeaves.end(), [&](const auto& l) {
                const auto& g = l.geometry;
                return QRect(int(g.x), int(g.y), int(g.width), int(g.height)).contains(*selectedPixel);
            });
            if(inter == interLeaves.end()) return false;

            const auto& g = inter->geometry;
            const QRect cuRect(int(g.x), int(g.y), int(g.width), int(g.height));
            const bool hasSubblocks = interPredictionHasSubblocks(*inter);
            QRect subBlockRegion = cuRect;
            if(hasSubblocks) {
                const auto region = interPredictionRegionAt(*inter, *selectedPixel);
                if(region.isValid()) subBlockRegion = region;
            }
            if(hasSubblocks && subBlockRegion != cuRect) {
                details->title = QString("Ref subblock (%1, %2) %3x%4 [CU (%5, %6) %7x%8] details")
                    .arg(subBlockRegion.x()).arg(subBlockRegion.y())
                    .arg(subBlockRegion.width()).arg(subBlockRegion.height())
                    .arg(cuRect.x()).arg(cuRect.y()).arg(cuRect.width()).arg(cuRect.height());
            } else {
                details->title = QString("Ref block (%1, %2) %3x%4 details")
                    .arg(subBlockRegion.x()).arg(subBlockRegion.y())
                    .arg(subBlockRegion.width()).arg(subBlockRegion.height());
            }

            std::array<sqa::ReferenceComponentSource, 3> sources;
            sources[0].block = &inter->prediction;
            sources[0].localRegion = QRect(
                subBlockRegion.x() - cuRect.x(),
                subBlockRegion.y() - cuRect.y(),
                subBlockRegion.width(),
                subBlockRegion.height()
            );
            const QPoint chromaPt(selectedPixel->x() / 2, selectedPixel->y() / 2);
            for(unsigned c = 1; c < 3; ++c) {
                const auto& owners = chromaBlocks[c - 1];
                const auto owner = std::find_if(owners.begin(), owners.end(), [&](const auto& b) {
                    return b.geometry.contains(chromaPt);
                });
                if(owner != owners.end() && owner->independentInterPrediction) {
                    sources[c].block = &*owner->independentInterPrediction;
                    sources[c].localRegion = QRect(0, 0, owner->geometry.width(), owner->geometry.height());
                } else if(!inter->prediction.lumaOnly) {
                    sources[c].block = &inter->prediction;
                    sources[c].localRegion = QRect(
                        (subBlockRegion.x() - cuRect.x()) / 2,
                        (subBlockRegion.y() - cuRect.y()) / 2,
                        std::max(1, subBlockRegion.width() / 2),
                        std::max(1, subBlockRegion.height() / 2)
                    );
                } else {
                    sources[c].separateChromaIntra = true;
                }
            }

            std::optional<std::array<unsigned, 2>> awpWeights;
            if(inter->prediction.awp) {
                const auto& awpInfo = *inter->prediction.awp;
                const unsigned localX = unsigned(std::max(0, subBlockRegion.x() - cuRect.x()));
                const unsigned localY = unsigned(std::max(0, subBlockRegion.y() - cuRect.y()));
                const unsigned w0 = sqa::awpWeightAt(g.width, g.height, awpInfo.index, awpInfo.isPSlice, awpInfo.refine, localX, localY);
                awpWeights = std::array<unsigned, 2>{w0, 8u - w0};
            }

            const auto rows = sqa::collectReferenceDirectionRows(sources, predictionReferences, awpWeights);
            if(rows.empty()) {
                DetailMatrix missing;
                missing.label = QStringLiteral("Reference samples unavailable");
                missing.block = subBlockRegion;
                missing.position = QPointF(0, 0);
                missing.color = prediction_ui::inter;
                missing.gridColor = QColor(93, 93, 157);
                missing.note = QStringLiteral("No motion-compensation reference region was recorded for this inter block.");
                missing.noteWidth = 420.0;
                details->matrices.append(std::move(missing));
            } else {
                double ypos = 36.0;
                for(const auto& row : rows) {
                    double xpos = 0.0;
                    double rowMaxHeight = 0.0;
                    bool firstInRow = true;
                    for(unsigned c = 0; c < 3; ++c) {
                        if(!row.components[c]) continue;
                        auto matrix = sqa::makeReferenceDetailMatrix(*row.components[c], QPointF(xpos, ypos));
                        if(firstInRow) {
                            matrix.headerText = row.title;
                            matrix.headerColor = sqa::referenceDirectionColor(row.list);
                            firstInRow = false;
                        }
                        const double labelW = double(matrix.label.size()) * 9.0 + 24.0;
                        const double matW = qMax(qMax(double(matrix.block.width()) * DetailScene::cell, matrix.noteWidth), labelW);
                        const double matH = double(matrix.block.height()) * DetailScene::cell + 190.0;
                        details->matrices.append(std::move(matrix));
                        xpos += matW + 70.0;
                        rowMaxHeight = qMax(rowMaxHeight, matH);
                    }
                    if(rowMaxHeight > 0.0) {
                        ypos += rowMaxHeight + 80.0;
                    }
                }
            }

            const QString key = QString("Ref/%1/%2/%3/%4")
                .arg(subBlockRegion.x()).arg(subBlockRegion.y())
                .arg(subBlockRegion.width()).arg(subBlockRegion.height());
            detailVisible = true;
            updateDetailControls();
            detailAction->setChecked(true);
            layoutDetails();
            if(key != detailKey) details->fitContent();
            detailKey = key;
            details->show();
            stages->hide();
            if(transformTreeAction) transformTreeAction->setVisible(false);
            update();
            return true;
        }
        bool tuHasSec = false;
        const auto inter=std::find_if(interLeaves.begin(),interLeaves.end(),[&](const auto& l){const auto& g=l.geometry;return QRect(g.x,g.y,g.width,g.height).contains(*selectedPixel);});
        const bool interPrediction=mode=="Prediction" && inter!=interLeaves.end();
        const bool hasSubblocks=interPrediction && interPredictionHasSubblocks(*inter);
        QRect subBlockRegion = *selectedBlock;
        if(hasSubblocks && selectedPixel){
            const auto region=interPredictionRegionAt(*inter,*selectedPixel);
            if(region.isValid())subBlockRegion=region;
        }
        const int dispX = (interPrediction && hasSubblocks) ? subBlockRegion.x() : selectedBlock->x();
        const int dispY = (interPrediction && hasSubblocks) ? subBlockRegion.y() : selectedBlock->y();
        if(mode=="Loop Filter") {
            details->title = QString("Loop Filter block (%1, %2) details").arg(dispX).arg(dispY);
        } else if(mode=="SAO Filter") {
            details->title = QString("SAO Filter block (%1, %2) details").arg(dispX).arg(dispY);
        } else if(mode=="Adaptive Filter") {
            details->title = QString("Selected FB (%1, %2) Adaptation details").arg(dispX).arg(dispY);
        } else if(mode=="Transform") {
            details->title = QString("Selected TU (%1, %2) details").arg(dispX).arg(dispY);
            const int startComp = (transformTreeFilter == TransformTreeFilter::C) ? 1 : 0;
            const int endComp = (transformTreeFilter == TransformTreeFilter::L) ? 1 : 3;
            for(int c = startComp; c < endComp; ++c) {
                const auto pt = c ? QPoint(selectedPixel->x() / 2, selectedPixel->y() / 2) : *selectedPixel;
                const auto it = std::find_if(transforms.begin(), transforms.end(), [&](const auto& b){
                    if(b.component != unsigned(c)) return false;
                    if(b.geometry.contains(pt)) return true;
                    if(selectedBlock) {
                        const QRect lumaGeom = c ? QRect(b.geometry.x()*2, b.geometry.y()*2, b.geometry.width()*2, b.geometry.height()*2) : b.geometry;
                        return selectedBlock->contains(lumaGeom.topLeft());
                    }
                    return false;
                });
                if(it != transforms.end() && it->hasSecondaryTransform) {
                    tuHasSec = true;
                    break;
                }
            }
            const QStringList tNames = tuHasSec ? QStringList{"Main", "Levels", "Coeffs", "Sec Trans", "Residuals"} : QStringList{"Main", "Levels", "Coeffs", "Residuals"};
            if(stages->count() != tNames.size()) {
                const int cur = stages->currentIndex();
                QSignalBlocker blocker(stages);
                while(stages->count() > 0) stages->removeTab(0);
                for(const auto& tn : tNames) stages->addTab(tn);
                if(cur < stages->count()) stages->setCurrentIndex(cur);
                else stages->setCurrentIndex(0);
            }
        } else {
            details->title = QString("%1 block (%2, %3) details").arg(mode).arg(dispX).arg(dispY);
        }
        const QColor color=interPrediction?prediction_ui::inter:mode=="Prediction"?QColor(95,170,90):mode=="Transform"?QColor(190,190,70):QColor(150,150,210);
        const int startComp = (mode == "Transform" && transformTreeFilter == TransformTreeFilter::C) ? 1 : 0;
        const int endComp = (mode == "Transform" && transformTreeFilter == TransformTreeFilter::L) ? 1 : 3;
        double xpos=0;
        for(int component=startComp;component<endComp;++component){
            const QString name=QStringList{"Y","Cb","Cr"}[component];
            const auto& owners=component?chromaBlocks[component-1]:blocks;
            const auto point=component?QPoint(selectedPixel->x()/2,selectedPixel->y()/2):*selectedPixel;
            const auto owner=std::find_if(owners.begin(),owners.end(),[&](const auto& b){return b.geometry.contains(point);});
            const bool componentInterPrediction=(interPrediction && (component==0 || !inter->prediction.lumaOnly)) || (owner!=owners.end() && owner->independentInterPrediction.has_value());
            QRect region=*selectedBlock;
            if(componentInterPrediction && hasSubblocks && (component==0 || !inter->prediction.lumaOnly)){
                if(component==0) region = subBlockRegion;
                else region = QRect(subBlockRegion.x()/2, subBlockRegion.y()/2,
                                    std::max(1, subBlockRegion.width()/2), std::max(1, subBlockRegion.height()/2));
            } else if(component){
                if(owner!=owners.end() && owner->geometry.width()>=4 && owner->geometry.height()>=4){
                    region=owner->geometry;
                } else {
                    QRect chromaRegion(selectedBlock->x()/2, selectedBlock->y()/2, std::max(4, selectedBlock->width()/2), std::max(4, selectedBlock->height()/2));
                    for(const auto& n : codingNodes){
                        if(n.width>=16 && n.height>=16 && QRect(n.x,n.y,n.width,n.height).contains(*selectedBlock)){
                            chromaRegion = QRect(n.x/2, n.y/2, n.width/2, n.height/2);
                            break;
                        }
                    }
                    region = chromaRegion;
                }
            } else {
                if(owner!=owners.end()) {
                    region=owner->geometry;
                    if(mode=="Prediction" && component==0) region=predictionRegion(*owner);
                }
            }
            const TransformBlockView* transform=nullptr;
            if(mode=="Transform"){
                const auto t=std::find_if(transforms.begin(),transforms.end(),[&](const auto& b){return b.component==unsigned(component) && b.geometry.contains(point);});
                if(t!=transforms.end()){transform=&*t;region=t->geometry;}
            }
            auto append=[&](QString label,QRect geometry,QPointF position,const std::vector<std::int32_t>& values,QString note={}){
                DetailMatrix m;m.label=label+QString(" (%1, %2)").arg(geometry.x()).arg(geometry.y());m.block=geometry;m.position=position;m.color=color;m.note=note;
                if(mode=="Prediction") m.fillMode=DetailMatrix::FillMode::Prediction;
                else if(mode=="Transform") m.fillMode=DetailMatrix::FillMode::Transform;
                else if(mode=="Reconstruction" || mode=="YUV") m.fillMode=DetailMatrix::FillMode::Reconstruction;
                m.gridColor=QColor(93,93,157);
                for(auto value:values)m.values.append(value);
                details->matrices.append(std::move(m));
            };
            auto appendOptional=[&](QString label,QRect geometry,QPointF position,
                                    const QVector<std::optional<qint32>>& values,QString note={}){
                DetailMatrix m;m.label=label+QString(" (%1, %2)").arg(geometry.x()).arg(geometry.y());m.block=geometry;m.position=position;m.color=color;m.note=note;
                if(mode=="Reconstruction" || mode=="Loop Filter" || mode=="YUV")m.fillMode=DetailMatrix::FillMode::Reconstruction;
                m.gridColor=QColor(93,93,157);m.values=values;details->matrices.append(std::move(m));
            };
            if(mode=="YUV"){
                const QString note = referenceView
                    ? QString("Filtered reference · Frame %1").arg(referenceView->frameIndex)
                    : (filterStages ? QString("Final filtered samples") : QString("Reconstruction before in-loop filters"));
                append(name, region, QPointF(xpos, 0), {}, note);
                auto& matrix = details->matrices.back();
                matrix.sampleComponent = component;
                matrix.fillMode = DetailMatrix::FillMode::Reconstruction;
                for(int y = region.top(); y <= region.bottom(); ++y) {
                    for(int x = region.left(); x <= region.right(); ++x) {
                        const auto* plane = referenceView
                            ? (component == 0 ? &referenceView->y : component == 1 ? &referenceView->u : &referenceView->v)
                            : (filterStages ? &filterStages->filtered[component] : (samples[component] ? &*samples[component] : nullptr));
                        auto value = plane ? plane->sample(x, y) : std::nullopt;
                        if(!value && owner != owners.end()){
                            const auto& source = owner->reconstructionSamples;
                            if(source.size() == std::size_t(owner->geometry.width()) * owner->geometry.height()){
                                value = source[(y - owner->geometry.y()) * owner->geometry.width() + x - owner->geometry.x()];
                            }
                        }
                        matrix.values.append(value ? std::optional<qint32>(qint32(*value)) : std::nullopt);
                    }
                }
                xpos += qMax(240., region.width() * DetailScene::cell) + 45;
                continue;
            }
            if(mode=="Transform"){
                const auto parsedCbf=transformCbfForRegion(owner!=owners.end()?&*owner:nullptr,unsigned(component),region);
                const bool isCbfZero=parsedCbf && !*parsedCbf;
                if(!transform && !isCbfZero){
                    append(name+" Transform",region,QPointF(xpos,0),{},"Unavailable: no captured TU; CBF is not known to be zero");
                    xpos+=qMax(320.,region.width()*DetailScene::cell+60);continue;
                }
                const double gap=region.height()*DetailScene::cell+230;
                bool hasSec = transform && transform->hasSecondaryTransform;
                std::vector<std::int32_t> secData = transform ? transform->secTrans : std::vector<std::int32_t>{};


                if(isCbfZero) {
                    std::vector<std::int32_t> zeros(region.width() * region.height(), 0);
                    if(stages->currentIndex() == 0) {
                        append(name + " Residuals", region, QPointF(xpos, 160), zeros, QString());
                        details->matrices.back().headerText = "No transform: Cbf = 0";
                        details->matrices.back().headerColor = QColor(245, 235, 35);
                    } else if(stages->currentIndex() == (tuHasSec ? 4 : 3)) {
                        append(name + " Residuals", region, QPointF(xpos, 0), zeros, QString());
                    } else {
                        append(name + " (Cbf = 0)", region, QPointF(xpos, 0), zeros, QString("No transform: Cbf = 0"));
                    }
                    xpos += qMax(320., region.width() * DetailScene::cell + 60);
                    continue;
                }

                const unsigned quantizationBitDepth=samples[0]?samples[0]->bitDepth():0;
                const QString iqText=transformInverseQuantizationText(transform,quantizationBitDepth);
                auto markLevelsMatrix = [&](DetailMatrix& m) {
                    m.isLevelsMatrix = true;
                    if(transform) {
                        m.srccEnabled = transform->srccEnabled;
                        if(transform->scanRegion) {
                            m.scanRegion = QPoint(int(transform->scanRegion->x), int(transform->scanRegion->y));
                        }
                    }
                };

                if(tuHasSec) {
                    const QStringList stageNames = {"Levels", "Coeffs", "Sec Trans", "Residuals"};
                    const std::vector<std::int32_t> stageData[4] = {
                        transform ? transform->stages[0] : std::vector<std::int32_t>{},
                        transform ? transform->stages[1] : std::vector<std::int32_t>{},
                        secData,
                        transform ? transform->stages[2] : std::vector<std::int32_t>{}
                    };
                    const int curTab = stages->currentIndex();
                    if(hasSec) {
                        for(int stage = 0; stage < 4; ++stage) {
                            if(curTab != 0 && curTab != stage + 1) continue;
                            append(name + " " + stageNames[stage], region, QPointF(xpos, curTab ? 0 : stage * gap), stageData[stage], transform ? QString() : "Not decoded");
                            if(stage == 0) {
                                markLevelsMatrix(details->matrices.back());
                            } else if(stage == 2) {
                                for(int sy = 0; sy < region.height(); ++sy) {
                                    for(int sx = 0; sx < region.width(); ++sx) {
                                        if(sx < 4 && sy < 4) {
                                            details->matrices.back().sampleTips.append(QString("Secondary coefficient (%1, %2)\n").arg(sx).arg(sy)+transformSecondaryText(transform));
                                        } else {
                                            details->matrices.back().sampleTips.append("High-frequency coefficient outside 4x4 ST region (pass-through)");
                                        }
                                    }
                                }
                            }
                            if(curTab == 0 && stage < 3) {
                                QString arrowLabel;
                                if(stage == 0) {
                                    arrowLabel = iqText;
                                } else if(stage == 1) {
                                    arrowLabel=transformSecondaryText(transform);
                                } else {
                                    arrowLabel=transformKernelText(transform);
                                }
                                details->arrows.append({QPointF(xpos + 30, stage * gap + region.height() * DetailScene::cell + 55), QPointF(xpos + 30, (stage + 1) * gap - 45), arrowLabel});
                            }
                        }
                    } else {
                        if(curTab == 0) {
                            append(name + " Levels", region, QPointF(xpos, 0), stageData[0], transform ? QString() : "Not decoded");
                            markLevelsMatrix(details->matrices.back());
                            append(name + " Coeffs", region, QPointF(xpos, gap), stageData[1], transform ? QString() : "Not decoded");
                            append(name + " Residuals", region, QPointF(xpos, 3 * gap), stageData[3], transform ? QString() : "Not decoded");
                            details->arrows.append({QPointF(xpos + 30, 0 * gap + region.height() * DetailScene::cell + 55), QPointF(xpos + 30, 1 * gap - 45), iqText});
                            details->arrows.append({QPointF(xpos + 30, 1 * gap + region.height() * DetailScene::cell + 55), QPointF(xpos + 30, 3 * gap - 45), transformKernelText(transform)+"\n(No secondary transform)"});
                        } else if(curTab == 1) {
                            append(name + " Levels", region, QPointF(xpos, 0), stageData[0], transform ? QString() : "Not decoded");
                            markLevelsMatrix(details->matrices.back());
                        } else if(curTab == 2) {
                            append(name + " Coeffs", region, QPointF(xpos, 0), stageData[1], transform ? QString() : "Not decoded");
                        } else if(curTab == 3) {
                            std::vector<std::int32_t> zeros(region.width() * region.height(), 0);
                            append(name + " (No Sec Trans)", region, QPointF(xpos, 0), zeros, "No secondary transform");
                            details->matrices.back().headerText = "No secondary transform";
                            details->matrices.back().headerColor = QColor(245, 235, 35);
                        } else if(curTab == 4) {
                            append(name + " Residuals", region, QPointF(xpos, 0), stageData[3], transform ? QString() : "Not decoded");
                        }
                    }
                } else {
                    const QStringList stageNames = {"Levels", "Coeffs", "Residuals"};
                    const std::vector<std::int32_t> stageData[3] = {
                        transform ? transform->stages[0] : std::vector<std::int32_t>{},
                        transform ? transform->stages[1] : std::vector<std::int32_t>{},
                        transform ? transform->stages[2] : std::vector<std::int32_t>{}
                    };
                    const int curTab = stages->currentIndex();
                    for(int stage = 0; stage < 3; ++stage) {
                        if(curTab != 0 && curTab != stage + 1) continue;
                        append(name + " " + stageNames[stage], region, QPointF(xpos, curTab ? 0 : stage * gap), stageData[stage], transform ? QString() : "Not decoded");
                        if(stage == 0) {
                            markLevelsMatrix(details->matrices.back());
                        }
                        if(curTab == 0 && stage < 2) {
                            const QString arrowLabel = (stage == 0) ? iqText : transformKernelText(transform);
                            details->arrows.append({QPointF(xpos + 30, stage * gap + region.height() * DetailScene::cell + 55), QPointF(xpos + 30, (stage + 1) * gap - 45), arrowLabel});
                        }
                    }
                }
                xpos+=qMax(380.,region.width()*DetailScene::cell+90);continue;
            }
            std::vector<std::int32_t> values;
            const bool available=mode=="Prediction" || mode=="Reconstruction" || ((mode=="Loop Filter" || mode=="SAO Filter" || mode=="Adaptive Filter") && filterStages);
            if(available && owner!=owners.end()){
                if(mode=="Loop Filter" || mode=="SAO Filter" || mode=="Adaptive Filter") {
                    const auto& plane=mode=="Loop Filter"?filterStages->deblocked[component]:mode=="SAO Filter"?filterStages->sao[component]:filterStages->filtered[component];
                    for(int y=region.top();y<=region.bottom();++y)for(int x=region.left();x<=region.right();++x) {
                        const auto value=plane.sample(x,y);if(value)values.push_back(int(*value));
                    }
                } else {
                    const auto& source=mode=="Prediction"?owner->predictionSamples:owner->reconstructionSamples;
                    if(source.size()==std::size_t(owner->geometry.width())*owner->geometry.height())
                        for(int y=region.top();y<=region.bottom();++y)for(int x=region.left();x<=region.right();++x)
                            values.push_back(source[(y-owner->geometry.y())*owner->geometry.width()+x-owner->geometry.x()]);
                }
            }
            if((mode=="Loop Filter" || mode=="SAO Filter" || mode=="Adaptive Filter") && values.empty() && filterStages) {
                const auto& plane=mode=="Loop Filter"?filterStages->deblocked[component]:mode=="SAO Filter"?filterStages->sao[component]:filterStages->filtered[component];
                for(int y=region.top();y<=region.bottom();++y)for(int x=region.left();x<=region.right();++x) {
                    const auto value=plane.sample(x,y);if(value)values.push_back(int(*value));
                }
            }
            if(mode=="Reconstruction" && values.empty() && samples[component] && samples[component]->complete()){
                const auto& plane=*samples[component];
                for(int y=region.top();y<=region.bottom();++y)for(int x=region.left();x<=region.right();++x){
                    const auto v=plane.sample(x,y);
                    if(v)values.push_back(int(*v));
                }
            }
            QPointF origin(xpos,0);
            IntraDetailsLayout intraLayout;
            if(mode=="Prediction" && !componentInterPrediction){
                origin+=QPointF(120,120+component*90);
                const std::vector<sqa::IntraPredictionTrace> empty;
                const bool pcmComponent = owner!=owners.end() && (component==0 ? isPcmLumaBlock(*owner) : isPcmChromaBlock(*owner));
                intraLayout=appendIntraDetails(*details,owner!=owners.end()?owner->intra:empty,point,region,origin,name);
                if(pcmComponent) {
                    intraLayout.note = (name=="Y"?"Luma":"Chroma "+name)+" PCM (IPCM)\n33: PCM (raw decoded samples, no prediction or transform)";
                }
            }
            if(mode=="Loop Filter"){
                origin+=QPointF(140,140);
                const auto* postPlane=filterStages?&filterStages->deblocked[component]:nullptr;
                const auto* prePlane=samples[component]?&*samples[component]:nullptr;
                auto appendBand=[&](QString label,QRect geometry,QPointF position,bool top){
                    QVector<std::optional<qint32>> before,after;
                    for(int y=geometry.top();y<=geometry.bottom();++y)for(int x=geometry.left();x<=geometry.right();++x){
                        const auto a=prePlane?prePlane->sample(x,y):std::nullopt;
                        const auto b=postPlane?postPlane->sample(x,y):std::nullopt;
                        before.append(a?std::optional<qint32>(qint32(*a)):std::nullopt);
                        after.append(b?std::optional<qint32>(qint32(*b)):std::nullopt);
                    }
                    appendOptional(label,geometry,position,after,{});
                    auto& band=details->matrices.back();band.sampleComponent=component;
                    band.preFilterValues=before;band.highlighted.resize(after.size(),false);
                    for(qsizetype i=0;i<after.size();++i)
                        band.highlighted[i]=before[i] && after[i] && *before[i]!=*after[i];
                    band.note.clear();
                };
                appendBand(name+" top boundary samples",QRect(region.x(),region.y()-4,region.width(),4),
                           origin+QPointF(0,-4*DetailScene::cell),true);
                auto& topMatrix=details->matrices.back();topMatrix.label="Top (P-side)";
                topMatrix.note.clear();
                appendBand(name+" left boundary samples",QRect(region.x()-4,region.y(),4,region.height()),
                           origin+QPointF(-4*DetailScene::cell,0),false);
                auto& leftMatrix=details->matrices.back();leftMatrix.label="Left (P-side)";leftMatrix.showLabel=false;
                leftMatrix.note.clear();
            }
            QString sampleNote;
            if(mode=="Loop Filter" && filterStages)
                sampleNote="Post-deblocking core samples; highlighted values differ from reconstruction.\n(Top/left bands show neighboring P-side reconstruction/deblocked samples; out-of-picture samples unavailable)";
            else if(mode=="SAO Filter" && filterStages) sampleNote="";
            else if(mode=="Adaptive Filter" && filterStages) sampleNote="";
            else if(available && owner==owners.end()) sampleNote=mode+" samples unavailable: no decoded block data";
            else if(available && values.size()!=std::size_t(region.width())*region.height()) sampleNote=mode+" samples unavailable or incomplete in core";
            else if(mode=="Prediction" && owner!=owners.end() && !componentInterPrediction) {
                const bool pcmComponent = component==0 ? isPcmLumaBlock(*owner) : isPcmChromaBlock(*owner);
                sampleNote = pcmComponent
                    ? QStringLiteral("Intra mode 33: PCM (raw decoded samples)")
                    : QStringLiteral("Intra mode ") + owner->predictionMode;
            }
            append(name,region,origin,values,available?sampleNote:mode=="SAO Filter"?"Filter type / offsets: not decoded":"Not decoded");
            auto& matrix=details->matrices.back();
            matrix.sampleComponent = component;
            matrix.interInterpolation=componentInterPrediction;
            matrix.fillMode = mode=="Prediction" ? DetailMatrix::FillMode::Prediction : DetailMatrix::FillMode::Reconstruction;
            if(mode=="Loop Filter") {
                matrix.noteWidth = qMax(double(region.width() * DetailScene::cell), 500.0);
            }
            if(mode=="Loop Filter" || mode=="SAO Filter" || mode=="Adaptive Filter"){
                matrix.highlighted.resize(values.size(), false);
                matrix.preFilterValues.resize(values.size(), std::nullopt);
                const auto* prePlane=filterStages?(mode=="Loop Filter"?(samples[component]?&*samples[component]:nullptr):mode=="SAO Filter"?&filterStages->deblocked[component]:&filterStages->ccsao[component]):nullptr;
                const auto* postPlane=filterStages?(mode=="Loop Filter"?&filterStages->deblocked[component]:mode=="SAO Filter"?&filterStages->sao[component]:&filterStages->filtered[component]):nullptr;
                const auto comparison=sqa::compareFilterSamples(prePlane,postPlane,region.x(),region.y(),region.width(),region.height());
                for(int idx=0;idx<matrix.values.size() && idx<int(comparison.before.size());++idx){
                    if(comparison.before[idx])matrix.preFilterValues[idx]=qint32(*comparison.before[idx]);
                    matrix.highlighted[idx]=comparison.changed[idx];
                }
                if(mode=="Loop Filter"){
                const unsigned componentScale=component?2u:1u;
                for(unsigned sy=0;sy<edges.heightInScu;++sy)for(unsigned sx=0;sx<edges.widthInScu;++sx){
                    for(const bool vertical:{true,false}){
                        const auto edgeType=vertical?edges.ver(sx,sy):edges.hor(sx,sy);
                        if(edgeType==sqa::EdgeFilterType::None || (component && edgeType!=sqa::EdgeFilterType::All))continue;
                    const unsigned lumaBoundary=(vertical?sx:sy)*4;
                    if(component && !sqa::deblockingChromaEdgeApplicable(edgeType,lumaBoundary))continue;
                        const int gx=int(sx*4/componentScale),gy=int(sy*4/componentScale);
                        const int length=int(4/componentScale);
                        const int localX=gx-region.x(),localY=gy-region.y();
                        if(vertical){if(localX<0||localX>region.width()||localY<0||localY+length>region.height())continue;}
                        else {if(localY<0||localY>region.height()||localX<0||localX+length>region.width())continue;}
                        DetailMatrix::BoundaryEdge edge;edge.isHor=!vertical;edge.x=localX;edge.y=localY;edge.length=length;
                        edge.edgeClass=edgeType==sqa::EdgeFilterType::All?"Filter edge · Y/Cb/Cr":"Filter edge · Y only";
                        if(filterStages){edge.qp=sqa::deblockingBoundaryQps(filterStages->deblocking,
                                filterStages->deblocked[0].width(),filterStages->deblocked[0].height(),filterStages->deblocked[0].bitDepth(),
                                unsigned(gx)*componentScale,unsigned(gy)*componentScale,vertical)[unsigned(component)];edge.alphaOffset=filterStages->deblocking.alphaCOffset;
                            edge.betaOffset=filterStages->deblocking.betaOffset;edge.parametersAvailable=true;}
                        if(filterStages)for(int line=0;line<length;++line){
                            const unsigned px=unsigned(vertical?gx:gx+line),py=unsigned(vertical?gy+line:gy);
                            const auto decision=std::find_if(filterStages->deblockingDecisions.begin(),filterStages->deblockingDecisions.end(),
                                [&](const auto& d){return d.component==unsigned(component)&&d.vertical==vertical&&d.boundaryX==px&&d.boundaryY==py;});
                            if(decision==filterStages->deblockingDecisions.end())edge.lineDecisions.append("Line decision unavailable");
                            else edge.lineDecisions.append(QString("Filter strength fs=%1 (kernel fs=%2); alpha threshold=%3; beta threshold=%4; effective QP=%5; skip filtering=%6")
                                .arg(decision->strength).arg(decision->effectiveStrength).arg(decision->alpha).arg(decision->beta).arg(decision->qp).arg(decision->skipped?"YES":"NO"));
                            if(component==0 && decision!=filterStages->deblockingDecisions.end()) {
                                const auto& dbr=filterStages->deblocking.dbr[vertical?0:1];
                                const auto offsets=[](bool enabled,const auto& values){return enabled?QString("(%1,%2)").arg(values[0]).arg(values[1]):QString("N/A");};
                                edge.lineDecisions.back()+=QString("; DBR primary=%1 offsets=%2, fs0=%3 offsets=%4, threshold=%5, changed=%6")
                                    .arg(dbr.enabled?"ON":"OFF").arg(offsets(dbr.enabled,dbr.offsets))
                                    .arg(dbr.zeroStrengthEnabled?"ON":"OFF").arg(offsets(dbr.zeroStrengthEnabled,dbr.zeroStrengthOffsets))
                                    .arg(dbr.enabled||dbr.zeroStrengthEnabled?QString::number(dbr.threshold):"N/A").arg(decision->refined?"YES":"NO");
                            }
                        }
                        bool changed=false,complete=true;
                        for(int r=0;r<4;++r)for(int c=0;c<4;++c){
                            const int px=vertical?gx-4+c:gx+c,py=vertical?gy+r:gy-4+r;
                            const int qx=vertical?gx+c:gx+c,qy=vertical?gy+r:gy+r;
                            const auto pp=prePlane?prePlane->sample(px,py):std::nullopt;
                            const auto qp=prePlane?prePlane->sample(qx,qy):std::nullopt;
                            const auto ppost=postPlane?postPlane->sample(px,py):std::nullopt;
                            const auto qpost=postPlane?postPlane->sample(qx,qy):std::nullopt;
                            edge.pPre.append(pp?std::optional<qint32>(qint32(*pp)):std::nullopt);
                            edge.qPre.append(qp?std::optional<qint32>(qint32(*qp)):std::nullopt);
                            edge.pPost.append(ppost?std::optional<qint32>(qint32(*ppost)):std::nullopt);
                            edge.qPost.append(qpost?std::optional<qint32>(qint32(*qpost)):std::nullopt);
                            if(!pp||!qp||!ppost||!qpost)complete=false;
                            else if(*pp!=*ppost||*qp!=*qpost)changed=true;
                        }
                        if(complete)edge.samplesChanged=changed;
                        matrix.boundaryEdges.append(std::move(edge));
                    }
                }
                }
            }
            if(mode=="Adaptive Filter"){
                matrix.note=QString("ALF component %1: %2; input=CCSAO stage, output=filtered stage\n(Highlighted values differ from preceding filter stage: Input -> ESAO -> CCSAO -> ALF)\n")
                    .arg(component==0?"Y":component==1?"Cb":"Cr")
                    .arg(filterStages?(filterStages->alfEnabled[component]?"picture-level enabled":"picture-level disabled"):"control data unavailable");
                if(filterStages) for(const auto& r:filterStages->alfRegions) {
                    if(r.component!=unsigned(component) || int(r.x)>=region.right()+1 || int(r.y)>=region.bottom()+1 || int(r.x+r.width)<=region.x() || int(r.y+r.height)<=region.y()) continue;
                    DetailMatrix::AlfSubblock sub;
                    const int left=std::max(int(r.x),region.x()),top=std::max(int(r.y),region.y());
                    const int right=std::min(int(r.x+r.width),region.right()+1),bottom=std::min(int(r.y+r.height),region.bottom()+1);
                    sub.x=left-region.x(); sub.y=top-region.y(); sub.width=right-left; sub.height=bottom-top;
                    sub.classification=r.classification?int(*r.classification):-1; sub.enabled=r.enabled;
                    matrix.alfBlocks.push_back(sub);
                    QStringList coeffs; for(const auto value:r.coefficients) coeffs.append(QString::number(value));
                    QStringList effective; for(const auto value:r.effectiveCoefficients) effective.append(QString::number(value));
                    matrix.note += QString("ALF %1 applied region (%2,%3 %4x%5): %6, class=%7, filter=%8, shift=%9, syntax coeff=[%10], effective kernel=[%11], control origin=(%12,%13)\n")
                        .arg(r.enhanced?"enhanced":"ordinary").arg(r.x).arg(r.y).arg(r.width).arg(r.height)
                        .arg(r.enabled?"enabled":"disabled").arg(r.classification?QString::number(*r.classification):"N/A")
                        .arg(r.filterIndex?QString::number(*r.filterIndex):"N/A").arg(r.enabled?QString::number(r.shift):"N/A")
                        .arg(r.enabled?coeffs.join(", "):"N/A").arg(r.enabled?effective.join(", "):"N/A").arg(r.controlX).arg(r.controlY);
                }
                if(filterStages && filterStages->lcuSize && filterStages->lcuColumns && filterStages->lcuRows) {
                    const unsigned scale=component?2u:1u;
                    const unsigned firstX=unsigned(std::max(0,region.left()))*scale/filterStages->lcuSize;
                    const unsigned firstY=unsigned(std::max(0,region.top()))*scale/filterStages->lcuSize;
                    const unsigned lastX=std::min(filterStages->lcuColumns-1,unsigned(std::max(0,region.right()))*scale/filterStages->lcuSize);
                    const unsigned lastY=std::min(filterStages->lcuRows-1,unsigned(std::max(0,region.bottom()))*scale/filterStages->lcuSize);
                    for(unsigned cy=firstY;cy<=lastY;++cy)for(unsigned cx=firstX;cx<=lastX;++cx) {
                        const auto index=std::size_t(cy)*filterStages->lcuColumns+cx;
                        if(index>=filterStages->lcuFilterControls.size())continue;
                        const auto& control=filterStages->lcuFilterControls[index];
                        const auto& esao=filterStages->esaoParameters[component];
                        const bool esaoEnabled=control.esao[component];
                        const unsigned esaoSet=control.esaoSet[component];
                        matrix.note+=QString("ESAO %1 CTU (%2,%3): picture=%4, LCU=%5, set=%6")
                            .arg(component==0?"Y":component==1?"Cb":"Cr").arg(cx).arg(cy)
                            .arg(esao.enabled?"enabled":"disabled").arg(esaoEnabled?"enabled":"disabled")
                            .arg(esaoEnabled?QString::number(esaoSet):"N/A");
                        if(esaoEnabled && esaoSet<esao.sets.size()) {
                            const auto& set=esao.sets[esaoSet];QStringList coeffs;
                            for(const auto coefficient:set.coefficients)coeffs<<QString::number(coefficient);
                            matrix.note+=QString(" adaptive=%1 lumaType=%2 bandMode=%3 startBand=%4 bandLength=%5 coeff=[%6]")
                                .arg(set.adaptive).arg(set.lumaType).arg(set.bandMode?1:0).arg(set.startBand).arg(set.bandMode?QString::number(set.bandLength):QString("N/A")).arg(coeffs.join(","));
                        }
                        matrix.note+="\n";
                        if(component>0) {
                            const unsigned ccsaoComponent=component-1;
                            const auto& ccsao=filterStages->ccsaoParameters[ccsaoComponent];
                            const bool ccsaoEnabled=control.ccsao[ccsaoComponent];
                            const unsigned ccsaoSet=control.ccsaoSet[ccsaoComponent];
                            matrix.note+=QString("CCSAO %1 CTU (%2,%3): picture=%4, LCU=%5, set=%6; classifier input=deblocked, offsets applied to ESAO output")
                                .arg(component==1?"Cb":"Cr").arg(cx).arg(cy)
                                .arg(ccsao.enabled?"enabled":"disabled").arg(ccsaoEnabled?"enabled":"disabled")
                                .arg(ccsaoEnabled?QString::number(ccsaoSet):"N/A");
                            if(ccsaoEnabled && ccsaoSet<ccsao.sets.size()) {
                                const auto& set=ccsao.sets[ccsaoSet];QStringList offsets;
                                for(const auto offset:set.offsets)offsets<<QString::number(offset);
                                matrix.note+=QString(" edgeMode=%1 candidate=%2 lumaBands=%3 chromaBands=%4 edgeType=%5 edgeBandIndex=%6 edgeThreshold=%7 offsets=[%8]")
                                    .arg(set.edgeMode?1:0).arg(set.candidate).arg(set.lumaBands).arg(set.chromaBands)
                                    .arg(set.edgeType).arg(set.edgeBandIndex).arg(set.edgeThreshold).arg(offsets.join(","));
                            }
                            matrix.note+="\n";
                        }
                    }
                    auto stageMatrix=[&](const QString& label,const sqa::SamplePlane& before,const sqa::SamplePlane& after,const QString& inputName,double offset) {
                        const auto comparison=sqa::compareFilterSamples(&before,&after,region.x(),region.y(),region.width(),region.height());
                        QVector<std::optional<qint32>> stageValues;
                        for(const auto value:comparison.after)stageValues.append(value?std::optional<qint32>(qint32(*value)):std::nullopt);
                        appendOptional(label,region,QPointF(xpos+offset,0),stageValues,{});
                        auto& stage=details->matrices.back();
                        stage.sampleComponent=component;
                        stage.fillMode=DetailMatrix::FillMode::Reconstruction;
                        stage.note.clear();
                        for(const auto value:comparison.before)stage.preFilterValues.append(value?std::optional<qint32>(qint32(*value)):std::nullopt);
                        for(const bool changed:comparison.changed)stage.highlighted.append(changed);
                    };
                    const double stageGap = region.width()*DetailScene::cell+40.0;
                    stageMatrix(name+" ESAO output",filterStages->sao[component],filterStages->esao[component],"SAO",stageGap);
                    stageMatrix(name+" CCSAO output",filterStages->esao[component],filterStages->ccsao[component],"ESAO",2.0*stageGap);
                    stageMatrix(name+" ALF output",filterStages->ccsao[component],filterStages->filtered[component],"CCSAO",3.0*stageGap);
                }
                const double alfTotalWidth = 3.0 * (region.width() * DetailScene::cell + 40.0) + region.width() * DetailScene::cell;
                matrix.noteWidth = qMax(520.0, alfTotalWidth);
            }
            if(mode=="SAO Filter" && filterStages && filterStages->lcuSize && filterStages->lcuColumns && filterStages->lcuRows) {
                const unsigned scale=component?2u:1u;
                const unsigned firstX=unsigned(std::max(0,region.left()))*scale/filterStages->lcuSize;
                const unsigned firstY=unsigned(std::max(0,region.top()))*scale/filterStages->lcuSize;
                const unsigned lastX=std::min(filterStages->lcuColumns-1,unsigned(std::max(0,region.right()))*scale/filterStages->lcuSize);
                const unsigned lastY=std::min(filterStages->lcuRows-1,unsigned(std::max(0,region.bottom()))*scale/filterStages->lcuSize);
                for(unsigned cy=firstY;cy<=lastY;++cy)for(unsigned cx=firstX;cx<=lastX;++cx) {
                    const auto index=std::size_t(cy)*filterStages->lcuColumns+cx;
                    if(index>=filterStages->saoParameters.size())continue;
                    const auto& parameter=filterStages->saoParameters[index];
                    const auto& value=parameter.component[component];
                    QString description=value.enabled?QString("type %1").arg(value.type==4?"BO":QString("EO-%1").arg(QStringList{"0","90","135","45"}.value(int(value.type),"?"))):"OFF";
                    if(value.enabled && value.type==4) {
                        QStringList bands;
                        for(unsigned band=0;band<32;++band)if(value.offsets[band])bands<<QString("%1:%2").arg(band).arg(value.offsets[band]);
                        description+=QString(" bands[%1]").arg(bands.isEmpty()?"none":bands.join(", "));
                    } else if(value.enabled && value.type<4) {
                        QStringList offsets;
                        for(int category=-2;category<=2;++category)offsets<<QString("%1:%2").arg(category).arg(value.offsets[unsigned(category+2)]);
                        description+=QString(" offsets[%1]").arg(offsets.join(", "));
                    }
                    if(parameter.mergedLeft)description+=" · Merge Left";
                    if(parameter.mergedUp)description+=" · Merge Up";
                    matrix.note+=QString("SAO CTU (%1,%2) %3: %4\n")
                        .arg(cx).arg(cy).arg(QStringList{"Y","Cb","Cr"}[component],description);
                }
                matrix.noteWidth = qMax(double(region.width() * DetailScene::cell), 480.0);
            }
            if(mode=="Prediction" && !componentInterPrediction){auto& matrix=details->matrices.back();matrix.showLabel=false;matrix.gridColor=QColor(93,93,157);matrix.fillMode=DetailMatrix::FillMode::Prediction;matrix.note=intraLayout.note;matrix.color=prediction_ui::intra;}
            if(componentInterPrediction)details->matrices.back().sampleComponent=component;
            if(componentInterPrediction && component==0){
                QString mvNote;
                const auto& g = inter->geometry;
                const unsigned subX = hasSubblocks && selectedPixel ? unsigned((subBlockRegion.x()-int(g.x))/4) : 0;
                const unsigned subY = hasSubblocks && selectedPixel ? unsigned((subBlockRegion.y()-int(g.y))/4) : 0;
                const unsigned wScu = inter->motion.widthInScu ? inter->motion.widthInScu : (g.width / 4);
                const unsigned scuIdx = subY * wScu + subX;

                // B pictures carry independent L0/L1 motion; report both lists
                // instead of assuming a single forward prediction.
                const auto directionLabel=[&](const sqa::MotionSample& s)->QString {
                    const bool l0=s.valid(0),l1=s.valid(1);
                    if(l0&&l1)return "PRED_BI";
                    if(l0)return "PRED_L0";
                    if(l1)return "PRED_L1";
                    return "unavailable";
                };
                const auto motionLines=[&](const sqa::MotionSample& s)->QString {
                    QString text;
                    text+=QString("  Prediction direction = %1\n").arg(directionLabel(s));
                    if(s.valid(0))text+=QString("  L0: MV=(%1, %2) [1/4-pel], refIdx=%3\n").arg(s.mv[0].x).arg(s.mv[0].y).arg(s.refIndex[0]);
                    else text+="  L0: N/A\n";
                    if(s.valid(1))text+=QString("  L1: MV=(%1, %2) [1/4-pel], refIdx=%3\n").arg(s.mv[1].x).arg(s.mv[1].y).arg(s.refIndex[1]);
                    else text+="  L1: N/A\n";
                    return text;
                };

                if(inter->affine){
                    const auto& aff = *inter->affine;
                    mvNote = QString("Prediction Type: Affine (%1-parameter)\n").arg(aff.vertices == 3 ? 6 : 4);
                    mvNote += QString("CU: (%1, %2) %3x%4 | Subblock: (%5, %6) 4x4\n").arg(g.x).arg(g.y).arg(g.width).arg(g.height).arg(g.x + subX * 4).arg(g.y + subY * 4);
                    mvNote += QString("Control points (1/16 luma sample precision):\n");
                    if(!inter->affineCandidates.empty()) {
                        mvNote+=QString("  Selected merge candidate index: %1 (before Affine UMVE)\n").arg(inter->affineCandidateIndex);
                        for(std::size_t ci=0;ci<inter->affineCandidates.size();++ci) {
                            const auto& candidate=inter->affineCandidates[ci];
                            mvNote+=QString("  Candidate %1: L0 refIdx=%2, %3 control points").arg(ci).arg(candidate.referenceIndex).arg(candidate.vertices);
                            if(candidate.candidateSourceKind==0)mvNote+=QString(" inherited from %1").arg(QStringList{"F","G","C","A","D"}.value(candidate.candidateSourceIndex,"Unavailable"));
                            else if(candidate.candidateSourceKind==1)mvNote+=QString(" constructed model %1").arg(candidate.candidateSourceIndex);
                            else mvNote+=" zero padding";
                            for(unsigned cp=0;cp<candidate.vertices;++cp)mvNote+=QString(" CP%1=(%2, %3)").arg(cp).arg(candidate.controls[cp].x).arg(candidate.controls[cp].y);
                            mvNote+="\n";
                        }
                    }
                    mvNote += QString("  CP0: (%1, %2) at (%3, %4)\n").arg(aff.controls[0].x).arg(aff.controls[0].y).arg(g.x).arg(g.y);
                    mvNote += QString("  CP1: (%1, %2) at (%3, %4)\n").arg(aff.controls[1].x).arg(aff.controls[1].y).arg(g.x + g.width).arg(g.y);
                    if(aff.vertices == 3) {
                        mvNote += QString("  CP2: (%1, %2) at (%3, %4)\n").arg(aff.controls[2].x).arg(aff.controls[2].y).arg(g.x).arg(g.y + g.height);
                    }
                    for(std::size_t cp=0;cp<inter->motionDerivations.size();++cp){const auto& d=inter->motionDerivations[cp];mvNote+=QString("  CP%1 MVP=(%2, %3), MVD=(%4, %5), shift=%6\n").arg(cp).arg(d.predictor.x).arg(d.predictor.y).arg(d.difference.x).arg(d.difference.y).arg(d.precisionShift);}
                    const auto subMv = sqa::affineSubblockMotion(g, aff, subX * 4, subY * 4);
                    mvNote += QString("\nSubblock motion vector derivation:\n");
                    const auto [affineX,affineY]=sqa::affineSubblockPosition(g,aff,subX*4,subY*4);
                    mvNote += QString("  Motion evaluation position within CU: x=%1, y=%2\n").arg(affineX).arg(affineY);
                    mvNote += QString("  Derived subblock MV = (%1, %2) [1/16-pel]\n").arg(subMv.x).arg(subMv.y);
                    mvNote += QString("  Final MV = %1, %2 [1/4-pel], refIdx=%3\n").arg(sqa::roundMotion(subMv.x, 2)).arg(sqa::roundMotion(subMv.y, 2)).arg(aff.referenceIndex);
                    if(aff.referenceIndex1>=0) {
                        const auto subMv1 = sqa::affineSubblockMotion(g, aff, subX * 4, subY * 4, 1);
                        mvNote += QString("  Final L1 MV = %1, %2 [1/4-pel], refIdx=%3\n").arg(sqa::roundMotion(subMv1.x, 2)).arg(sqa::roundMotion(subMv1.y, 2)).arg(aff.referenceIndex1);
                    }
                    mvNote += QString("\n  Prediction direction = %1").arg(aff.referenceIndex>=0 && aff.referenceIndex1>=0 ? "PRED_BI" : (aff.referenceIndex>=0 ? "PRED_L0" : "PRED_L1"));
                } else if(inter->tools.etmvp){
                    mvNote = QString("Prediction Type: ETMVP (Enhanced Temporal Motion Vector Prediction)\n");
                    mvNote += QString("CU: (%1, %2) %3x%4 | Subblock: (%5, %6) %7x%8\n")
                        .arg(g.x).arg(g.y).arg(g.width).arg(g.height)
                        .arg(subBlockRegion.x()).arg(subBlockRegion.y())
                        .arg(subBlockRegion.width()).arg(subBlockRegion.height());
                    mvNote += QString("ETMVP derivation:\n");
                    QStringList offsets;for(const auto offset:inter->motion.candidateOffsets)offsets<<QString::number(offset);
                    mvNote+=QString("  Candidate offsets = [%1], selected index = %2\n").arg(offsets.join(", ")).arg(inter->motion.candidateIndex);
                    mvNote += QString("  Selected candidate offset = %1\n").arg(inter->motion.selectedOffset);
                    mvNote += QString("  Reference origin = (%1, %2)\n").arg(inter->motion.referenceX).arg(inter->motion.referenceY);
                    const auto& first = inter->motion.firstStage;
                    if(first.valid(0))
                        mvNote += QString("  First-stage L0 MV = (%1, %2), refIdx=%3\n").arg(first.mv[0].x).arg(first.mv[0].y).arg(first.refIndex[0]);
                    else
                        mvNote += QString("  First-stage L0 MV = N/A\n");
                    if(scuIdx < inter->motion.samples.size()) {
                        const auto& s = inter->motion.samples[scuIdx];
                        if(s.valid(0)) mvNote += QString("  Final subblock L0 MV = (%1, %2) [1/4-pel], refIdx=%3").arg(s.mv[0].x).arg(s.mv[0].y).arg(s.refIndex[0]);
                        else mvNote += QString("  Final subblock L0 MV = N/A");
                    } else mvNote += QString("  Final subblock L0 MV = N/A");
                } else if(inter->tools.awp){
                    mvNote = QString("Prediction Type: AWP (Angular Weighted Prediction)\n");
                    mvNote += QString("CU: (%1, %2) %3x%4 | Subblock: (%5, %6) 4x4\n").arg(g.x).arg(g.y).arg(g.width).arg(g.height).arg(g.x + subX * 4).arg(g.y + subY * 4);
                    if(inter->prediction.awp) {
                        const auto& awpInfo=*inter->prediction.awp;
                        mvNote+=QString("  AWP blend index = %1 (%2 slice%3)\n").arg(awpInfo.index)
                            .arg(awpInfo.isPSlice?"P":"B").arg(awpInfo.refine?", refined weights":"");
                        for(unsigned ci=0;ci<2;++ci) {
                            const auto& info=inter->awpCandidates[ci];
                            QString source;
                            switch(info.origin) {
                            case 0: source="temporal (colocated)"; break;
                            case 1: source="neighbour F (left-below)"; break;
                            case 2: source="neighbour G (above-right)"; break;
                            case 3: source="neighbour C (above-right, outside)"; break;
                            case 4: source="neighbour A (left)"; break;
                            case 5: source="neighbour B (above)"; break;
                            case 6: source="neighbour D (above-left)"; break;
                            default: source="scaled padding derived from candidate 0"; break;
                            }
                            mvNote+=QString("  Predictor %1: candidate list index %2, source = %3\n").arg(ci).arg(info.listIndex).arg(source);
                            if(info.mvrApplied)mvNote+=QString("    AWP MVR refinement applied (index %1)\n").arg(info.mvrIndex);
                            if(info.motion.valid(0))mvNote+=QString("    L0 MV=(%1, %2), refIdx=%3\n").arg(info.motion.mv[0].x).arg(info.motion.mv[0].y).arg(info.motion.refIndex[0]);
                            if(info.motion.valid(1))mvNote+=QString("    L1 MV=(%1, %2), refIdx=%3\n").arg(info.motion.mv[1].x).arg(info.motion.mv[1].y).arg(info.motion.refIndex[1]);
                            const auto& regions=awpInfo.candidateRegions[ci][0];
                            const unsigned px=subX*4,py=subY*4;
                            const auto region=std::find_if(regions.begin(),regions.end(),[&](const auto& r){return px>=r.x && py>=r.y && px-r.x<r.width && py-r.y<r.height;});
                            if(region!=regions.end())mvNote+=QString("    Interpolated from L%1 refIdx=%2, MV=(%3, %4) [%5]\n").arg(region->list).arg(region->referenceIndex).arg(region->motion.x).arg(region->motion.y).arg(region->affine?"1/16-pel":"1/4-pel");
                            else mvNote+=QString("    Interpolated region at selected position = Unavailable\n");
                        }
                        const unsigned weight0=sqa::awpWeightAt(g.width,g.height,awpInfo.index,awpInfo.isPSlice,awpInfo.refine,subX*4,subY*4);
                        mvNote+=QString("  Weight at (%1, %2): w0=%3/8, w1=%4/8\n").arg(g.x+subX*4).arg(g.y+subY*4).arg(weight0).arg(8-weight0);
                    } else mvNote+="  AWP predictor data = Unavailable (not retained by core)\n";
                    if(scuIdx < inter->motion.samples.size()) mvNote+=motionLines(inter->motion.samples[scuIdx]);
                    else mvNote+="  Resultant motion = N/A\n";
                } else if(inter->tools.umve){
                    mvNote = QString("Prediction Type: UMVE (Ultimate Motion Vector Expression)\n");
                    mvNote += QString("CU: (%1, %2) %3x%4 | Motion region: entire CU\n").arg(g.x).arg(g.y).arg(g.width).arg(g.height);
                    if(inter->umve) {
                        const auto& u=*inter->umve;
                        static const char* const directionNames[]={"refine +x","refine -x","refine +y","refine -y"};
                        mvNote+=QString("  Base candidate index = %1 of %2, refine step = %3, offset = %4 quarter-pel\n")
                            .arg(u.baseIndex).arg(u.baseCandidateCount).arg(u.stepIndex).arg(1<<u.stepIndex);
                        mvNote+=QString("  Direction = %1%2\n").arg(directionNames[u.directionIndex&3])
                            .arg(u.setFlag?" (secondary refine-step set)":"");
                        for(unsigned bi=0;bi<u.baseCandidateCount;++bi) {
                            const auto& c=u.baseCandidates[bi];
                            if(c.valid(0))mvNote+=QString("  Base %1: L0 MV=(%2, %3), refIdx=%4\n").arg(bi).arg(c.mv[0].x).arg(c.mv[0].y).arg(c.refIndex[0]);
                            if(c.valid(1))mvNote+=QString("  Base %1: L1 MV=(%2, %3), refIdx=%4\n").arg(bi).arg(c.mv[1].x).arg(c.mv[1].y).arg(c.refIndex[1]);
                        }
                    } else mvNote+="  UMVE base/step/direction syntax = Unavailable (not retained by core)\n";
                    if(!inter->motion.samples.empty()) mvNote+=motionLines(inter->motion.samples.front());
                    else mvNote+="  Resultant motion = N/A\n";
                } else if(inter->sbtmvp || inter->mvap){
                    const QString predTypeName=inter->sbtmvp
                        ? "SBTMVP (Sub-block Temporal Motion Vector Prediction)"
                        : "MVAP (Motion Vector Affine Prediction)";
                    mvNote = QString("Prediction Type: %1\n").arg(predTypeName);
                    mvNote += QString("CU: (%1, %2) %3x%4 | Subblock: (%5, %6) %7x%8\n")
                        .arg(g.x).arg(g.y).arg(g.width).arg(g.height)
                        .arg(subBlockRegion.x()).arg(subBlockRegion.y())
                        .arg(subBlockRegion.width()).arg(subBlockRegion.height());
                    if(scuIdx < inter->motion.samples.size()) {
                        mvNote += motionLines(inter->motion.samples[scuIdx]);
                    } else mvNote += "  Resultant subblock motion = N/A\n";
                    if(inter->sbtmvp && inter->motion.subTmvpDerivationRetained) {
                        const unsigned quadrant=unsigned(subY>=inter->motion.heightInScu/2)*2+unsigned(subX>=wScu/2);
                        const auto [colX,colY]=inter->motion.subTmvpPositions[quadrant];
                        const auto& corner=inter->motion.subTmvpCorners[quadrant];
                        mvNote+=QString("  Quadrant=%1, colocated SCU=(%2, %3), source=%4\n").arg(quadrant).arg(colX).arg(colY).arg(inter->motion.subTmvpTemporalAvailable[quadrant]?"scaled temporal motion":"fallback candidate");
                        mvNote+=QString("  Quadrant L0 MV=(%1, %2), refIdx=%3\n").arg(corner.mv[0].x).arg(corner.mv[0].y).arg(corner.refIndex[0]);
                        const auto& fallback=inter->motion.firstStage;
                        mvNote+=QString("  Fallback L0 MV=(%1, %2), refIdx=%3").arg(fallback.mv[0].x).arg(fallback.mv[0].y).arg(fallback.refIndex[0]);
                    } else mvNote += QString("  Candidate derivation syntax = Unavailable (not retained by core)");
                } else if(inter->tools.advanced){
                    mvNote = QString("Prediction Type: Advanced (subtype unavailable)\n");
                    mvNote += QString("CU: (%1, %2) %3x%4\n").arg(g.x).arg(g.y).arg(g.width).arg(g.height);
                    mvNote += QString("Subblock semantics / candidate derivation = Unavailable (not retained by core)");
                } else {
                    if(!inter->motionDerivations.empty()) {
                        const auto& d=inter->motionDerivations.front();
                        mvNote=QString("Derived L0 MVP = (%1, %2)\nDecoded L0 MVD = (%3, %4)\nMV precision shift = %5\n")
                            .arg(d.predictor.x).arg(d.predictor.y).arg(d.difference.x).arg(d.difference.y).arg(d.precisionShift);
                    } else mvNote = QString("MVP/MVD derivation = Unavailable (not retained by this prediction mode)\n");
                    if(scuIdx < inter->motion.samples.size()) mvNote += motionLines(inter->motion.samples[scuIdx]);
                    else mvNote += "  Final motion = N/A\n";
                }
                details->matrices.back().note = mvNote;
            }
            if(mode=="Adaptive Filter") {
                const double alfTotalWidth = 3.0 * (region.width() * DetailScene::cell + 40.0) + region.width() * DetailScene::cell;
                xpos = origin.x() + alfTotalWidth + 80.0;
            } else if(mode=="Loop Filter") {
                const double dbkWidth = qMax(double(region.width() * DetailScene::cell), 500.0);
                xpos = origin.x() + dbkWidth + 80.0;
            } else if(mode=="SAO Filter") {
                const double saoWidth = qMax(double(region.width() * DetailScene::cell), 480.0);
                xpos = origin.x() + saoWidth + 60.0;
            } else {
                xpos=qMax(intraLayout.right,origin.x()+qMax(240.,region.width()*DetailScene::cell))+(mode=="Prediction"?150:45);
            }
        }
        const QString key=mode+QString("/%1/%2/%3/%4/%5").arg(dispX).arg(dispY).arg(subBlockRegion.width()).arg(subBlockRegion.height()).arg(stages->currentIndex());
        detailVisible=true;updateDetailControls();detailAction->setChecked(true);layoutDetails();if(key!=detailKey)details->fitContent();detailKey=key;details->show();stages->setVisible(mode=="Transform");stages->raise();if(transformTreeAction)transformTreeAction->setVisible(false);update();return true;
    }

    void Canvas::setMode(const QString& name) {
        mode=name;
        if(mode!="Prediction") closeInterpolationPopup();
        if(modeButton)modeButton->setText(mode);
        if(mode!="YUV"){referenceView.reset();referenceImage={};}
        rebuildInfoMenu();
        if(transformTreeAction) transformTreeAction->setVisible(mode=="Transform" && !detailVisible);
        updateDetailActionEnabled();
        if(detailVisible && !openDetails())closeDetails();
        update();
    }

    void Canvas::layoutDetails(){
        details->setGeometry(rect().adjusted(0,35,0,-25));
        if(!bottomBar){
            bottomBar=new QWidget(this);
            auto* row=new QHBoxLayout(bottomBar);
            row->setContentsMargins(0,0,0,0);
            row->setSpacing(0);
            // Ignored horizontal policy lets the toolbar shrink below its size
            // hint; QToolBar then exposes its extension menu for the overflow
            // instead of silently clipping the trailing actions.
            controls->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
            row->addWidget(controls,1);
            row->addWidget(stages,0);
        }
        bottomBar->setGeometry(0,height()-25,width(),25);
        bottomBar->raise();
    }

    void Canvas::resizeEvent(QResizeEvent*) {layoutDetails();positionInterpolationPopup();}

    QRect Canvas::pictureRect() const {
        const QImage* image=activeImage();if(!image || image->isNull())return {};
        auto size=image->size();size.scale(rect().adjusted(30,40,-30,-30).size(),Qt::KeepAspectRatio);
        size=QSize(qMax(1,qRound(size.width()*zoom)),qMax(1,qRound(size.height()*zoom)));
        return QRect(QPoint((width()-size.width())/2,(height()-size.height())/2+8)+pan,size);
    }

    const QImage* Canvas::activeImage() const {
        if(mode=="YUV" && referenceView)return &referenceImage;
        if(mode=="Prediction" || mode=="Ref")return &prediction;
        if(mode=="Transform")return &residual;
        const QImage* base = (!yuv.isNull()) ? &yuv : &reconstruction;
        if(mode=="Reconstruction")return &reconstruction;
        if(mode=="Loop Filter")return deblockedImage.isNull()?nullptr:&deblockedImage;
        if(mode=="SAO Filter")return saoImage.isNull()?nullptr:&saoImage;
        if(mode=="Adaptive Filter")return yuv.isNull()?nullptr:&yuv;
        if(mode=="CodingFlow" || mode=="Info Overlays" || mode=="YUV" || mode=="Simple Motion")return base;
        return nullptr;
    }

    void Canvas::exportToImage() {
        const QString filePath = QFileDialog::getSaveFileName(this, "Export to image", "canvas.png", "PNG (*.png);;JPEG (*.jpg *.jpeg);;BMP (*.bmp)");
        if(filePath.isEmpty()) return;
        const QImage img = grab().toImage();
        img.save(filePath);
    }

    void Canvas::exportToNonScaledImage() {
        const auto* img = activeImage();
        if(!img || img->isNull()) {
            QMessageBox::information(this, "Export", "No image available to export.");
            return;
        }
        const QString filePath = QFileDialog::getSaveFileName(this, "Export to non-scaled image", "frame.png", "PNG (*.png);;JPEG (*.jpg *.jpeg);;BMP (*.bmp)");
        if(filePath.isEmpty()) return;
        QImage toSave = (selectedComponent == "YUV" || selectedComponent.isEmpty()) ? *img : extractComponentImage(*img, selectedComponent);
        toSave.save(filePath);
    }

    void Canvas::exportToSvg() {
        const auto* img = activeImage();
        const int w = (img && !img->isNull()) ? img->width() : width();
        const int h = (img && !img->isNull()) ? img->height() : height();
        const QString filePath = QFileDialog::getSaveFileName(this, "Export to SVG", "frame.svg", "SVG (*.svg)");
        if(filePath.isEmpty()) return;
        QFile file(filePath);
        if(!file.open(QIODevice::WriteOnly | QIODevice::Text)) return;
        QTextStream out(&file);
        out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        out << QString("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%1\" height=\"%2\" viewBox=\"0 0 %1 %2\">\n").arg(w).arg(h);
        out << QString("<rect width=\"%1\" height=\"%2\" fill=\"#191b1f\"/>\n").arg(w).arg(h);
        for(const auto& b : blocks) {
            out << QString("<rect x=\"%1\" y=\"%2\" width=\"%3\" height=\"%4\" fill=\"none\" stroke=\"#1370d9\" stroke-width=\"1\"/>\n")
                   .arg(b.geometry.x()).arg(b.geometry.y()).arg(b.geometry.width()).arg(b.geometry.height());
        }
        for(const auto& mv : motionVectors) {
            const auto pu = mv.predictionBlock;
            const auto c = pu.center();
            const auto dest = QPointF(c.x() + mv.displacement.x(), c.y() + mv.displacement.y());
            const QString color = (mv.list == 0) ? "#f58c1e" : "#b432dc";
            out << QString("<line x1=\"%1\" y1=\"%2\" x2=\"%3\" y2=\"%4\" stroke=\"%5\" stroke-width=\"1\"/>\n")
                   .arg(c.x()).arg(c.y()).arg(dest.x()).arg(dest.y()).arg(color);
        }
        out << "</svg>\n";
    }

    void Canvas::exportBlockSyntax() {
        const QString filePath = QFileDialog::getSaveFileName(this, "Export block syntax", "syntax.txt", "Text Files (*.txt);;CSV Files (*.csv)");
        if(filePath.isEmpty()) return;
        QFile file(filePath);
        if(!file.open(QIODevice::WriteOnly | QIODevice::Text)) return;
        QTextStream out(&file);
        if(selectedBlock) {
            const QRect r = *selectedBlock;
            out << QString("Block: x=%1, y=%2, w=%3, h=%4\n").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
            for(const auto& b : blocks) {
                if(b.geometry == r) {
                    out << QString("Prediction Mode: %1\n").arg(b.predictionMode);
                    out << QString("Transform: %1\n").arg(b.transform);
                    if(!b.chromaModeLabel.isEmpty()) out << QString("Chroma Mode: %1\n").arg(b.chromaModeLabel);
                    for(std::size_t i = 0; i < b.predictionBlocks.size(); ++i) {
                        const auto& pb = b.predictionBlocks[i];
                        out << QString("  PU %1: x=%2, y=%3, w=%4, h=%5, mode=%6\n")
                               .arg(i).arg(pb.x).arg(pb.y).arg(pb.width).arg(pb.height)
                               .arg(pb.resolvedMode ? QString::number(*pb.resolvedMode) : "N/A");
                    }
                    break;
                }
            }
        } else {
            out << "All Decoded Blocks:\n";
            out << "Index,X,Y,Width,Height,PredictionMode,Transform,ChromaMode\n";
            for(qsizetype i = 0; i < blocks.size(); ++i) {
                const auto& b = blocks[i];
                out << QString("%1,%2,%3,%4,%5,\"%6\",\"%7\",\"%8\"\n")
                       .arg(i).arg(b.geometry.x()).arg(b.geometry.y()).arg(b.geometry.width()).arg(b.geometry.height())
                       .arg(b.predictionMode).arg(b.transform).arg(b.chromaModeLabel);
            }
        }
    }

    void Canvas::clearPicture() { samples={};filterStages.reset();edges=sqa::EdgeMap(0,0);interLeaves.clear();chromaLeaves.clear();predictionReferences={};referenceView.reset();referenceImage={};codingNodes.clear();codingPaths.clear();cycleSelection=false;fitPicture();closeDetails();motionVectors.clear();chromaBlocks={};reconstruction={};prediction={};yuv={};deblockedImage={};saoImage={};residual={};transforms.clear();selectedPixel.reset();blocks.clear();selectedBlock.reset();decodeState.clear();updateDetailActionEnabled();update(); }

    void Canvas::setPicture(const DecodedPictureView& picture) {
        samples=picture.samples;filterStages=picture.filterStages;edges=picture.edges;interLeaves=picture.interLeaves;chromaLeaves=picture.chromaLeaves;predictionReferences=picture.predictionReferences;referenceView.reset();referenceImage={};
        codingNodes=picture.codingNodes;codingPaths=picture.codingPaths;cycleSelection=false;
        detailKey.clear();
        ctuSize=picture.ctuSize;
        currentQp=picture.qp;
        if(reconstruction.size()!=picture.reconstruction.size())fitPicture();
        closeDetails();motionVectors=picture.motionVectors;chromaBlocks=picture.chromaBlocks;reconstruction=picture.reconstruction;
        if(samples[0] && samples[1] && samples[2])
            reconstruction=yuvImage(*samples[0],*samples[1],*samples[2]);
        prediction=picture.prediction;yuv=picture.yuv;deblockedImage={};saoImage={};
        if(filterStages){
            deblockedImage=yuvImage(filterStages->deblocked[0],filterStages->deblocked[1],filterStages->deblocked[2]);
            saoImage=yuvImage(filterStages->sao[0],filterStages->sao[1],filterStages->sao[2]);
        }
        residual=picture.residual;transforms=picture.transforms;selectedPixel.reset();blocks=picture.blocks;selectedBlock.reset();decodeState=picture.state;updateDetailActionEnabled();update();
    }

    void Canvas::paintEvent(QPaintEvent*) {
        QPainter p(this);p.fillRect(rect(),Qt::black);p.setPen(QColor(190,194,200));
        if(!detailVisible){auto font=QFontDatabase::systemFont(QFontDatabase::FixedFont);font.setPixelSize(14);p.setFont(font);}
        QString heading=mode;
        if(referenceView)heading=QString("YUV · Filtered reference · Frame %1").arg(referenceView->frameIndex);
        p.drawText(14,24,detailVisible && selectedPixel?QString("%1 block (%2, %3) details").arg(heading).arg(selectedPixel->x()).arg(selectedPixel->y()):heading);
        if(!detailVisible){
            auto font=QFontDatabase::systemFont(QFontDatabase::FixedFont);font.setPixelSize(11);p.setFont(font);
            const auto* source=activeImage();
            QString scaleText=source && !source->isNull()?QString("%1x  %2 pixels|").arg(double(pictureRect().width())/source->width(),0,'f',2).arg(ctuSize):QString();
            p.drawText(rect().adjusted(400,4,-12,0),Qt::AlignTop|Qt::AlignRight,scaleText);
            QString rightClickHint = "Right-click selection for details";
            if(mode == "Ref") {
                if(interLeaves.empty() || (selectedPixel && !isInterPixel(*selectedPixel))) {
                    rightClickHint = "Intra block: right-click unavailable in Ref mode";
                } else {
                    rightClickHint = "Right-click inter block for reference details";
                }
            }
            p.drawText(rect().adjusted(8,0,-8,-3),Qt::AlignBottom|Qt::AlignRight,rightClickHint);
            if(mode=="Loop Filter"){
                QRect lRect(rect().right()-25,28,16,16);p.setPen(QColor(160,160,160));p.drawRect(lRect);p.drawText(lRect,Qt::AlignCenter,"L");
            }
        }
        if(detailVisible){p.drawText(rect().adjusted(8,0,-8,-3),Qt::AlignBottom|Qt::AlignRight,"Right-click anywhere to go back");p.drawText(rect().adjusted(400,4,-12,0),Qt::AlignTop|Qt::AlignRight,QString("%1x").arg(details->scale,0,'f',2));return;}
        const auto* image=activeImage();const auto target=pictureRect();
        if(image && !image->isNull()) {
            p.setClipRect(imageViewport());
            p.setRenderHint(QPainter::SmoothPixmapTransform,false);if(showPicture)p.drawImage(target, (selectedComponent == "YUV" || selectedComponent.isEmpty()) ? *image : extractComponentImage(*image, selectedComponent));
            const auto sx=double(target.width())/image->width(),sy=double(target.height())/image->height();
            auto mapped=[&](QRect r){return QRectF(target.x()+r.x()*sx,target.y()+r.y()*sy,r.width()*sx,r.height()*sy);};
            QFont labelFont=QFontDatabase::systemFont(QFontDatabase::FixedFont);labelFont.setPixelSize(11);p.setFont(labelFont);
            const auto vp = imageViewport();
            const auto visibleImgRect = sqa::CanvasRenderers::calculateVisibleImageRect(vp, target, sx, sy, image->width(), image->height());
            if(layer("Block Info") && mode=="CodingFlow") {
                sqa::CanvasRenderers::renderCodingFlow(p, *this, vp, mapped, visibleImgRect);
            }
            if((mode=="Prediction" || mode=="Ref") && layer("Block Info")){
                sqa::CanvasRenderers::renderPredictionSkipHatching(p, *this, vp, mapped, visibleImgRect);
            }
            if(layer("Block Split Grid")){
                sqa::CanvasRenderers::renderBlockSplitGrid(p, *this, vp, mapped, visibleImgRect);
            }
            if(mode=="Loop Filter"){
                sqa::CanvasRenderers::renderLoopFilterEdges(p, *this, vp, mapped, visibleImgRect);
            }

            if(mode=="Transform" && layer("Block Info")){
                sqa::CanvasRenderers::renderTransformInfo(p, *this, vp, mapped, visibleImgRect);
            }
            if(mode=="Reconstruction" && layer("Block Info")){
                sqa::CanvasRenderers::renderReconstructionInfo(p, *this, vp, mapped, visibleImgRect);
            }
            if(mode=="SAO Filter" && layer("Block Info")){
                sqa::CanvasRenderers::renderSaoFilterInfo(p, *this, vp, mapped, image, target);
            }

            if(layer("Block Grid")){
                p.setPen(QPen(QColor(19,112,217),1.0)); // CTU boundary line width (1.0)
                for(int x=0;x<=image->width();x+=int(ctuSize))p.drawLine(QPointF(target.x()+x*sx,target.top()),QPointF(target.x()+x*sx,target.y()+target.height()));
                for(int y=0;y<=image->height();y+=int(ctuSize))p.drawLine(QPointF(target.left(),target.y()+y*sy),QPointF(target.x()+target.width(),target.y()+y*sy));
            }
            if(layer("Picture Boundary")){p.setPen(QPen(QColor(190,65,65),1));p.drawRect(target);}
            if(layer("Pixel Grid") && sx>=8 && sy>=8){p.setPen(QPen(QColor(48,48,48),1));for(int x=1;x<image->width();++x)p.drawLine(QPointF(target.x()+x*sx,target.top()),QPointF(target.x()+x*sx,target.bottom()));for(int y=1;y<image->height();++y)p.drawLine(QPointF(target.left(),target.y()+y*sy),QPointF(target.right(),target.y()+y*sy));}
            sqa::CanvasRenderers::renderPredictionInfo(p, *this, vp, mapped, image, target, sx, sy, visibleImgRect);

            if(showInfo){
                p.setClipping(false);
                p.setPen(QColor(195,195,195));
                for(int x=0;x<image->width();x+=int(ctuSize)){
                    const int px=target.x()+qRound((x+ctuSize/2.)*sx);
                    if(px>0 && px<width())p.drawText(px-10,target.y()-5,number(x/int(ctuSize)));
                }
                for(int y=0;y<image->height();y+=int(ctuSize)){
                    const int py=target.y()+qRound((y+ctuSize/2.)*sy);
                    if(py>40 && py<height()-25)p.drawText(target.x()-24,py,number(y/int(ctuSize)));
                }
                p.setClipRect(imageViewport());
            }

            if(showInfo) {
                sqa::CanvasRenderers::renderSelectionAndHover(p, *this, vp, mapped);
            }

            return;
        }
        p.setPen(QColor(120,128,140));
        const auto text=file.isEmpty()?"Open an SVAC bitstream\nFile > Open or drop a file here":decodeState.isEmpty()?"No decoded picture for this selection":QString("%1 view is not available yet\n%2").arg(mode,decodeState);
        p.drawText(rect().adjusted(30,40,-30,-40),Qt::AlignCenter,text);
    }

    std::optional<QPoint> Canvas::picturePoint(const QPoint& widgetPoint) const {
        const auto target=pictureRect();const auto* image=activeImage();if(!image || image->isNull() || !imageViewport().contains(widgetPoint) || !target.contains(widgetPoint))return {};
        return QPoint(qBound(0,(widgetPoint.x()-target.x())*image->width()/qMax(1,target.width()),image->width()-1),qBound(0,(widgetPoint.y()-target.y())*image->height()/qMax(1,target.height()),image->height()-1));
    }

    void Canvas::mousePressEvent(QMouseEvent* event) {
        setFocus();
        if((event->button()==Qt::MiddleButton || event->button()==Qt::LeftButton) && !detailVisible) {
            dragStartPos = event->position().toPoint();
            if(event->button()==Qt::MiddleButton) {
                panning = true;
                lastPan = event->position().toPoint();
                setCursor(Qt::ClosedHandCursor);
                return;
            }
        }
        if(event->button()==Qt::RightButton && detailVisible){closeDetails();return;}
        if(event->button()==Qt::RightButton) {
            if(mode=="CodingFlow") return; // CodingFlow mode: no action on right click
            if(mode=="Ref") {
                const auto point = picturePoint(event->position().toPoint());
                if(point) {
                    if(!isInterPixel(*point)) return; // Ref mode: right-click disabled on Intra blocks/frames
                    if(pixelSelected) pixelSelected(*point);
                    openDetails();
                    return;
                }
                if(selectedPixel && isInterPixel(*selectedPixel)) openDetails();
                return;
            }
            if(const auto point = picturePoint(event->position().toPoint()); point && pixelSelected) {
                pixelSelected(*point);
            }
            if(openDetails())return;
            QMenu menu(this);auto* modeMenu=menu.addMenu("Mode");
            const QStringList names={"CodingFlow","Prediction","Ref","Transform","Reconstruction","Loop Filter","SAO Filter","Adaptive Filter","YUV","Info Overlays","Simple Motion"};
            for(const auto& name:names){auto* action=modeMenu->addAction(name);action->setCheckable(true);action->setChecked(name==mode);connect(action,&QAction::triggered,this,[this,name]{if(modeRequested)modeRequested(name);});}
            menu.addSeparator();menu.addAction("Fit picture",this,[this]{fitPicture();});menu.exec(event->globalPosition().toPoint());
        }
    }

    void Canvas::mouseMoveEvent(QMouseEvent* event) {
        if(!panning && (event->buttons() & Qt::LeftButton) && !detailVisible) {
            if((event->position().toPoint() - dragStartPos).manhattanLength() > 3) {
                panning = true;
                leftDragging = true;
                lastPan = event->position().toPoint();
                setCursor(Qt::ClosedHandCursor);
            }
        }
        if(panning) {
            pan += event->position().toPoint() - lastPan;
            lastPan = event->position().toPoint();
            update();
            return;
        }
        if(!detailVisible) {
            const auto pt = picturePoint(event->position().toPoint());
            if(pt == lastHoverPt) return;
            lastHoverPt = pt;
            std::optional<QRect> newHover;
            if(pt) {
                if(hoveredBlock && hoveredBlock->contains(*pt)) {
                    newHover = hoveredBlock;
                } else {
                    if(mode == "Transform" && transformTreeFilter == TransformTreeFilter::C && !chromaLeaves.empty()) {
                        const auto it = std::find_if(chromaLeaves.begin(), chromaLeaves.end(), [&](const auto& cl){
                            const QRect r(int(cl.geometry.x), int(cl.geometry.y), int(cl.geometry.width), int(cl.geometry.height));
                            return r.contains(*pt);
                        });
                        if(it != chromaLeaves.end()) newHover = QRect(int(it->geometry.x), int(it->geometry.y), int(it->geometry.width), int(it->geometry.height));
                    } else {
                        const auto it = std::find_if(blocks.begin(), blocks.end(), [&](const auto& b){
                            return b.geometry.contains(*pt);
                        });
                        if(it != blocks.end()) newHover = it->geometry;
                    }
                }
            }
            if(newHover != hoveredBlock) {
                hoveredBlock = newHover;
                update();
            }
            if(pixelHovered) pixelHovered(pt);
        }
    }

    void Canvas::mouseReleaseEvent(QMouseEvent* event) {
        if(panning) {
            panning = false;
            unsetCursor();
            if(leftDragging) {
                leftDragging = false;
                return;
            }
        }
        if(event->button()==Qt::LeftButton && !detailVisible) {
            if(const auto point = picturePoint(event->position().toPoint()); point && pixelSelected) {
                cycleSelection = (selectedPixel==point);
                pixelSelected(*point);
                cycleSelection = false;
            }
        }
    }

    void Canvas::leaveEvent(QEvent* event) {
        lastHoverPt.reset();
        if(hoveredBlock.has_value()) {
            hoveredBlock.reset();
            update();
        }
        if(pixelHovered) pixelHovered(std::nullopt);
        QWidget::leaveEvent(event);
    }

    void Canvas::wheelEvent(QWheelEvent* event) {
        if(!detailVisible && event->angleDelta().y()){
            zoomAt(event->position().toPoint(), std::pow(1.25, event->angleDelta().y() / 120.0));
            event->accept();
        } else event->ignore();
    }

    void Canvas::keyPressEvent(QKeyEvent* event) {
        if(event->key()==Qt::Key_Home){fitPicture();event->accept();}
        else if(event->key()==Qt::Key_Escape && fsAction && fsAction->isChecked()){fsAction->setChecked(false);event->accept();}
        else QWidget::keyPressEvent(event);
    }

