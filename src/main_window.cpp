#include "main_window.h"
#include "core/picture_decode.h"
#include <limits>
#include <numeric>
#include <QScreen>
#include <QGuiApplication>

#ifndef SQA_VERSION_STRING
#define SQA_VERSION_STRING "1.2.3"
#endif

    void MainWindow::updateHoverPixel(const std::optional<QPoint>& pt) {
        if(!selectionValues[10] || !selectionValues[11]) return;
        if(!pt) {
            if(selectionValues[10]->text() != "N/A") selectionValues[10]->setText("N/A");
            if(selectionValues[11]->text() != "N/A") selectionValues[11]->setText("N/A");
            return;
        }
        const QString ptStr = QString("%1,%2").arg(pt->x()).arg(pt->y());
        if(selectionValues[10]->text() != ptStr) selectionValues[10]->setText(ptStr);
        const int ctuSize = int(canvas->ctuSize > 0 ? canvas->ctuSize : 64);
        const int bx = (pt->x() % ctuSize) / 4;
        const int by = (pt->y() % ctuSize) / 4;
        int zScan = 0;
        for(int bit = 0; bit < 6; ++bit) {
            zScan |= ((bx >> bit) & 1) << (2 * bit);
            zScan |= ((by >> bit) & 1) << (2 * bit + 1);
        }
        const QString zStr = QString::number(zScan);
        if(selectionValues[11]->text() != zStr) selectionValues[11]->setText(zStr);
    }


    void MainWindow::refreshSelectionPanel(){
        if(!selectionValues[0])return;
        std::array<QString, 24> newTexts;
        newTexts.fill("N/A");

        const int row = currentDecodePictureIndex();
        if(row < 0 || std::size_t(row) >= pictures.size()) {
            for(int i = 0; i < 24; ++i) {
                if(selectionValues[i] && selectionValues[i]->text() != newTexts[i]) selectionValues[i]->setText(newTexts[i]);
            }
            return;
        }

        const auto& pictureEntry = pictures[std::size_t(row)];
        const auto& prefix = pictureEntry.prefix;

        // 1. Picture / Stream level (Left Group, 8 rows)
        int picW = prefix.width;
        int picH = prefix.height;
        if(picW <= 0 && !canvas->reconstruction.isNull()) picW = canvas->reconstruction.width();
        if(picH <= 0 && !canvas->reconstruction.isNull()) picH = canvas->reconstruction.height();
        if(picW > 0) newTexts[0] = QString::number(picW);
        if(picH > 0) newTexts[1] = QString::number(picH);

        newTexts[2] = QString::number(pictures.size());

        QString colorFormat = "4:2:0";
        if(pictureEntry.sequenceNal && sequences.contains(*pictureEntry.sequenceNal)) {
            const auto& seq = sequences.at(*pictureEntry.sequenceNal);
            if(seq.chromaFormat == 0) colorFormat = "4:0:0";
            else if(seq.chromaFormat == 1) colorFormat = "4:2:0";
            else if(seq.chromaFormat == 2) colorFormat = "4:2:2";
            else if(seq.chromaFormat == 3) colorFormat = "4:4:4";
        }
        newTexts[3] = colorFormat;

        int bitDepth = prefix.bitDepth;
        if(bitDepth <= 0 && pictureEntry.sequenceNal && sequences.contains(*pictureEntry.sequenceNal))
            bitDepth = int(sequences.at(*pictureEntry.sequenceNal).bitDepth);
        if(bitDepth > 0) newTexts[4] = QString("%1,%2").arg(bitDepth).arg(bitDepth);
        newTexts[5] = "0,0";

        int patchIdx = 0;
        for(const auto& patch : patches) {
            if(patch.picture == std::size_t(row)) {
                patchIdx = int(patch.header.index);
                break;
            }
        }
        const QString typeStr = (prefix.codingType == 1) ? "I" : (prefix.codingType == 2) ? "P" : (prefix.codingType == 3) ? "B" : "?";
        newTexts[6] = QString("%1 - %2").arg(patchIdx).arg(typeStr);

        int qpY = prefix.qp;
        bool qpAvailable = prefix.referencePrefixComplete;
        const auto patchForPicture = std::find_if(patches.begin(), patches.end(), [&](const auto& patch) {
            return patch.picture == std::size_t(row);
        });
        if(patchForPicture != patches.end() && patchForPicture->header.headerComplete)
            qpY = int(patchForPicture->header.qp);
        else qpAvailable = false;
        if(canvas->selectedBlock) {
            const bool qpScopeKnown=pictureEntry.sequenceNal && sequences.contains(*pictureEntry.sequenceNal) &&
                pictureEntry.parametersNal && parameters.contains(*pictureEntry.parametersNal) &&
                sqa::effectiveCuQpIsUniform(sequences.at(*pictureEntry.sequenceNal),parameters.at(*pictureEntry.parametersNal));
            const bool exactSelectedCu=row>=0 && row<int(decodedPictures().size()) &&
                std::any_of(decodedPictures()[row].blocks.begin(),decodedPictures()[row].blocks.end(),[&](const auto& block){return block.geometry==*canvas->selectedBlock;});
            if(!qpScopeKnown || !exactSelectedCu)qpAvailable=false; // Do not present patch QP as an unknown or parent-node CU QP.
        }
        if(qpAvailable && bitDepth > 0) {
            const int qpCb = sqa::chromaQp(qpY, prefix.chromaDeltaCb, unsigned(bitDepth));
            const int qpCr = sqa::chromaQp(qpY, prefix.chromaDeltaCr, unsigned(bitDepth));
            newTexts[7] = QString("%1/%2/%3").arg(qpY).arg(qpCb).arg(qpCr);
        } else newTexts[7] = "Unavailable";

        // 2. Pixel & Z-scan & CTB & CU (Middle Group, 8 rows)
        std::optional<QPoint> targetPixel = currentHoverPixel;
        if(!targetPixel && canvas->selectedPixel) {
            targetPixel = canvas->selectedPixel;
        }
        if(!targetPixel && canvas->selectedBlock) {
            targetPixel = canvas->selectedBlock->center();
        }

        const int ctuSize = int(canvas->ctuSize > 0 ? canvas->ctuSize : 64);

        if(targetPixel) {
            const QPoint pt = *targetPixel;
            newTexts[10] = QString("%1,%2").arg(pt.x()).arg(pt.y());

            const int bx = (pt.x() % ctuSize) / 4;
            const int by = (pt.y() % ctuSize) / 4;
            int zScan = 0;
            for(int bit = 0; bit < 6; ++bit) {
                zScan |= ((bx >> bit) & 1) << (2 * bit);
                zScan |= ((by >> bit) & 1) << (2 * bit + 1);
            }
            newTexts[11] = QString::number(zScan);
        }

        std::optional<QRect> activeBlock = canvas->selectedBlock;
        QPoint blockPt = targetPixel ? *targetPixel : QPoint(0, 0);
        if(activeBlock) {
            blockPt = activeBlock->center();
        }

        if(activeBlock || targetPixel) {
            const int cols = (picW > 0 ? picW : 1) / ctuSize + ((picW % ctuSize) ? 1 : 0);
            const int ctbCol = blockPt.x() / ctuSize;
            const int ctbRow = blockPt.y() / ctuSize;
            const int ctbAddr = ctbRow * cols + ctbCol;
            newTexts[8] = QString::number(ctbAddr);
            newTexts[9] = QString("%1,%2").arg(ctbCol).arg(ctbRow);
        }

        if(activeBlock) {
            const QRect r = *activeBlock;
            newTexts[12] = QString("%1,%2").arg(r.x()).arg(r.y());

            int depth = -1;
            for(const auto& n : canvas->codingNodes) {
                if(QRect(n.x, n.y, n.width, n.height) == r) {
                    depth = int(n.cuDepth);
                    break;
                }
            }
            newTexts[13] = depth < 0 ? QString("%1x%2,N/A").arg(r.width()).arg(r.height())
                                      : QString("%1x%2,%3").arg(r.width()).arg(r.height()).arg(depth);

            const QPoint detailPt = canvas->selectedPixel.value_or(blockPt);
            QStringList predModes;
            bool tuHasSbt = false;
            bool tuHasSt = false;
            const auto selectedInterLeaf=std::find_if(canvas->interLeaves.begin(),canvas->interLeaves.end(),[&](const auto& leaf){
                const QRect leafGeometry(int(leaf.geometry.x),int(leaf.geometry.y),int(leaf.geometry.width),int(leaf.geometry.height));
                return r.contains(leafGeometry) && leafGeometry.contains(detailPt);
            });
            if(selectedInterLeaf!=canvas->interLeaves.end()) tuHasSbt=selectedInterLeaf->sbtTransform;
            for(const auto& b : canvas->blocks) {
                if(!r.contains(b.geometry)) continue;
                QString leafMode;
                const auto inter=std::find_if(canvas->interLeaves.begin(),canvas->interLeaves.end(),[&](const auto& leaf){
                    const auto& g=leaf.geometry;
                    return b.geometry==QRect(int(g.x),int(g.y),int(g.width),int(g.height));
                });
                if(inter!=canvas->interLeaves.end())
                    leafMode=QString::fromLatin1(sqa::predictionName(inter->predictionClass));
                else if(isPcmLumaBlock(b))
                    leafMode="PCM";
                else if(prefix.codingType==1 || !b.intra.empty() || !b.predictionBlocks.empty() ||
                        b.predictionMode.startsWith("SAWP",Qt::CaseInsensitive) || b.predictionMode.contains("Intra",Qt::CaseInsensitive))
                    leafMode="Intra";
                if(!leafMode.isEmpty() && !predModes.contains(leafMode))predModes.append(leafMode);
            }
            QString predMode=predModes.size()==1?predModes.front():predModes.size()>1?"Mixed":"N/A";
            for(const auto& t : canvas->transforms) {
                if(t.component == 0 && t.geometry.contains(detailPt) && t.hasSecondaryTransform) {
                    tuHasSt = true;
                    break;
                }
            }
            newTexts[14] = predMode;

            QStringList splits;
            bool pathAvailable = false;
            for(const auto& path : canvas->codingPaths) {
                const auto selectedNode = std::find_if(path.begin(), path.end(), [&](const auto& entry) {
                    return QRect(entry.geometry.x, entry.geometry.y, entry.geometry.width, entry.geometry.height) == r;
                });
                if(selectedNode == path.end()) continue;
                pathAvailable = true;
                const auto selectedDepth = std::size_t(std::distance(path.begin(), selectedNode));
                for(std::size_t i = 0; i < selectedDepth; ++i) {
                    switch(path[i].split) {
                    case sqa::SplitMode::Qt: splits.append("QT"); break;
                    case sqa::SplitMode::BtVertical:
                    case sqa::SplitMode::BtHorizontal: splits.append("BT"); break;
                    case sqa::SplitMode::EqtVertical: splits.append("EQT-V"); break;
                    case sqa::SplitMode::EqtHorizontal: splits.append("EQT-H"); break;
                    case sqa::SplitMode::None: break;
                    }
                }
                break;
            }
            newTexts[15] = pathAvailable ? (splits.isEmpty() ? "None" : splits.join("->")) : "N/A";

            // Resolve the PU from decoded geometry and the selected pixel.
            newTexts[16] = "N/A";
            newTexts[17] = "N/A";
            newTexts[18] = "NA";
            const auto selectedViewBlock = std::find_if(canvas->blocks.cbegin(), canvas->blocks.cend(), [&](const auto& b) {
                return b.geometry.contains(detailPt);
            });
            if(selectedViewBlock != canvas->blocks.cend()) {
                const auto selectedPu = std::find_if(selectedViewBlock->predictionBlocks.begin(), selectedViewBlock->predictionBlocks.end(), [&](const auto& pu) {
                    return QRect(int(pu.x), int(pu.y), int(pu.width), int(pu.height)).contains(detailPt);
                });
                if(selectedPu != selectedViewBlock->predictionBlocks.end()) {
                    const QRect puRect(int(selectedPu->x), int(selectedPu->y), int(selectedPu->width), int(selectedPu->height));
                    const QRect cuRect = selectedViewBlock->geometry;
                    const int w = puRect.width(), h = puRect.height();
                    if(puRect == cuRect) newTexts[16] = "2Nx2N";
                    else if(w == cuRect.width() && h * 2 == cuRect.height()) newTexts[16] = "2NxN";
                    else if(h == cuRect.height() && w * 2 == cuRect.width()) newTexts[16] = "Nx2N";
                    else if(w * 2 == cuRect.width() && h * 2 == cuRect.height()) newTexts[16] = "NxN";
                    else newTexts[16] = "DT PU";
                    newTexts[17] = QString("%1x%2").arg(w).arg(h);
                    if(selectedViewBlock->intraPartition && selectedViewBlock->intraPartition->split) {
                        const auto& dt = *selectedViewBlock->intraPartition;
                        if(dt.horizontal)
                            newTexts[18] = dt.quarter ? "2NxhN" : (dt.asymmetric ? "2NxnD" : "2NxnU");
                        else
                            newTexts[18] = dt.quarter ? "hNx2N" : (dt.asymmetric ? "nRx2N" : "nLx2N");
                    }
                } else {
                    const auto inter = std::find_if(canvas->interLeaves.cbegin(), canvas->interLeaves.cend(), [&](const auto& leaf) {
                        const auto& g = leaf.geometry;
                        return selectedViewBlock->geometry == QRect(int(g.x), int(g.y), int(g.width), int(g.height));
                    });
                    if(inter != canvas->interLeaves.cend()) {
                        // CModel initializes Inter pb_part to 2Nx2N; decode_part_size
                        // is only invoked in its Intra branch. A non-DT CU has no PU Type.
                        newTexts[16] = "2Nx2N";
                        newTexts[17] = QString("%1x%2").arg(inter->geometry.width).arg(inter->geometry.height);
                    }
                }
            } else {
                newTexts[16] = "2Nx2N";
                newTexts[17] = QString("%1x%2").arg(r.width()).arg(r.height());
                newTexts[18] = "NA";
            }

            bool foundTu = false;
            int tuDepth = 0;
            for(const auto& t : canvas->transforms) {
                if(t.component == 0 && t.geometry.contains(detailPt)) {
                    foundTu = true;
                    if(t.depth) tuDepth = int(*t.depth);
                    newTexts[20] = QString("%1x%2").arg(t.geometry.width()).arg(t.geometry.height());
                    break;
                }
            }
            if(!foundTu) {
                newTexts[20] = QString("%1x%2").arg(r.width()).arg(r.height());
            }
            newTexts[19] = QString::number(tuDepth);
            QStringList tuTypes;
            if(tuHasSbt) tuTypes.append("SBT");
            if(tuHasSt) tuTypes.append("ST");
            newTexts[21] = tuTypes.isEmpty() ? "NA" : tuTypes.join("+");

            if(predMode == "Intra" || predMode == "PCM") {
                newTexts[22] = "N/A";
                newTexts[23] = "N/A";
            } else {
                // A selected parent CU may contain varying 4x4 motion fields. Keep
                // its CU geometry for size/path, but resolve MV/ref from the clicked
                // pixel so Selection Info follows the highlighted PU/subblock.
                const QPoint motionPt = canvas->selectedPixel.value_or(blockPt);
                bool foundL0 = false;
                bool foundL1 = false;
                for(const auto& mv : canvas->motionVectors) {
                    if(mv.predictionBlock.contains(motionPt)) {
                        const QString mvStr = QString("%1,%2 => %3").arg(mv.displacement.x()).arg(mv.displacement.y()).arg(mv.referenceIndex);
                        if(mv.list == 0 && !foundL0) {
                            newTexts[22] = mvStr;
                            foundL0 = true;
                        } else if(mv.list == 1 && !foundL1) {
                            newTexts[23] = mvStr;
                            foundL1 = true;
                        }
                    }
                }
                if(!foundL0) newTexts[22] = "N/A";
                if(!foundL1) newTexts[23] = "N/A";
            }
        }

        for(int i = 0; i < 24; ++i) {
            if(selectionValues[i] && selectionValues[i]->text() != newTexts[i]) {
                selectionValues[i]->setText(newTexts[i]);
            }
        }
    }


    void MainWindow::addRecentFile(const QString& path) {
        if(path.isEmpty()) return;
        QSettings s;
        QStringList list = s.value("recent/files").toStringList();
        list.removeAll(path);
        list.prepend(path);
        while(list.size() > 10) list.removeLast();
        s.setValue("recent/files", list);
        s.setValue("recent/lastDir", QFileInfo(path).absolutePath());
        updateRecentFilesMenu();
    }


    void MainWindow::updateRecentFilesMenu() {
        if(!recentMenu) return;
        recentMenu->clear();
        QSettings s;
        const QStringList list = s.value("recent/files").toStringList();
        for(const auto& file : list) {
            if(file.isEmpty()) continue;
            auto* action = recentMenu->addAction(QFileInfo(file).fileName(), this, [this, file]{
                addRecentFile(file);
                openFile(file);
            });
            action->setToolTip(file);
        }
        if(!list.isEmpty()) {
            recentMenu->addSeparator();
            recentMenu->addAction("Clear Recent", this, [this]{
                QSettings s;
                s.remove("recent/files");
                updateRecentFilesMenu();
            });
        } else {
            auto* emptyAction = recentMenu->addAction("No Recent Files");
            emptyAction->setEnabled(false);
        }
    }


    void MainWindow::updateRecentYuvMenu() {
        if(!recentYuvMenu) return;
        recentYuvMenu->clear();
        for(const auto& file : yuvDiff.recentFiles) {
            if(file.isEmpty()) continue;
            auto* act = recentYuvMenu->addAction(QFileInfo(file).fileName(), this, [this, file]{
                if(yuvDiff.openYuvFile(file)) {
                    statusBar()->showMessage(QString("Opened debug YUV: %1 (%2 bytes)").arg(file).arg(yuvDiff.fileSize()));
                    updateRecentYuvMenu();
                    if(streamViewWidget) runFullStreamAnalysis();
                }
            });
            act->setToolTip(file);
        }
        if(!yuvDiff.recentFiles.isEmpty()) {
            recentYuvMenu->addSeparator();
            recentYuvMenu->addAction("Clear Recent", this, [this]{
                yuvDiff.clearRecentFiles();
                updateRecentYuvMenu();
            });
        } else {
            auto* empty = recentYuvMenu->addAction("No Recent Files");
            empty->setEnabled(false);
        }
    }


    void MainWindow::updateStreamFrames() {
        streamFrames.clear();
        std::vector<int> refUsage(pictures.size(), 0);
        for(std::size_t i = 0; i < pictures.size() && i < references.size(); ++i) {
            for(const auto ref : sqa::activeResolvedReferencePictures(references[i]))
                if(ref < refUsage.size()) refUsage[ref]++;
        }

        for(std::size_t i = 0; i < pictures.size(); ++i) {
            sqa::StreamFrameItem item;
            item.decodeIndex = i;
            if(pictures[i].sequenceNal && sequences.contains(*pictures[i].sequenceNal))
                item.libraryPicture=sequences.at(*pictures[i].sequenceNal).libraryStream;
            if(item.libraryPicture)item.libraryIndex=pictures[i].prefix.libraryPictureIndex;
            item.displayIndex = int(i);
            const auto displayPoc=sqa::displayPocFromMotionDistance(i<distances.size()?distances[i]:std::nullopt);
            if(displayPoc) {
                item.displayIndex = int(*displayPoc);
                item.poc = item.displayIndex;
                item.displayOrderKnown = true;
                item.pocKnown = true;
            } else if(i < references.size() && references[i].logicalDoi) {
                item.displayIndex = int(*references[i].logicalDoi);
                item.displayOrderKnown = false;
                item.pocKnown = false;
            }
            item.codingType = pictures[i].prefix.codingType; // 1: I, 2: P, 3: B
            item.tid = int(pictures[i].prefix.layer);
            item.qp = int(pictures[i].prefix.qp);
            item.refUsageCount = refUsage[i];
            item.isNewSequence = (i == 0);

            if(pictures[i].headerNal < nals.size()) {
                const auto startOffset = nals[pictures[i].headerNal].offset;
                const auto endOffset = (i + 1 < pictures.size() && pictures[i + 1].headerNal < nals.size())
                                           ? nals[pictures[i + 1].headerNal].offset
                                           : (nals.empty() ? 0 : nals.back().offset + nals.back().size);
                item.fileBytes = std::max<std::int64_t>(0, std::int64_t(endOffset - startOffset));
            }

            if(i < references.size()) {
                item.references=sqa::activeResolvedReferencePictures(references[i]);
                // Keep the two lists apart so the stream view can show which
                // reference belongs to L0 and which to L1.
                for(const auto& reference : references[i].lists[0]) {
                    if(!reference.active || !reference.picture) continue;
                    if(std::find(item.referencesList0.begin(), item.referencesList0.end(), *reference.picture) == item.referencesList0.end())
                        item.referencesList0.push_back(*reference.picture);
                }
                for(const auto& reference : references[i].lists[1]) {
                    if(!reference.active || !reference.picture) continue;
                    if(std::find(item.referencesList1.begin(), item.referencesList1.end(), *reference.picture) == item.referencesList1.end())
                        item.referencesList1.push_back(*reference.picture);
                }
            }

            if(i < decodedPictures().size()) {
                const auto& d = decodedPictures()[i];
                // DPB/Stream reference thumbnails must be the filtered picture
                // used by inter prediction; never substitute pre-filter output.
                const auto& img = d.yuv;
                if(!img.isNull()) {
                    item.thumbnail = img;
                }
            }

            streamFrames.push_back(std::move(item));
        }

        sqa::computeHierarchyLevels(streamFrames);

        const int decIdx = currentDecodePictureIndex();
        if(streamViewWidget) streamViewWidget->setFrames(streamFrames, decIdx);
    }


    int MainWindow::currentDecodePictureIndex() const {
        if(!frames) return -1;
        const int row = frames->currentRow();
        if(row < 0 || row >= frames->count()) return -1;
        const auto* item = frames->item(row);
        if(item && item->data(Qt::UserRole + 1).isValid())
            return item->data(Qt::UserRole + 1).toInt();
        return row;
    }

    int MainWindow::rowForDecodePictureIndex(int decodeIndex) const {
        if(decodeIndex < 0) return -1;
        const auto order = sqa::streamPictureDecodeOrder(
            pictures.size(), streamFrames,
            streamViewWidget && streamViewWidget->isDisplayOrder());
        return sqa::streamPictureRowForDecodeIndex(order, std::size_t(decodeIndex));
    }

    void MainWindow::runFullStreamAnalysis() {
        if(pictures.empty()) return;
        statusBar()->showMessage("Running full stream analysis and decoding...");
        decodePictureUpTo(pictures.size() - 1);
        updateStreamFrames();

        for(auto& frame:streamFrames)frame.metricValid=false;
        yuvDiff.frameFormats.clear();
        yuvDiff.uniformFormatFallback=true;
        if(yuvDiff.isLoaded()) {
            for(std::size_t i=0;i<streamFrames.size() && i<pictures.size();++i) {
                const auto index=sqa::metricReferenceFrameIndex(streamFrames[i],yuvDiff.isDisplayOrder);
                if(!index)continue;
                const auto& picture=pictures[i];
                if(!picture.sequenceNal || !sequences.contains(*picture.sequenceNal) || !picture.prefix.syntax.complete) {
                    yuvDiff.uniformFormatFallback=false;continue;
                }
                const auto& seq=sequences.at(*picture.sequenceNal);
                if(picture.prefix.layer>=seq.layers.size()){yuvDiff.uniformFormatFallback=false;continue;}
                const auto& layer=seq.layers[picture.prefix.layer];
                if(yuvDiff.useCrop && (picture.prefix.width!=layer.width || picture.prefix.height!=layer.height)) {
                    yuvDiff.uniformFormatFallback=false;continue;
                }
                const sqa::ReferenceYuvFormat format{
                    int(yuvDiff.useCrop?layer.displayWidth:picture.prefix.width),
                    int(yuvDiff.useCrop?layer.displayHeight:picture.prefix.height),
                    int(yuvDiff.useStreamBitDepth?seq.bitDepth:yuvDiff.bitDepth)};
                if(!format.bytes()){yuvDiff.uniformFormatFallback=false;continue;}
                if(const auto found=yuvDiff.frameFormats.find(*index);found!=yuvDiff.frameFormats.end() && found->second!=format) {
                    yuvDiff.frameFormats.clear();yuvDiff.uniformFormatFallback=false;break;
                }
                yuvDiff.frameFormats[*index]=format;
            }

            // MetricView publishes PSNR and SSIM as one six-series result.
            // SSIM uses complete 8x8 windows for every plane; 4:2:0 chroma
            // therefore requires at least a 16x16 luma picture. Do not let
            // computeSsim's empty-window fallback (1.0) appear as a real
            // perfect score for smaller pictures.
            for(std::size_t i = 0; i < streamFrames.size() && i < decodedPictures().size(); ++i) {
                streamFrames[i].metricValid = false;
                const auto referenceIndex=sqa::metricReferenceFrameIndex(streamFrames[i],yuvDiff.isDisplayOrder);
                if(!referenceIndex || i>=pictures.size())continue;
                const auto format=yuvDiff.frameFormats.find(*referenceIndex);
                if(format==yuvDiff.frameFormats.end())continue;
                const int w=format->second.width,h=format->second.height;
                if(w<16 || h<16)continue;
                const unsigned maxVal=(1u<<pictures[i].prefix.bitDepth)-1;
                std::vector<unsigned> origY, origU, origV;
                const auto targetIdx = sqa::metricReferenceFrameIndex(streamFrames[i],yuvDiff.isDisplayOrder);
                if(!targetIdx)continue;
                if(yuvDiff.readFrameSamples(*targetIdx, w, h, origY, origU, origV)) {
                    const auto& dec = decodedPictures()[i];
                    if(const auto* metricPlanes=metricSamplePlanes(dec)) {
                        const auto& sY = (*metricPlanes)[0];
                        const auto& sU = (*metricPlanes)[1];
                        const auto& sV = (*metricPlanes)[2];

                        std::vector<unsigned> decY(w * h), decU((w / 2) * (h / 2)), decV((w / 2) * (h / 2));
                        bool samplesComplete = true;
                        for(int y = 0; y < h; ++y) for(int x = 0; x < w; ++x) {
                            const auto value = sY.sample(x, y);
                            if(value) decY[y * w + x] = *value;
                            else samplesComplete = false;
                        }
                        for(int y = 0; y < h / 2; ++y) for(int x = 0; x < w / 2; ++x) {
                            const auto u = sU.sample(x, y), v = sV.sample(x, y);
                            if(u && v) {
                                decU[y * (w / 2) + x] = *u;
                                decV[y * (w / 2) + x] = *v;
                            } else samplesComplete = false;
                        }
                        if(!samplesComplete || origY.size() != decY.size() || origU.size() != decU.size() || origV.size() != decV.size())
                            continue;

                        streamFrames[i].psnrY = sqa::YuvDiffManager::computePsnr(origY, decY, maxVal);
                        streamFrames[i].psnrU = sqa::YuvDiffManager::computePsnr(origU, decU, maxVal);
                        streamFrames[i].psnrV = sqa::YuvDiffManager::computePsnr(origV, decV, maxVal);

                        streamFrames[i].ssimY = sqa::YuvDiffManager::computeSsim(origY, decY, w, h, maxVal);
                        streamFrames[i].ssimU = sqa::YuvDiffManager::computeSsim(origU, decU, w / 2, h / 2, maxVal);
                        streamFrames[i].ssimV = sqa::YuvDiffManager::computeSsim(origV, decV, w / 2, h / 2, maxVal);
                        streamFrames[i].metricValid = true;
                    }
                }
            }
        }

        const int decIdx = currentDecodePictureIndex();
        if(streamViewWidget) streamViewWidget->setFrames(streamFrames, decIdx);
        if(decIdx >= 0)
            updateStatsTab(decIdx);
        statusBar()->showMessage("Full stream analysis finished.", 3000);
    }


    void MainWindow::exportStreamCsvReport() {
        if(pictures.empty()) {
            QMessageBox::information(this, "Export CSV Report", "No bitstream loaded.");
            return;
        }
        const QString currentPath = !canvas->file.isEmpty() ? canvas->file : pendingFile;
        const QString defaultName = QFileInfo(currentPath).completeBaseName() + "_analysis.csv";
        const QString filePath = QFileDialog::getSaveFileName(this, "Export Stream Summary CSV", defaultName, "CSV Files (*.csv)");
        if(filePath.isEmpty()) return;

        updateStreamFrames();
        sqa::StreamReportData data;
        data.streamPath = currentPath;
        const auto& pic0 = pictures[0];
        data.width = pic0.prefix.width;
        data.height = pic0.prefix.height;
        data.bitDepth = pic0.prefix.bitDepth;
        if(pic0.sequenceNal && sequences.contains(*pic0.sequenceNal)) {
            const auto& seq = sequences.at(*pic0.sequenceNal);
            if(data.width == 0) data.width = seq.layers.empty() ? 0 : seq.layers[0].width;
            if(data.height == 0) data.height = seq.layers.empty() ? 0 : seq.layers[0].height;
            if(data.bitDepth == 0) data.bitDepth = seq.bitDepth;
            data.profileId = seq.profile;
            data.lcuSize = 1u << seq.lcuLog2;
        }
        data.frames = streamFrames;
        data.decodedPictures = &decodedPictures();

        QString errorMsg;
        const bool success = sqa::ReportExporter::exportCsvReport(filePath, data, &errorMsg);
        if(success) {
            statusBar()->showMessage("CSV Report exported successfully: " + filePath, 4000);
        } else {
            QMessageBox::critical(this, "Export CSV Report", "Failed to write CSV file: " + errorMsg);
        }
    }


    void MainWindow::exportStreamHtmlReport() {
        if(pictures.empty()) {
            QMessageBox::information(this, "Export HTML Report", "No bitstream loaded.");
            return;
        }
        const QString currentPath = !canvas->file.isEmpty() ? canvas->file : pendingFile;
        const QString defaultName = QFileInfo(currentPath).completeBaseName() + "_report.html";
        const QString filePath = QFileDialog::getSaveFileName(this, "Export Interactive HTML Report", defaultName, "HTML Files (*.html *.htm)");
        if(filePath.isEmpty()) return;

        updateStreamFrames();
        sqa::StreamReportData data;
        data.streamPath = currentPath;
        const auto& pic0 = pictures[0];
        data.width = pic0.prefix.width;
        data.height = pic0.prefix.height;
        data.bitDepth = pic0.prefix.bitDepth;
        if(pic0.sequenceNal && sequences.contains(*pic0.sequenceNal)) {
            const auto& seq = sequences.at(*pic0.sequenceNal);
            if(data.width == 0) data.width = seq.layers.empty() ? 0 : seq.layers[0].width;
            if(data.height == 0) data.height = seq.layers.empty() ? 0 : seq.layers[0].height;
            if(data.bitDepth == 0) data.bitDepth = seq.bitDepth;
            data.profileId = seq.profile;
            data.lcuSize = 1u << seq.lcuLog2;
        }
        data.frames = streamFrames;
        data.decodedPictures = &decodedPictures();

        QString errorMsg;
        const bool success = sqa::ReportExporter::exportHtmlReport(filePath, data, &errorMsg);
        if(success) {
            statusBar()->showMessage("HTML Report exported successfully: " + filePath, 4000);
        } else {
            QMessageBox::critical(this, "Export HTML Report", "Failed to write HTML report: " + errorMsg);
        }
    }


    void MainWindow::exportCurrentFrameMatrix() {
        const int decIdx = currentDecodePictureIndex();
        if(decIdx < 0 || std::size_t(decIdx) >= decodedPictures().size()) {
            QMessageBox::information(this, "Export Block Matrix", "Current picture is not decoded or available.");
            return;
        }
        const auto& dec = decodedPictures()[std::size_t(decIdx)];
        const sqa::SamplePlane* targetPlane = nullptr;
        QString planeType = "Reconstruction";

        if(dec.samples[0].has_value() && dec.samples[0]->complete()) {
            targetPlane = &(*dec.samples[0]);
        } else if(dec.filterStages && dec.filterStages->filtered[0].complete()) {
            targetPlane = &dec.filterStages->filtered[0];
            planeType = "Filtered YUV";
        }

        if(!targetPlane || targetPlane->width() == 0 || targetPlane->height() == 0) {
            QMessageBox::information(this, "Export Block Matrix", "No sample planes available for current frame.");
            return;
        }

        const QString currentPath = !canvas->file.isEmpty() ? canvas->file : pendingFile;
        const QString defaultName = QString("%1_frame%2_luma_%3.tsv")
            .arg(QFileInfo(currentPath).completeBaseName())
            .arg(decIdx)
            .arg(planeType.toLower().replace(' ', '_'));
        const QString filePath = QFileDialog::getSaveFileName(this, "Export Frame Sample Matrix (TSV)", defaultName, "TSV Files (*.tsv *.txt)");
        if(filePath.isEmpty()) return;

        QString errorMsg;
        const QString title = QString("%1 Frame %2 Luma Sample Matrix (%3)")
            .arg(QFileInfo(currentPath).fileName())
            .arg(decIdx)
            .arg(planeType);
        const bool success = sqa::ReportExporter::exportBlockMatrixTsv(filePath, title, *targetPlane, &errorMsg);
        if(success) {
            statusBar()->showMessage("Frame matrix exported successfully: " + filePath, 4000);
        } else {
            QMessageBox::critical(this, "Export Block Matrix", "Failed to write matrix TSV file: " + errorMsg);
        }
    }


    void MainWindow::configureReferenceYuv() {
        sqa::YuvConfigDialog dlg(this);
        int streamW = 832, streamH = 480, streamBd = 8;
        if(!pictures.empty()) {
            streamW = pictures[0].prefix.width;
            streamH = pictures[0].prefix.height;
            streamBd = pictures[0].prefix.bitDepth;
            if(pictures[0].sequenceNal && sequences.contains(*pictures[0].sequenceNal)) {
                const auto& seq = sequences.at(*pictures[0].sequenceNal);
                if(streamW == 0 && !seq.layers.empty()) streamW = seq.layers[0].width;
                if(streamH == 0 && !seq.layers.empty()) streamH = seq.layers[0].height;
                if(streamBd == 0) streamBd = seq.bitDepth;
            }
        }
        dlg.setInitialSettings(yuvDiff, streamW, streamH, streamBd);
        if(dlg.exec() == QDialog::Accepted) {
            dlg.applySettings(yuvDiff);
            updateRecentYuvMenu();
            if(streamViewWidget && yuvDiff.isLoaded()) {
                runFullStreamAnalysis();
            }
            statusBar()->showMessage("Reference YUV configured: " + QFileInfo(yuvDiff.yuvPath).fileName(), 3000);
        }
    }


    void MainWindow::showDiffViewDialog() {
        const int decIdx = currentDecodePictureIndex();
        if(decIdx < 0 || std::size_t(decIdx) >= decodedPictures().size()) {
            QMessageBox::information(this, "Diff Mode", "Current picture is not decoded or available.");
            return;
        }
        if(!yuvDiff.isLoaded()) {
            const auto res = QMessageBox::question(this, "Diff Mode", "No reference YUV file is currently loaded.\nWould you like to configure and load one now?");
            if(res == QMessageBox::Yes) {
                configureReferenceYuv();
                if(!yuvDiff.isLoaded()) return;
            } else {
                return;
            }
        }

        const auto& dec = decodedPictures()[std::size_t(decIdx)];
        const int w = dec.reconstruction.width();
        const int h = dec.reconstruction.height();
        if(w <= 0 || h <= 0) {
            QMessageBox::warning(this, "Diff Mode", "Current frame geometry is invalid.");
            return;
        }

        std::vector<unsigned> origY, origU, origV;
        const auto targetRefIdx = sqa::metricReferenceFrameIndex(streamFrames[std::size_t(decIdx)], yuvDiff.isDisplayOrder);
        if(!targetRefIdx || !yuvDiff.readFrameSamples(*targetRefIdx, w, h, origY, origU, origV)) {
            QMessageBox::warning(this, "Diff Mode", QString("Failed to read reference YUV samples for frame %1.").arg(decIdx));
            return;
        }

        // Extract decoded Y samples
        std::vector<unsigned> decY(w * h, 0);
        if(dec.samples[0].has_value() && dec.samples[0]->complete()) {
            for(int y = 0; y < h; ++y) for(int x = 0; x < w; ++x) {
                decY[y * w + x] = dec.samples[0]->sample(x, y).value_or(0);
            }
        } else if(dec.filterStages && dec.filterStages->filtered[0].complete()) {
            for(int y = 0; y < h; ++y) for(int x = 0; x < w; ++x) {
                decY[y * w + x] = dec.filterStages->filtered[0].sample(x, y).value_or(0);
            }
        } else {
            // Fallback to reconstruction QImage
            for(int y = 0; y < h; ++y) for(int x = 0; x < w; ++x) {
                decY[y * w + x] = qRed(dec.reconstruction.pixel(x, y));
            }
        }

        // Create Reference QImage (Grayscale Y for visual side-by-side)
        QImage refImg(w, h, QImage::Format_RGB32);
        for(int y = 0; y < h; ++y) {
            QRgb* scanLine = reinterpret_cast<QRgb*>(refImg.scanLine(y));
            const int rowOffset = y * w;
            for(int x = 0; x < w; ++x) {
                const int yVal = std::clamp(int(origY[rowOffset + x]), 0, 255);
                scanLine[x] = qRgb(yVal, yVal, yVal);
            }
        }

        // PSNR and SSIM
        double psnrY = 0.0, ssimY = 0.0;
        if(std::size_t(decIdx) < streamFrames.size() && streamFrames[std::size_t(decIdx)].metricValid) {
            psnrY = streamFrames[std::size_t(decIdx)].psnrY;
            ssimY = streamFrames[std::size_t(decIdx)].ssimY;
        } else {
            const unsigned maxVal = (1u << (pictures[decIdx].prefix.bitDepth > 0 ? pictures[decIdx].prefix.bitDepth : 8)) - 1;
            psnrY = sqa::YuvDiffManager::computePsnr(origY, decY, maxVal);
            ssimY = sqa::YuvDiffManager::computeSsim(origY, decY, w, h, maxVal);
        }

        const QImage decImg = !dec.yuv.isNull() ? dec.yuv : dec.reconstruction;
        const QString frameTitle = QString("Frame %1 (POC %2, Type %3)")
            .arg(decIdx)
            .arg(streamFrames[decIdx].poc)
            .arg(streamFrames[decIdx].codingType == 1 ? "I" : (streamFrames[decIdx].codingType == 2 ? "P" : "B"));

        auto* diffDlg = new sqa::DiffViewDialog(this);
        diffDlg->setAttribute(Qt::WA_DeleteOnClose);
        diffDlg->setFrameData(frameTitle, decImg, refImg, decY, origY, w, h,
                              pictures[decIdx].prefix.bitDepth, psnrY, ssimY, &dec.blocks);
        diffDlg->show();
    }




    void MainWindow::addSelection(const QString& key,const QString& value) {
        const auto row=selection->rowCount();selection->insertRow(row);selection->setItem(row,0,new QTableWidgetItem(key));selection->setItem(row,1,new QTableWidgetItem(value));
    }


    void MainWindow::focusNalInSyntaxTree(std::size_t nalIndex) {
        if(syntaxDockWidget) syntaxDockWidget->focusNalInSyntaxTree(nalIndex);
    }

    void MainWindow::buildFullNalSyntaxTree(std::optional<std::size_t> focusNal) {
        if(syntaxDockWidget) syntaxDockWidget->buildFullNalSyntaxTree(focusNal);
    }

    void MainWindow::updateCuTree(const DecodedPictureView& picView, const std::optional<QRect>& selectedBlock) {
        if(syntaxDockWidget) syntaxDockWidget->updateCuTree(picView, selectedBlock);
    }

    void MainWindow::updateTuTree(const DecodedPictureView& picView, const std::optional<QRect>& selectedBlock,
                                  const std::optional<QPoint>& selectedPixel) {
        if(!syntaxDockWidget) return;
        auto filter = sqa::SyntaxDockWidget::TransformFilter::All;
        if(canvas && canvas->mode == "Transform") {
            if(canvas->transformTreeFilter == Canvas::TransformTreeFilter::C) filter = sqa::SyntaxDockWidget::TransformFilter::C;
            else if(canvas->transformTreeFilter == Canvas::TransformTreeFilter::L) filter = sqa::SyntaxDockWidget::TransformFilter::L;
        }
        syntaxDockWidget->updateTuTree(picView, selectedBlock, selectedPixel, filter);
    }

    void MainWindow::decodePictureUpTo(std::size_t targetIndex) {
        if(targetIndex >= pictures.size()) return;
        sqa::DecodeContext ctx{
            nals, patches, sequences, pictures, parameters, references, distances
        };
        const int currentIdx = currentDecodePictureIndex();
        const std::size_t total = pictures.size();
        // Decode one picture per step so every newly available picture is
        // reported in order. Jumping far ahead still decodes the whole chain
        // that the target depends on, but never silently.
        while(decodeManager.decodedCount() <= targetIndex && decodeManager.decodedCount() < total) {
            const std::size_t index = decodeManager.decodedCount();
            decodeManager.decodePictureUpTo(index, ctx, currentIdx);
            if(decodeManager.decodedCount() <= index) {
                // The manager refused to advance (missing DPB or context);
                // stop instead of spinning.
                if(status) status->appendPlainText(QString("Picture index %1 could not be decoded: decode context unavailable.").arg(index));
                break;
            }
            const auto& view = decodedPictures()[index];
            const bool decoded = !view.reconstruction.isNull() || !view.yuv.isNull();
            if(status) {
                status->appendPlainText(decoded
                    ? QString("Decoded %1 / %2 pictures.").arg(decodeManager.decodedCount()).arg(total)
                    : QString("Picture index %1 decode unavailable: %2").arg(index)
                          .arg(view.error.isEmpty() ? QStringLiteral("no reconstruction") : view.error));
            }
            statusBar()->showMessage(QString("Decoded %1 / %2 pictures").arg(decodeManager.decodedCount()).arg(total));
            if(int(index) == currentIdx)
                updateStatsTab(index);
        }
    }


    void MainWindow::updateQmTable(int size, int pictureIndex) {
        if(syntaxDockWidget) syntaxDockWidget->updateQmTable(size, pictureIndex);
    }

    void MainWindow::updateRefLists(int picIndex) {
        if(syntaxDockWidget) syntaxDockWidget->updateRefLists(picIndex);
    }

    void MainWindow::refreshStatsPieChart(std::size_t pidx) {
        if(syntaxDockWidget) syntaxDockWidget->refreshStatsPieChart(pidx);
    }

    void MainWindow::updateStatsTab(int picIndex) {
        if(syntaxDockWidget) syntaxDockWidget->updateStatsTab(picIndex);
    }

    void MainWindow::updateHrdTab(int picIndex) {
        if(syntaxDockWidget) syntaxDockWidget->updateHrdTab(picIndex);
    }

    void MainWindow::updateDedicatedSyntaxTabs(int picIndex) {
        if(syntaxDockWidget) syntaxDockWidget->updateDedicatedSyntaxTabs(picIndex, canvas ? canvas->selectedBlock : std::nullopt);
    }

    void MainWindow::showPicture(int row) {
        if(row<0 || std::size_t(row)>=decodedPictures().size()){canvas->clearPicture();return;}
        decodePictureUpTo(std::size_t(row));
        decodeManager.frameCache().touch(std::size_t(row));
        canvas->setPicture(decodedPictures()[std::size_t(row)]);
        if(unitInfoWidget)unitInfoWidget->clear();
        if(hexViewWidget)hexViewWidget->clearSelection();
        refreshSelectionPanel();
        if(std::size_t(row) < streamFrames.size()) {
            const auto& d = decodedPictures()[std::size_t(row)];
            const auto& img = !d.yuv.isNull() ? d.yuv : d.reconstruction;
            if(!img.isNull()) {
                streamFrames[std::size_t(row)].thumbnail = img;
                if(streamViewWidget) streamViewWidget->updateFrameThumbnail(std::size_t(row), img);
            }
        }
    }


    void MainWindow::inspectPixel(const QPoint& point) {
        const int pictureIndex = currentDecodePictureIndex();
        if(pictureIndex < 0 || std::size_t(pictureIndex) >= decodedPictures().size())return;
        const auto& picture=decodedPictures()[std::size_t(pictureIndex)];
        canvas->selectedPixel=point;
        canvas->updateDetailActionEnabled();
        const auto block=std::find_if(picture.blocks.begin(),picture.blocks.end(),[&](const auto& b){return b.geometry.contains(point);});
        while(selection->rowCount()>selectionBaseRows)selection->removeRow(selection->rowCount()-1);
        addSelection("Selected pixel",QString("(%1, %2)").arg(point.x()).arg(point.y()));
        if(block==picture.blocks.end()){
            canvas->selectedBlock.reset();
            updateCuTree(picture,std::nullopt);
            updateTuTree(picture,std::nullopt);
            refreshSelectionPanel();
            if(unitInfoWidget) unitInfoWidget->clear();
            if(hexViewWidget) hexViewWidget->clearSelection();
            canvas->update();
            return;
        }
        QRect selected=block->geometry;
        if(canvas->mode == "Transform" && canvas->transformTreeFilter == Canvas::TransformTreeFilter::C && !picture.chromaLeaves.empty()){
            const auto chromaIt = std::find_if(picture.chromaLeaves.begin(), picture.chromaLeaves.end(), [&](const auto& cl){
                const QRect r(int(cl.geometry.x), int(cl.geometry.y), int(cl.geometry.width), int(cl.geometry.height));
                return r.contains(point);
            });
            if(chromaIt != picture.chromaLeaves.end()) {
                selected = QRect(int(chromaIt->geometry.x), int(chromaIt->geometry.y), int(chromaIt->geometry.width), int(chromaIt->geometry.height));
                canvas->selectedBlock = selected;
                canvas->update();
                updateCuTree(picture, selected);
                updateTuTree(picture, selected, point);
                addSelection("Coding block (Chroma)", QString("(%1, %2)  %3 × %4").arg(selected.x()).arg(selected.y()).arg(selected.width()).arg(selected.height()));
                if(chromaIt->chromaPrefix) {
                    addSelection("Chroma Intra mode", prediction_ui::chromaModeLabel(chromaIt->chromaPrefix->mode, chromaIt->chromaPrefix->lumaMode));
                }
                const auto summary = transformRegionSummary(picture.transforms, *block);
                if(summary.componentQp[1] || summary.componentQp[2]) {
                    QString qpStr;
                    if(summary.componentQp[1] && summary.componentQp[2]) {
                        if(*summary.componentQp[1] == *summary.componentQp[2]) qpStr = QString::number(*summary.componentQp[1]);
                        else qpStr = QString("%1 / %2").arg(*summary.componentQp[1]).arg(*summary.componentQp[2]);
                    } else if(summary.componentQp[1]) {
                        qpStr = QString::number(*summary.componentQp[1]);
                    } else {
                        qpStr = QString::number(*summary.componentQp[2]);
                    }
                    addSelection("Chroma QP", qpStr);
                }
                if(unitInfoWidget || hexViewWidget) {
                    const auto bitInfo = capturedUnitBitstreamInfoForRegion(picture, selected);
                    if(unitInfoWidget) {
                        unitInfoWidget->setUnitBitstreamInfo(selected.x(), selected.y(), selected.width(), selected.height(),
                            bitInfo, hex ? hex->bytes : QByteArray{}, picture.complete, "Chroma CU");
                    }
                    if(hexViewWidget) {
                        if(bitInfo.hasSymbols) {
                            hexViewWidget->setSelectedRange(bitInfo.startFileByte, bitInfo.endFileByte, bitInfo.startBit, bitInfo.endBit);
                        } else {
                            hexViewWidget->clearSelection();
                        }
                    }
                }
                refreshSelectionPanel();
                statusBar()->showMessage(QString("Chroma block (%1, %2), %3 × %4").arg(selected.x()).arg(selected.y()).arg(selected.width()).arg(selected.height()));
                return;
            }
        }
        if(canvas->mode=="CodingFlow"){
            selected=block->geometry;
            canvas->selectedBlock=selected;canvas->update();
            updateCuTree(picture, selected);
            updateTuTree(picture, selected, point);
            addSelection("Coding block",QString("(%1, %2)  %3 × %4").arg(selected.x()).arg(selected.y()).arg(selected.width()).arg(selected.height()));
            const auto blockIdx = std::distance(picture.blocks.begin(), block);
            addSelection("Coding flow CU Idx", QString::number(blockIdx));
            const int lcuSize=int(picture.ctuSize);
            const int cols=(picture.reconstruction.width()+picture.ctuSize-1)/picture.ctuSize;
            const int ctuAddr=(selected.y()/lcuSize)*cols+(selected.x()/lcuSize);
            addSelection("CTU Addr",QString::number(ctuAddr));
            if(unitInfoWidget || hexViewWidget) {
                const auto bitInfo = capturedUnitBitstreamInfoForRegion(picture, selected);
                if(unitInfoWidget) {
                    unitInfoWidget->setUnitBitstreamInfo(selected.x(), selected.y(), selected.width(), selected.height(),
                        bitInfo, hex ? hex->bytes : QByteArray{}, picture.complete, "CU");
                }
                if(hexViewWidget) {
                    if(bitInfo.hasSymbols) {
                        hexViewWidget->setSelectedRange(bitInfo.startFileByte, bitInfo.endFileByte, bitInfo.startBit, bitInfo.endBit);
                    } else {
                        hexViewWidget->clearSelection();
                    }
                }
            }
            refreshSelectionPanel();
            statusBar()->showMessage(QString("CU #%1 (%2, %3), CTU Addr: %4").arg(blockIdx).arg(selected.x()).arg(selected.y()).arg(ctuAddr));
            return;
        }
        if(canvas->cycleSelection && canvas->selectedBlock){
            QVector<sqa::CodingNode> path;
            const int lcuSize=int(picture.ctuSize);
            const QRect lcu(point.x()/lcuSize*lcuSize,point.y()/lcuSize*lcuSize,lcuSize,lcuSize);
            for(const auto& n:picture.codingNodes){const QRect geometry(n.x,n.y,n.width,n.height);if(geometry.contains(point) && lcu.contains(geometry))path.append(n);}
            std::sort(path.begin(),path.end(),[](const auto& a,const auto& b){return a.depth>b.depth;});
            for(qsizetype i=0;i<path.size();++i)if(QRect(path[i].x,path[i].y,path[i].width,path[i].height)==*canvas->selectedBlock){const auto& next=path[(i+1)%path.size()];selected=QRect(next.x,next.y,next.width,next.height);break;}
        }
        canvas->selectedBlock=selected;canvas->update();
        updateCuTree(picture, selected);
        updateTuTree(picture, selected, point);
        addSelection("Coding block",QString("(%1, %2)  %3 × %4").arg(selected.x()).arg(selected.y()).arg(selected.width()).arg(selected.height()));

        if(unitInfoWidget || hexViewWidget) {
            const auto bitInfo = capturedUnitBitstreamInfoForRegion(picture, selected);
            const QString uType = (selected == block->geometry) ? "CU" : "Coding tree node";
            if(unitInfoWidget) {
                unitInfoWidget->setUnitBitstreamInfo(selected.x(), selected.y(), selected.width(), selected.height(),
                                                     bitInfo, hex ? hex->bytes : QByteArray{}, picture.complete, uType);
            }
            if(hexViewWidget) {
                if(bitInfo.hasSymbols) {
                    hexViewWidget->setSelectedRange(bitInfo.startFileByte, bitInfo.endFileByte, bitInfo.startBit, bitInfo.endBit);
                } else {
                    hexViewWidget->clearSelection();
                }
            }
        }

        if(selected!=block->geometry){refreshSelectionPanel();statusBar()->showMessage(QString("Coding tree node (%1, %2), %3 × %4").arg(selected.x()).arg(selected.y()).arg(selected.width()).arg(selected.height()));return;}
        addSelection("Intra mode",block->predictionMode);
        addSelection("Transform",block->transform);
        statusBar()->showMessage(QString("Pixel (%1, %2), block %3 × %4, prediction %5").arg(point.x()).arg(point.y()).arg(block->geometry.width()).arg(block->geometry.height()).arg(block->predictionMode));
        refreshSelectionPanel();
    }


    void MainWindow::populateStrip(bool preserveCurrentDecodeIndex) {
        int selectedDecodeIndex = -1;
        if(preserveCurrentDecodeIndex) {
            const int row = frames->currentRow();
            if(row >= 0 && row < frames->count()) {
                const auto* current = frames->item(row);
                if(current && current->data(Qt::UserRole + 1).isValid())
                    selectedDecodeIndex = current->data(Qt::UserRole + 1).toInt();
            }
        }
        frames->clear();
        updateStreamFrames();
        const auto pictureOrder = sqa::streamPictureDecodeOrder(
            pictures.size(), streamFrames,
            streamViewWidget && streamViewWidget->isDisplayOrder());
        for(std::size_t pos = 0; pos < pictureOrder.size(); ++pos) {
            const std::size_t i = pictureOrder[pos];
            const auto& p = pictures[i];
            const auto& f = p.prefix;
            const auto typeStr = f.codingType == 1 ? "I" : f.codingType == 2 ? "P" : "B";
            const int dispIdx = (i < streamFrames.size()) ? streamFrames[i].displayIndex : int(i);
            const QString pocText=i<streamFrames.size() && streamFrames[i].pocKnown
                ?QString::number(streamFrames[i].poc):QString("N/A");

            const QString state = (i < decodedPictures().size() && !decodedPictures()[i].state.isEmpty())
                                      ? decodedPictures()[i].state
                                      : (i < decodedPictures().size() && !decodedPictures()[i].reconstruction.isNull() ? QString("Decoded · pre-filter") : QString());
            const QString label = state.isEmpty()
                                      ? QString("%1/%2-%3\n\n\nPOC = %4").arg(i).arg(dispIdx).arg(typeStr).arg(pocText)
                                      : QString("%1/%2-%3\n\n\nPOC = %4\n%5").arg(i).arg(dispIdx).arg(typeStr).arg(pocText).arg(state);

            auto* item = new QListWidgetItem(label, frames);
            item->setData(Qt::UserRole, qulonglong(p.headerNal));
            item->setData(Qt::UserRole + 1, int(i));
            item->setSizeHint(QSize(115, 102));

            if(i < decodedPictures().size()) {
                const auto& d = decodedPictures()[i];
                const auto& img = !d.yuv.isNull() ? d.yuv : d.reconstruction;
                if(!img.isNull()) {
                    item->setIcon(QIcon(QPixmap::fromImage(
                        img.scaled(96, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation))));
                }
            }
            item->setToolTip(QString("Decode: %1, Display: %2, Type: %3, DOI: %4").arg(i).arg(dispIdx).arg(typeStr).arg(f.doi));
        }
        if(streamViewWidget) streamViewWidget->setFrameCount(frames->count());
        if(frames->count()) {
            int targetRow = -1;
            if(preserveCurrentDecodeIndex && selectedDecodeIndex >= 0) {
                targetRow = sqa::streamPictureRowForDecodeIndex(pictureOrder, std::size_t(selectedDecodeIndex));
            }
            if(targetRow < 0) targetRow = 0;
            frames->setCurrentRow(targetRow);
        }
        else {
            syntax->clear();
            selection->setRowCount(0);
            canvas->clearPicture();
            if(hexTable) hexTable->clearSelection();
        }
    }


    void MainWindow::toggleAppFullScreen(bool on) {
        if(on) {
            savedDockState = saveState();
            savedMenuBarVisible = menuBar()->isVisible();
            menuBar()->hide();
            for(auto* d : findChildren<QDockWidget*>()) {
                d->hide();
            }
        } else {
            if(savedMenuBarVisible) menuBar()->show();
            if(!savedDockState.isEmpty()) {
                restoreState(savedDockState);
            } else {
                for(auto* d : findChildren<QDockWidget*>()) {
                    d->show();
                }
            }
        }
    }


    void MainWindow::keyPressEvent(QKeyEvent* event) {
        if(event->key() == Qt::Key_Escape && canvas && canvas->fsAction && canvas->fsAction->isChecked()) {
            canvas->fsAction->setChecked(false);
            event->accept();
            return;
        }
        QMainWindow::keyPressEvent(event);
    }


    QDockWidget* MainWindow::dock(const QString& title, const QString& name, QWidget* widget, Qt::DockWidgetArea area) {
        auto* d = new QDockWidget(title, this);
        d->setObjectName(name);
        d->setWidget(widget);
        d->setAllowedAreas(Qt::AllDockWidgetAreas);
        d->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
        d->installEventFilter(this);
        connect(d, &QDockWidget::topLevelChanged, this, [this](bool topLevel) {
            if (!topLevel) {
                ensureBottomDocksLayout();
                QTimer::singleShot(10, this, [this]() {
                    adjustDockProportions();
                });
            }
        });
        addDockWidget(area, d);
        return d;
    }

    void MainWindow::reDock(QDockWidget* d) {
        if (!d) return;
        d->setFloating(false);
        Qt::DockWidgetArea defaultArea = Qt::BottomDockWidgetArea;
        if (d == syntaxDock) defaultArea = Qt::LeftDockWidgetArea;
        else if (d == streamDockWidget) defaultArea = Qt::TopDockWidgetArea;

        addDockWidget(defaultArea, d);
        d->setFloating(false);
        ensureBottomDocksLayout();
        d->show();
        d->raise();
        adjustDockProportions();
    }

    void MainWindow::reattachAllDocks() {
        for (auto* d : {streamDockWidget, syntaxDock, selectionDock, unitDock, statusDock}) {
            if (d && d->isFloating()) {
                d->setFloating(false);
                Qt::DockWidgetArea defaultArea = Qt::BottomDockWidgetArea;
                if (d == syntaxDock) defaultArea = Qt::LeftDockWidgetArea;
                else if (d == streamDockWidget) defaultArea = Qt::TopDockWidgetArea;
                addDockWidget(defaultArea, d);
            }
        }
        ensureBottomDocksLayout();
        for (auto* d : {streamDockWidget, syntaxDock, selectionDock, unitDock, statusDock}) {
            if (d) {
                d->show();
            }
        }
        adjustDockProportions();
    }

    void MainWindow::ensureBottomDocksLayout() {
        bool sdDocked = selectionDock && !selectionDock->isFloating() && selectionDock->isVisible();
        bool udDocked = unitDock && !unitDock->isFloating() && unitDock->isVisible();
        bool logDocked = statusDock && !statusDock->isFloating() && statusDock->isVisible();

        if (sdDocked && udDocked) {
            splitDockWidget(selectionDock, unitDock, Qt::Horizontal);
        }
        if (udDocked && logDocked) {
            splitDockWidget(unitDock, statusDock, Qt::Horizontal);
        } else if (sdDocked && logDocked && !udDocked) {
            splitDockWidget(selectionDock, statusDock, Qt::Horizontal);
        }
    }

    void MainWindow::adjustDockProportions() {
        if (isMinimized()) return;

        const int totalWidth = width();
        const int totalHeight = height();
        if (totalWidth <= 100 || totalHeight <= 100) return;

        // 1. Left dock: syntaxDock
        if (syntaxDock && !syntaxDock->isFloating() && syntaxDock->isVisible()) {
            int wSyntax = qBound(250, int(totalWidth * 0.23), 380);
            resizeDocks({syntaxDock}, {wSyntax}, Qt::Horizontal);
        }

        // 2. Top dock: streamDockWidget
        if (streamDockWidget && !streamDockWidget->isFloating() && streamDockWidget->isVisible()) {
            int hStream = qBound(120, int(totalHeight * 0.18), 180);
            resizeDocks({streamDockWidget}, {hStream}, Qt::Vertical);
        }

        // 3. Bottom docks vertical height
        int hBottom = qBound(150, int(totalHeight * 0.22), 220);
        QList<QDockWidget*> vBottomDocks;
        QList<int> vBottomHeights;
        for (auto* d : {selectionDock, unitDock, statusDock}) {
            if (d && !d->isFloating() && d->isVisible()) {
                vBottomDocks.append(d);
                vBottomHeights.append(hBottom);
            }
        }
        if (!vBottomDocks.isEmpty()) {
            resizeDocks(vBottomDocks, vBottomHeights, Qt::Vertical);
        }

        // 4. Bottom docks horizontal widths
        bool sdVis = selectionDock && !selectionDock->isFloating() && selectionDock->isVisible();
        bool udVis = unitDock && !unitDock->isFloating() && unitDock->isVisible();
        bool logVis = statusDock && !statusDock->isFloating() && statusDock->isVisible();

        int targetSdW = qBound(250, int(totalWidth * 0.24), 360);
        int targetLogW = qBound(180, int(totalWidth * 0.22), 300);

        QList<QDockWidget*> bDocks;
        QList<int> bSizes;

        if (sdVis && udVis && logVis) {
            int targetUdW = qMax(280, totalWidth - targetSdW - targetLogW);
            bDocks = {selectionDock, unitDock, statusDock};
            bSizes = {targetSdW, targetUdW, targetLogW};
        } else if (sdVis && udVis) {
            int targetUdW = qMax(280, totalWidth - targetSdW);
            bDocks = {selectionDock, unitDock};
            bSizes = {targetSdW, targetUdW};
        } else if (udVis && logVis) {
            int targetUdW = qMax(280, totalWidth - targetLogW);
            bDocks = {unitDock, statusDock};
            bSizes = {targetUdW, targetLogW};
        } else if (sdVis && logVis) {
            int targetLogW2 = qMax(180, totalWidth - targetSdW);
            bDocks = {selectionDock, statusDock};
            bSizes = {targetSdW, targetLogW2};
        } else if (sdVis) {
            bDocks = {selectionDock};
            bSizes = {targetSdW};
        }

        if (!bDocks.isEmpty()) {
            resizeDocks(bDocks, bSizes, Qt::Horizontal);
        }
    }

    void MainWindow::showDockContextMenu(QDockWidget* d, const QPoint& globalPos) {
        if (!d) return;
        QMenu menu(this);
        if (d->isFloating()) {
            auto* attachAct = menu.addAction(tr("Attach to Main Window"));
            connect(attachAct, &QAction::triggered, this, [this, d]{ reDock(d); });
        } else {
            auto* floatAct = menu.addAction(tr("Float Window"));
            connect(floatAct, &QAction::triggered, this, [d]{ d->setFloating(true); });
        }
        menu.addSeparator();
        auto* reattachAllAct = menu.addAction(tr("Reattach All Floating Windows"));
        connect(reattachAllAct, &QAction::triggered, this, [this]{ reattachAllDocks(); });
        menu.addSeparator();
        auto* closeAct = menu.addAction(tr("Close"));
        connect(closeAct, &QAction::triggered, d, &QWidget::close);
        menu.exec(globalPos);
    }

    QMenu* MainWindow::createPopupMenu() {
        QMenu* menu = QMainWindow::createPopupMenu();
        if (!menu) menu = new QMenu(this);
        menu->addSeparator();
        auto* reattachAct = menu->addAction(tr("Reattach All Floating Windows"));
        connect(reattachAct, &QAction::triggered, this, [this]{ reattachAllDocks(); });
        auto* resetAct = menu->addAction(tr("Restore Layout"));
        connect(resetAct, &QAction::triggered, this, [this]{
            restoreState(defaultLayout);
            ensureBottomDocksLayout();
            adjustDockProportions();
        });
        return menu;
    }

    void MainWindow::resizeEvent(QResizeEvent* event) {
        QMainWindow::resizeEvent(event);
        adjustDockProportions();
    }


    bool MainWindow::eventFilter(QObject* obj, QEvent* event) {
        if(auto* dockWidget = qobject_cast<QDockWidget*>(obj)) {
            if(event->type() == QEvent::NonClientAreaMouseButtonDblClick) {
                if(dockWidget->isFloating()) {
                    reDock(dockWidget);
                    return true;
                }
            } else if(event->type() == QEvent::MouseButtonDblClick) {
                auto* me = static_cast<QMouseEvent*>(event);
                if(me->button() == Qt::LeftButton && dockWidget->isFloating()) {
                    reDock(dockWidget);
                    return true;
                }
            } else if(event->type() == QEvent::ContextMenu) {
                auto* ce = static_cast<QContextMenuEvent*>(event);
                showDockContextMenu(dockWidget, ce->globalPos());
                return true;
            }
        }
        if(frames && obj == frames->viewport() && event->type() == QEvent::Paint) {
            frames->viewport()->removeEventFilter(this);
            QApplication::sendEvent(frames->viewport(), event);
            frames->viewport()->installEventFilter(this);

            const int currentDecodeIndex = currentDecodePictureIndex();
            if(streamViewWidget && streamViewWidget->showActiveRefs() && currentDecodeIndex >= 0 && std::size_t(currentDecodeIndex) < streamFrames.size()) {
                const auto& itemInfo = streamFrames[std::size_t(currentDecodeIndex)];
                if(!itemInfo.references.empty()) {
                    QPainter p(frames->viewport());
                    p.setRenderHint(QPainter::Antialiasing);
                    auto* curItem = frames->item(frames->currentRow());
                    if(curItem) {
                        const QRect curRect = frames->visualItemRect(curItem);
                        const QPointF fromPt(curRect.center().x(), curRect.bottom() - 2);
                        const int routeY = frames->viewport()->height() - 4;

                        for(std::size_t refIdx : itemInfo.references) {
                            const int refRow = rowForDecodePictureIndex(int(refIdx));
                            if(refRow >= 0 && refRow < frames->count()) {
                                auto* refItem = frames->item(refRow);
                                if(refItem) {
                                    const QRect refRect = frames->visualItemRect(refItem);
                                    const QPointF toPt(refRect.center().x(), refRect.bottom() - 2);

                                    p.setPen(QPen(QColor(245, 140, 30), 1.5));
                                    p.drawLine(fromPt, QPointF(fromPt.x(), routeY));
                                    p.drawLine(QPointF(fromPt.x(), routeY), QPointF(toPt.x(), routeY));
                                    p.drawLine(QPointF(toPt.x(), routeY), toPt);

                                    QPainterPath arrow;
                                    arrow.moveTo(toPt);
                                    arrow.lineTo(toPt.x() - 4, toPt.y() + 6);
                                    arrow.lineTo(toPt.x() + 4, toPt.y() + 6);
                                    arrow.closeSubpath();
                                    p.fillPath(arrow, QColor(245, 140, 30));
                                }
                            }
                        }
                    }
                }
            }
            return true;
        }
        return QMainWindow::eventFilter(obj, event);
    }


    MainWindow::MainWindow() {
        QIcon appIcon;
        const QStringList iconPaths = {
            QStringLiteral("icon/icon_48.png"),
            QApplication::applicationDirPath() + "/icon/icon_48.png",
            QApplication::applicationDirPath() + "/../icon/icon_48.png",
            QStringLiteral("icon/icon_app.png"),
            QApplication::applicationDirPath() + "/icon/icon_app.png",
            QApplication::applicationDirPath() + "/../icon/icon_app.png"
        };
        for (const QString& path : iconPaths) {
            if (QFile::exists(path)) {
                appIcon = QIcon(path);
                break;
            }
        }
        if(!appIcon.isNull()) {
            setWindowIcon(appIcon);
            QApplication::setWindowIcon(appIcon);
        }
        setWindowTitle("SQA — SVAC Bitstream Analyzer");
        resize(1440,900);
        QScreen* scr = QGuiApplication::primaryScreen();
        if (scr) {
            const QRect avail = scr->availableGeometry();
            if (avail.width() < 1440 || avail.height() < 900) {
                int initW = qBound(800, int(avail.width() * 0.95), 1440);
                int initH = qBound(600, int(avail.height() * 0.92), 900);
                resize(initW, initH);
            }
        }
        setAcceptDrops(true);
        setCentralWidget(canvas);
        setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::GroupedDragging);
        setStyleSheet(
            "QDockWidget {"
            "    font-family: 'Segoe UI', sans-serif;"
            "    font-size: 11px;"
            "}"
            "QDockWidget::title {"
            "    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #cfd4dc, stop:1 #bec3cc);"
            "    border: 1px solid #a6abb4;"
            "    padding: 3px 6px;"
            "    font-weight: bold;"
            "    color: #1f2329;"
            "}"
            "QDockWidget::float-button, QDockWidget::close-button {"
            "    background: transparent;"
            "    border: none;"
            "    padding: 1px;"
            "    margin: 1px;"
            "}"
            "QDockWidget::float-button:hover, QDockWidget::close-button:hover {"
            "    background: #bec3cc;"
            "    border-radius: 2px;"
            "}"
        );
        auto* file=menuBar()->addMenu("&File");
        auto* open=file->addAction("&Open…",QKeySequence::Open,this,[this]{chooseFile();});
        open->setObjectName("openBitstream");
        recentMenu=file->addMenu("Open &Recent");
        updateRecentFilesMenu();
        auto* exportMenu = file->addMenu("&Export Report");
        exportMenu->addAction("Export Stream Summary &CSV...", this, &MainWindow::exportStreamCsvReport);
        exportMenu->addAction("Export Interactive &HTML Report...", this, &MainWindow::exportStreamHtmlReport);
        exportMenu->addAction("Export Current Frame &Matrix (TSV)...", this, &MainWindow::exportCurrentFrameMatrix);
        file->addSeparator();
        file->addAction("E&xit",QKeySequence::Quit,this,&QWidget::close);
        auto* modes=menuBar()->addMenu("&Mode");auto* group=new QActionGroup(this);
        const QStringList names={"CodingFlow","Prediction","Ref","Transform","Reconstruction","Loop Filter","SAO Filter","Adaptive Filter","YUV","Info Overlays","Simple Motion"};
        for(int i=0;i<names.size();++i) {
            auto* a=modes->addAction(names[i]);a->setCheckable(true);a->setChecked(names[i]==canvas->mode);group->addAction(a);
            if(i<12)a->setShortcut(QKeySequence(Qt::Key_F1+i));
            connect(a,&QAction::triggered,this,[this,a]{canvas->setMode(a->text());refreshSelectionPanel();});
        }
        canvas->modeRequested=[group](const QString& name){for(auto* action:group->actions())if(action->text()==name){action->trigger();break;}};
        canvas->pixelSelected=[this](const QPoint& point){inspectPixel(point);};
        canvas->pixelHovered=[this](const std::optional<QPoint>& pt){
            currentHoverPixel = pt;
            updateHoverPixel(pt);
        };
        canvas->referenceRequested=[this](std::shared_ptr<const sqa::DecodedReferenceFrame> reference,QPoint point){
            if(!reference || reference->frameIndex>=decodedPictures().size() || !canvas->selectedPixel)return;
            const int sourceFrame=currentDecodePictureIndex();const auto sourcePoint=*canvas->selectedPixel;
            const auto sourceMode=canvas->mode;const auto sample=canvas->details->selectedSample;
            const auto scale=canvas->details->scale;const auto offset=canvas->details->offset;
            const auto zoom=canvas->zoom;const auto pan=canvas->pan;
            canvas->returnToPrediction=[this,sourceFrame,sourcePoint,sourceMode,sample,scale,offset,zoom,pan]{
                if(sourceFrame<0 || std::size_t(sourceFrame)>=decodedPictures().size())return;
                if(streamViewWidget) streamViewWidget->setModeIndex(0);
                const int sourceRow=rowForDecodePictureIndex(sourceFrame);
                if(sourceRow>=0)frames->setCurrentRow(sourceRow);
                showPicture(sourceFrame);
                canvas->modeRequested(sourceMode);inspectPixel(sourcePoint);canvas->zoom=zoom;canvas->pan=pan;
                if(canvas->openDetails()){canvas->details->scale=scale;canvas->details->offset=offset;canvas->activatePredictionSample(sample);}
                canvas->referenceBack->setVisible(false);canvas->returnToPrediction={};canvas->layoutDetails();canvas->update();
            };
            if(streamViewWidget) streamViewWidget->setModeIndex(0);
            const int referenceRow=rowForDecodePictureIndex(int(reference->frameIndex));
            if(referenceRow>=0)frames->setCurrentRow(referenceRow);
            canvas->modeRequested("YUV");canvas->referenceView=std::move(reference);
            const auto& ref=*canvas->referenceView;canvas->referenceImage=yuvImage(ref.y,ref.u,ref.v);
            canvas->fitPicture();inspectPixel(point);canvas->referenceBack->setVisible(true);canvas->layoutDetails();canvas->update();
        };
        canvas->fullScreenRequested = [this](bool on) {
            toggleAppFullScreen(on);
        };
        auto* playback=new QTimer(this);playback->setInterval(500);connect(playback,&QTimer::timeout,this,[this,playback]{if(frames->currentRow()+1>=frames->count()){playback->stop();canvas->setPlaying(false);return;}frames->setCurrentRow(frames->currentRow()+1);});
        canvas->navigate=[this,playback](int target){
            if(target==-3){
                if(playback->isActive()){
                    playback->stop();
                    canvas->setPlaying(false);
                } else {
                    playback->start();
                    canvas->setPlaying(true);
                }
                return;
            }
            playback->stop();
            canvas->setPlaying(false);
            if(target==-1)target=0;
            else if(target==-2)target=frames->currentRow()-1;
            else if(target==-4)target=frames->currentRow()+1;
            else if(target==-5)target=frames->count()-1;
            const int newRow = qBound(0,target,qMax(0,frames->count()-1));
            if(canvas->referenceView) {
                if(canvas->returnToPrediction) canvas->returnToPrediction();
                else { canvas->referenceView.reset(); canvas->referenceImage={}; if(canvas->referenceBack) canvas->referenceBack->setVisible(false); }
            }
            if(frames->currentRow() == newRow) {
                showPicture(currentDecodePictureIndex());
                canvas->update();
            } else {
                frames->setCurrentRow(newRow);
            }
        };
        auto* diff = menuBar()->addMenu("YUVDiff");
        auto* openYuvAct = diff->addAction("Open debug YUV...\tCtrl+Y", this, [this]{
            QSettings s;
            QString lastDir = s.value("recent/lastDir").toString();
            QString path = QFileDialog::getOpenFileName(this, "Open debug YUV", lastDir, "YUV raw video (*.yuv *.bin *.raw);;All files (*.*)");
            if(!path.isEmpty()) {
                if(yuvDiff.openYuvFile(path)) {
                    statusBar()->showMessage(QString("Loaded debug YUV: %1 (%2 bytes)").arg(QFileInfo(path).fileName()).arg(yuvDiff.fileSize()));
                    updateRecentYuvMenu();
                    if(streamViewWidget) {
                        runFullStreamAnalysis();
                    }
                } else {
                    QMessageBox::warning(this, "Open debug YUV", "Failed to open debug YUV file or file is empty.");
                }
            }
        });
        openYuvAct->setShortcut(QKeySequence("Ctrl+Y"));
        diff->addAction("Configure Reference YUV Source...", this, &MainWindow::configureReferenceYuv);
        auto* diffViewAct = diff->addAction("Show Visual Diff Analyzer (Side-by-Side & Heatmap)...\tCtrl+D", this, &MainWindow::showDiffViewDialog);
        diffViewAct->setShortcut(QKeySequence("Ctrl+D"));
        recentYuvMenu = diff->addMenu("Recent YUV files");
        updateRecentYuvMenu();
        diff->addAction("Close debug YUV", this, [this]{
            yuvDiff.close();
            statusBar()->showMessage("Closed debug YUV");
            if(streamViewWidget) {
                streamViewWidget->clearMetrics();
            }
        });
        auto refreshMetricsForYuvSetting = [this] {
            if(streamViewWidget && yuvDiff.isLoaded()) runFullStreamAnalysis();
        };
        diff->addSeparator();
        auto* fmtGroup = new QActionGroup(this);
        auto* planarAct = diff->addAction("Planar");
        planarAct->setCheckable(true);
        planarAct->setChecked(true);
        fmtGroup->addAction(planarAct);
        auto* interAct = diff->addAction("Interleaved");
        interAct->setCheckable(true);
        fmtGroup->addAction(interAct);
        connect(planarAct, &QAction::toggled, this, [this, refreshMetricsForYuvSetting](bool chk){
            if(chk) { yuvDiff.isPlanar = true; refreshMetricsForYuvSetting(); }
        });
        connect(interAct, &QAction::toggled, this, [this, refreshMetricsForYuvSetting](bool chk){
            if(chk) { yuvDiff.isPlanar = false; refreshMetricsForYuvSetting(); }
        });

        diff->addSeparator();
        auto* ordGroup = new QActionGroup(this);
        auto* dispOrdAct = diff->addAction("Display order");
        dispOrdAct->setCheckable(true);
        dispOrdAct->setChecked(true);
        ordGroup->addAction(dispOrdAct);
        auto* decOrdAct = diff->addAction("Decode order");
        decOrdAct->setCheckable(true);
        ordGroup->addAction(decOrdAct);
        connect(dispOrdAct, &QAction::toggled, this, [this, refreshMetricsForYuvSetting](bool checked){
            if(checked) { yuvDiff.isDisplayOrder = true; refreshMetricsForYuvSetting(); }
        });
        connect(decOrdAct, &QAction::toggled, this, [this, refreshMetricsForYuvSetting](bool checked){
            if(checked) { yuvDiff.isDisplayOrder = false; refreshMetricsForYuvSetting(); }
        });

        diff->addSeparator();
        auto* cropAct = diff->addAction("Use stream crop values");
        cropAct->setCheckable(true);
        cropAct->setChecked(true);
        connect(cropAct, &QAction::toggled, this, [this, refreshMetricsForYuvSetting](bool checked){
            yuvDiff.useCrop = checked;
            refreshMetricsForYuvSetting();
        });

        QAction* offsetAct = diff->addAction(QString("Picture offset (%1)...").arg(yuvDiff.pictureOffset));
        connect(offsetAct, &QAction::triggered, this, [this, offsetAct, refreshMetricsForYuvSetting]{
            bool ok = false;
            int off = QInputDialog::getInt(this, "Picture offset", "Enter picture offset:", yuvDiff.pictureOffset, -10000, 10000, 1, &ok);
            if(ok) {
                yuvDiff.pictureOffset = off;
                offsetAct->setText(QString("Picture offset (%1)...").arg(off));
                refreshMetricsForYuvSetting();
            }
        });
        diff->addAction("Set picture offset here", this, [this, offsetAct, refreshMetricsForYuvSetting]{
            const int decodeIndex = currentDecodePictureIndex();
            if(decodeIndex >= 0) {
                if(std::size_t(decodeIndex)>=streamFrames.size())return;
                const auto selectedPictureIndex=sqa::metricReferenceFrameIndex(streamFrames[std::size_t(decodeIndex)],yuvDiff.isDisplayOrder);
                if(!selectedPictureIndex) {
                    statusBar()->showMessage("YUV offset unavailable: selected picture has no known display position");
                    return;
                }
                // The selected stream picture is the anchor at YUV frame 0.
                // readFrameSamples maps streamIndex -> streamIndex+pictureOffset.
                yuvDiff.pictureOffset = -*selectedPictureIndex;
                offsetAct->setText(QString("Picture offset (%1)...").arg(yuvDiff.pictureOffset));
                statusBar()->showMessage(QString("YUV picture offset set to %1 (selected picture maps to YUV frame 0)").arg(yuvDiff.pictureOffset));
                refreshMetricsForYuvSetting();
            }
        });

        diff->addSeparator();
        auto* bitModeGroup = new QActionGroup(this);
        auto* streamBitAct = diff->addAction("Use stream bitdepth");
        streamBitAct->setCheckable(true);
        bitModeGroup->addAction(streamBitAct);

        auto* maxBitAct = diff->addAction("Use max stream bitdepth");
        maxBitAct->setCheckable(true);
        bitModeGroup->addAction(maxBitAct);

        auto* bit16Act = diff->addAction("Use 16 bit bitdepth");
        bit16Act->setCheckable(true);
        bitModeGroup->addAction(bit16Act);

        auto* setBitMenu = diff->addMenu("Set YUV bitdepth");
        auto* exactBitGroup = new QActionGroup(this);
        const int depths[] = {8, 9, 10, 12, 14, 16};
        for(int bd : depths) {
            auto* bAct = setBitMenu->addAction(QString("%1-bit").arg(bd));
            bAct->setCheckable(true);
            if(bd == 8) bAct->setChecked(true);
            exactBitGroup->addAction(bAct);
            connect(bAct, &QAction::toggled, this, [this, bd, refreshMetricsForYuvSetting](bool checked){
                if(checked) {
                    yuvDiff.bitDepth = bd;
                    yuvDiff.useStreamBitDepth=false;
                    statusBar()->showMessage(QString("YUV bitdepth set to %1-bit").arg(bd));
                    refreshMetricsForYuvSetting();
                }
            });
        }
        streamBitAct->setChecked(true);
        connect(streamBitAct, &QAction::toggled, this, [this, refreshMetricsForYuvSetting](bool chk){
            if(chk && !pictures.empty() && pictures[0].sequenceNal && sequences.contains(*pictures[0].sequenceNal)) {
                yuvDiff.useStreamBitDepth=true;
                refreshMetricsForYuvSetting();
            }
        });
        connect(maxBitAct, &QAction::toggled, this, [this, refreshMetricsForYuvSetting](bool chk){
            if(chk && !pictures.empty()) {
                unsigned maximum = 8;
                bool foundSequence = false;
                for(const auto& picture : pictures) {
                    if(picture.sequenceNal && sequences.contains(*picture.sequenceNal)) {
                        maximum = std::max(maximum, sequences.at(*picture.sequenceNal).bitDepth);
                        foundSequence = true;
                    }
                }
                if(foundSequence) {
                    yuvDiff.bitDepth = int(maximum);
                    yuvDiff.useStreamBitDepth=false;
                    refreshMetricsForYuvSetting();
                }
            }
        });
        connect(bit16Act, &QAction::toggled, this, [this, refreshMetricsForYuvSetting](bool chk){
            if(chk) { yuvDiff.useStreamBitDepth=false; yuvDiff.bitDepth = 16; refreshMetricsForYuvSetting(); }
        });

        diff->addSeparator();
        auto* checkChangesAct = diff->addAction("Check for file changes");
        checkChangesAct->setCheckable(true);
        checkChangesAct->setChecked(true);
        connect(checkChangesAct, &QAction::toggled, this, [this](bool chk){ yuvDiff.checkForFileChanges = chk; });
        auto* langMenu = menuBar()->addMenu("&Language");
        auto* langGroup = new QActionGroup(this);
        auto* enAct = langMenu->addAction("English");
        enAct->setCheckable(true);
        langGroup->addAction(enAct);
        auto* zhAct = langMenu->addAction("简体中文");
        zhAct->setCheckable(true);
        langGroup->addAction(zhAct);

        if(sqa::I18nManager::instance().currentLanguage() == sqa::Language::Chinese) zhAct->setChecked(true);
        else enAct->setChecked(true);

        connect(enAct, &QAction::triggered, this, [this]{
            sqa::I18nManager::instance().setLanguage(sqa::Language::English);
            statusBar()->showMessage("Language switched to English", 3000);
        });
        connect(zhAct, &QAction::triggered, this, [this]{
            sqa::I18nManager::instance().setLanguage(sqa::Language::Chinese);
            statusBar()->showMessage("语言已切换为简体中文", 3000);
        });

        auto* options=menuBar()->addMenu("&Options");options->addAction("Not implemented")->setEnabled(false);
        auto* view=menuBar()->addMenu("&View");
        auto* help=menuBar()->addMenu("&Help");
        help->addAction("About SQA", this, [this]{
            QMessageBox::about(
                this,
                "About SQA",
                QString("<h3>SQA — SVAC Bitstream Analyzer</h3>"
                        "<p><b>Version %1</b></p>"
                        "<p>SVAC3 Video Bitstream Analyzer &amp; Visualizer</p>"
                        "<p>Independent decoder &amp; verification tool.</p>")
                    .arg(SQA_VERSION_STRING)
            );
        });

        frames->setParent(this);
        frames->hide();
        frames->setViewMode(QListView::IconMode);
        frames->setFlow(QListView::LeftToRight);
        frames->setWrapping(false);
        frames->setIconSize(QSize(96,64));
        frames->setTextElideMode(Qt::ElideNone);
        frames->setSpacing(4);
        frames->setMinimumHeight(frames->fontMetrics().lineSpacing()*3+100);

        streamViewWidget = new sqa::StreamDockWidget(this);
        connect(streamViewWidget, &sqa::StreamDockWidget::frameSelected, this, [this](int decIdx){
            for(int r = 0; r < frames->count(); ++r) {
                if(frames->item(r)->data(Qt::UserRole + 1).toInt() == decIdx) {
                    frames->setCurrentRow(r);
                    return;
                }
            }
            if(decIdx >= 0 && decIdx < frames->count()) frames->setCurrentRow(decIdx);
        });
        connect(streamViewWidget, &sqa::StreamDockWidget::requestRunAnalysis, this, [this]{
            if(streamViewWidget->currentModeIndex() == 2 && !yuvDiff.isLoaded()) {
                auto res = QMessageBox::question(this, "Metric Analysis",
                    "Debug YUV is not loaded yet.\nWould you like to open reference YUV file now to compute PSNR/SSIM?",
                    QMessageBox::Yes | QMessageBox::No);
                if(res == QMessageBox::Yes) {
                    QSettings s;
                    QString lastDir = s.value("recent/lastDir").toString();
                    QString path = QFileDialog::getOpenFileName(this, "Open debug YUV", lastDir, "YUV raw video (*.yuv *.bin *.raw);;All files (*.*)");
                    if(!path.isEmpty()) {
                        yuvDiff.openYuvFile(path);
                    }
                }
            }
            runFullStreamAnalysis();
        });
        connect(streamViewWidget, &sqa::StreamDockWidget::displayOrderChanged, this, [this](bool){
            populateStrip(true);
        });
        connect(streamViewWidget, &sqa::StreamDockWidget::showActiveRefsChanged, this, [this](bool){
            frames->viewport()->update();
        });
        streamDockWidget = dock("Stream View", "streamView", streamViewWidget, Qt::TopDockWidgetArea);

        connect(&decodeManager, &sqa::DecodeManager::pictureDecoded, this, [this](std::size_t index, const DecodedPictureView& view){
            if(int(index) < frames->count()) {
                auto* item = frames->item(int(index));
                const auto& thumbImg = !view.yuv.isNull() ? view.yuv : view.reconstruction;
                if(item && !thumbImg.isNull()) {
                    const auto& f = pictures[index].prefix;
                    const auto label = QString("Frame %1 · %2 · DOI %3\n%4 × %5 · layer %6\n%7")
                        .arg(index)
                        .arg(f.codingType == 1 ? "I" : f.codingType == 2 ? "P" : "B")
                        .arg(f.doi)
                        .arg(f.width)
                        .arg(f.height)
                        .arg(f.layer)
                        .arg(view.state);
                    item->setText(label);
                    item->setIcon(QIcon(QPixmap::fromImage(thumbImg.scaled(96, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation))));
                }
            }
            const auto& thumbImg = !view.yuv.isNull() ? view.yuv : view.reconstruction;
            if(index < streamFrames.size() && !thumbImg.isNull()) {
                streamFrames[index].thumbnail = thumbImg;
                if(streamViewWidget) {
                    streamViewWidget->updateFrameThumbnail(index, thumbImg);
                }
            }
        });

        syntaxDockWidget = new sqa::SyntaxDockWidget(this);
        connect(syntaxDockWidget, &sqa::SyntaxDockWidget::highlightHexRequested, this, [this](const QVariantList& addresses){
            if(!hexTable) return;
            hexTable->clearSelection();
            if(hexViewWidget) hexViewWidget->setSelectedBytes({});
            if(addresses.isEmpty()) return;
            for(const auto& address : addresses) {
                const auto offset = address.toULongLong();
                hexTable->selectionModel()->select(hex->index(int(offset / 16), int(offset % 16) + 1), QItemSelectionModel::Select);
            }
            hexTable->scrollTo(hex->index(int(addresses.first().toULongLong() / 16), 0), QAbstractItemView::PositionAtTop);
            if(hexViewWidget) {
                const auto offset = addresses.first().toULongLong();
                hexViewWidget->jumpTo(offset);
                QList<quint64> selectedBytes;
                selectedBytes.reserve(addresses.size());
                for(const auto& address : addresses) selectedBytes.append(address.toULongLong());
                hexViewWidget->setSelectedBytes(selectedBytes);
            }
        });
        connect(syntaxDockWidget, &sqa::SyntaxDockWidget::pictureJumpRequested, this, [this](int decIdx){
            const int r = rowForDecodePictureIndex(decIdx);
            if(r >= 0 && frames) frames->setCurrentRow(r);
        });
        syntaxDock = dock("Syntax Info","syntaxInfo",syntaxDockWidget,Qt::LeftDockWidgetArea);
        syntaxDock->setMinimumWidth(240);
        auto* selectionPanel=new QWidget;selectionPanel->setObjectName("selectionPanel");
        selectionPanel->setStyleSheet("QLabel { font-family: 'Segoe UI', sans-serif; font-size: 11px; }");
        auto* selectionGrid=new QGridLayout(selectionPanel);selectionGrid->setContentsMargins(3,2,3,2);selectionGrid->setHorizontalSpacing(4);selectionGrid->setVerticalSpacing(1);
        const QStringList fields={
            "Width:","Height:","Pictures:","Color format:","Bitdepth Y,C:","Tile col, row:","Slice #:","QpY/QpCb/QpCr:",
            "CTB address:","CTB col, row:","Pixel X,Y:","4x4 Z-scan idx:","CU X,Y:","CU Size,Depth:","CU pred mode:","CU split:",
            "PU shape:","PU size:","PU type:","TU depth:","TU size:","TU type:","MV L0:","MV L1:"
        };
        for(int i=0;i<fields.size();++i){
            auto* label=new QLabel(fields[i]);label->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
            auto* value=new QLabel("N/A");value->setAlignment(Qt::AlignLeft|Qt::AlignVCenter);value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            selectionValues[i]=value;
            selectionGrid->addWidget(label,i%8,(i/8)*2);
            selectionGrid->addWidget(value,i%8,(i/8)*2+1);
        }
        selectionGrid->setColumnStretch(0,0);selectionGrid->setColumnStretch(1,1);
        selectionGrid->setColumnStretch(2,0);selectionGrid->setColumnStretch(3,1);
        selectionGrid->setColumnStretch(4,0);selectionGrid->setColumnStretch(5,1);
        selectionGrid->setRowStretch(8,1);selection->setParent(selectionPanel);selection->hide();
        auto* selectionScroll = new QScrollArea;
        selectionScroll->setObjectName("selectionScrollArea");
        selectionScroll->setWidget(selectionPanel);
        selectionScroll->setWidgetResizable(true);
        selectionScroll->setFrameShape(QFrame::NoFrame);
        selectionScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        selectionScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        selectionScroll->setStyleSheet("QScrollArea { background: transparent; border: none; } QWidget#selectionPanel { background: transparent; }");
        selectionDock = dock("Selection Info","selectionInfo",selectionScroll,Qt::BottomDockWidgetArea);
        selectionDock->setMinimumWidth(240);
        selectionDock->setMinimumHeight(130);
        auto* table=new QTableView;table->setModel(hex);table->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        hexTable=table;
        table->verticalHeader()->hide();table->setSelectionBehavior(QAbstractItemView::SelectRows);table->setColumnWidth(0,90);
        for(int c=1;c<17;++c)table->setColumnWidth(c,30);
        table->horizontalHeader()->setStretchLastSection(true);
        unitInfoWidget = new sqa::UnitInfoWidget;
        hexViewWidget = new sqa::HexViewWidget;
        dpbInfoWidget = new sqa::DpbInfoWidget;
        dpbInfoWidget->frameSelected = [this](int frameIdx){
            if(frameIdx >= 0 && frameIdx < frames->count()) {
                frames->setCurrentRow(frameIdx);
            }
        };

        auto* units=new QTabWidget;units->setObjectName("unitTabs");units->setTabPosition(QTabWidget::South);
        units->addTab(unitInfoWidget,"Unit Info");
        units->addTab(hexViewWidget,"Hex View");
        units->addTab(dpbInfoWidget,"DPB info");
        unitDock = dock("Unit Info","unitInfo",units,Qt::BottomDockWidgetArea);
        unitDock->setMinimumWidth(260);
        table->setParent(unitDock);table->hide();
        status->setReadOnly(true);status->setPlainText("Ready. Open an SVAC bitstream.\nIntra pictures are decoded dynamically when the currently supported syntax permits it.");
        auto* logs=new QTabWidget;logs->setObjectName("statusTabs");logs->setTabPosition(QTabWidget::South);auto* errors=new QPlainTextEdit;errors->setReadOnly(true);logs->addTab(errors,"Errors");logs->addTab(status,"Status");logs->setCurrentIndex(1);
        statusDock = dock("Status","status",logs,Qt::BottomDockWidgetArea);
        statusDock->setMinimumWidth(160);
        for(auto* d:{streamDockWidget,syntaxDock,selectionDock,unitDock,statusDock}) {
            if(d) view->addAction(d->toggleViewAction());
        }
        view->addSeparator();
        view->addAction("Reattach All Floating Windows", this, [this]{ reattachAllDocks(); });
        view->addAction("Restore Layout", this, [this]{
            restoreState(defaultLayout);
            ensureBottomDocksLayout();
            adjustDockProportions();
        });
        ensureBottomDocksLayout();
        adjustDockProportions();
        defaultLayout = saveState();
        QSettings settings;
        restoreGeometry(settings.value("geometry").toByteArray());
        if(settings.contains("layout")) {
            restoreState(settings.value("layout").toByteArray());
        }
        if(settings.contains("app/lastMode")) {
            const QString savedMode = settings.value("app/lastMode").toString();
            for(auto* act : group->actions()) {
                if(act->text() == savedMode) {
                    act->trigger();
                    break;
                }
            }
        }
        ensureBottomDocksLayout();
        adjustDockProportions();
        QTimer::singleShot(50, this, [this]() {
            ensureBottomDocksLayout();
            adjustDockProportions();
        });
        statusBar()->showMessage("Ready");
        connect(syntax,&QTreeWidget::currentItemChanged,this,[this](QTreeWidgetItem* item){
            if(!item)return;
            const auto addresses=item->data(0,Qt::UserRole).toList();if(addresses.isEmpty())return;
            if(hexTable) {
                hexTable->clearSelection();
                for(const auto& address:addresses) {
                    const auto offset=address.toULongLong();
                    hexTable->selectionModel()->select(hex->index(int(offset/16),int(offset%16)+1),QItemSelectionModel::Select);
                }
                hexTable->scrollTo(hex->index(int(addresses.first().toULongLong()/16),0),QAbstractItemView::PositionAtTop);
            }
            if(hexViewWidget && !addresses.isEmpty()) {
                const auto offset = addresses.first().toULongLong();
                hexViewWidget->jumpTo(offset);
                QList<quint64> selectedBytes;
                selectedBytes.reserve(addresses.size());
                for(const auto& address : addresses) selectedBytes.append(address.toULongLong());
                hexViewWidget->setSelectedBytes(selectedBytes);
            }
            statusBar()->showMessage(QString("%1: value %2, %3 bits; source byte %4").arg(item->text(1),item->text(3),item->text(4),addresses.first().toString()));
        });
        connect(frames,&QListWidget::currentRowChanged,this,[this](int row){
            if(row<0 || !frames->item(row))return;
            const int decIdx = frames->item(row)->data(Qt::UserRole + 1).isValid()
                                   ? frames->item(row)->data(Qt::UserRole + 1).toInt()
                                   : row;
            showPicture(decIdx);
            if(streamViewWidget) streamViewWidget->setCurrentFrame(decIdx);
            const auto nalIndex=frames->item(row)->data(Qt::UserRole).toULongLong();if(nalIndex>=nals.size())return;
            const auto& n=nals[nalIndex];
            selection->setRowCount(0);
            selectionBaseRows=0;
            for(const auto& entry:pictures)if(entry.headerNal==nalIndex) {
                const auto& p=entry.prefix;
                if(p.prefixComplete) {
                    QString decodedState="No";
                    const auto pictureIndex=std::size_t(&entry-&pictures.front());
                    if(pictureIndex<decodedPictures().size())decodedState=decodedPictures()[pictureIndex].state;
                    const std::pair<QString,QString> info[]={{"Dimensions",QString("%1 × %2").arg(p.width).arg(p.height)},{"Picture type",p.codingType==1?"I":p.codingType==2?"P":"B"},{"DOI (8-bit)",QString::number(p.doi)},{"Bit depth",QString::number(p.bitDepth)},{"Decoded",decodedState},{"Picture QP",p.referencePrefixComplete?QString::number(p.qp):"Unavailable"}};
                    for(const auto& [key,value]:info){const auto r=selection->rowCount();selection->insertRow(r);selection->setItem(r,0,new QTableWidgetItem(key));selection->setItem(r,1,new QTableWidgetItem(value));}
                }
                break;
            }
            selectionBaseRows=selection->rowCount();

            if(syntax->topLevelItemCount()==0 && !nals.empty()) {
                buildFullNalSyntaxTree(nalIndex);
            } else {
                focusNalInSyntaxTree(nalIndex);
            }
            updateDedicatedSyntaxTabs(decIdx);
            hexTable->selectRow(int(n.offset/16));hexTable->scrollTo(hex->index(int(n.offset/16),0),QAbstractItemView::PositionAtTop);
            if(hexViewWidget) {
                hexViewWidget->jumpTo(n.offset);
            }
            if(dpbInfoWidget) {
                dpbInfoWidget->setDpb(streamFrames, decIdx, (decIdx >= 0 && std::size_t(decIdx) < streamFrames.size()) ? streamFrames[decIdx].references : std::vector<std::size_t>{});
            }
        });
        connect(&loader,&QFutureWatcherBase::finished,this,[this,open]{
            auto result=loader.result();open->setEnabled(true);
            if(!result.error.isEmpty()) { status->appendPlainText(result.error);statusBar()->showMessage("Open failed");return; }
            hex->replace(std::move(result.bytes));canvas->file=pendingFile;canvas->update();
            if(hexViewWidget) {
                hexViewWidget->setBitstream(hex->bytes);
            }
            syntax->clear();frames->clear();selection->setRowCount(0);
            nals=std::move(result.nals);
            sequences=std::move(result.sequences);
            pictures=std::move(result.pictures);
            parameters=std::move(result.parameters);
            patches=std::move(result.patches);
            seis=std::move(result.seis);
            extensions=std::move(result.extensions);
            decodeManager.setInitialState(std::move(result.decodedPictures), std::move(result.dpb), result.decodedCount);
            references=std::move(result.references);
            distances=std::move(result.distances);
            if(syntaxDockWidget) {
                sqa::SyntaxDataContext ctx;
                ctx.nals = &nals;
                ctx.sequences = &sequences;
                ctx.pictures = &pictures;
                ctx.parameters = &parameters;
                ctx.patches = &patches;
                ctx.seis = &seis;
                ctx.extensions = &extensions;
                ctx.decodedPictures = &decodeManager.decodedPictures();
                ctx.dpb = decodeManager.dpbPtr();
                ctx.references = &references;
                ctx.distances = &distances;
                ctx.decodedPictureCount = decodeManager.decodedCountPtr();
                ctx.ensureDecoded = [this](std::size_t idx){ decodePictureUpTo(idx); };
                syntaxDockWidget->setDataContext(ctx);
                syntaxDockWidget->clear();
            }
            setWindowTitle(QFileInfo(pendingFile).fileName()+" | SQA — SVAC Bitstream Analyzer");
            if(streamDockWidget) streamDockWidget->setWindowTitle(QString("Stream View | SVAC3 | %1").arg(QDir::toNativeSeparators(pendingFile)));
            status->clear();
            status->appendPlainText(QString("Complete. Found %1 pictures, %2 NAL units.\n").arg(pictures.size()).arg(nals.size()));
            const auto& decPics = decodeManager.decodedPictures();
            for(std::size_t i=0;i<decPics.size();++i){
                if(!decPics[i].reconstruction.isNull()){
                    status->appendPlainText(QString("Decoded %1 / %2 pictures.").arg(i + 1).arg(decPics.size()));
                }
            }
            status->appendPlainText(QString("Decoded %1 / %2 pictures on load; selecting a later picture decodes the missing ones first.\n")
                                        .arg(decodeManager.decodedCount()).arg(decPics.size()));
            for(std::size_t i=0;i<decPics.size();++i){
                const auto& picture=decPics[i];
                if(!picture.error.isEmpty())status->appendPlainText(QString("Frame %1 decode: %2").arg(i).arg(picture.error));
                if(!picture.filterError.isEmpty())status->appendPlainText(QString("Frame %1 filter unavailable: %2").arg(i).arg(picture.filterError));
            }
            if(nals.empty())status->appendPlainText("No SVAC four-byte start codes found. Format not recognized.");
            buildFullNalSyntaxTree(0);
            updateDedicatedSyntaxTabs(0);
            populateStrip();
            // Only a bounded prefix is decoded on load so a very long stream
            // cannot stall the UI; the remaining pictures decode on demand and
            // are reported one by one when selected.
            statusBar()->showMessage(QString("Decoded %1 / %2 pictures").arg(decodeManager.decodedCount()).arg(pictures.size()));
        });
    }


    void MainWindow::chooseFile(){
        QSettings s;
        QString lastDir = s.value("recent/lastDir").toString();
        const auto path=QFileDialog::getOpenFileName(this,"Open SVAC bitstream",lastDir,"Bitstreams (*.bin *.svac *.avs3);;All files (*)");
        if(!path.isEmpty()) {
            addRecentFile(path);
            openFile(path);
        }
    }


    void MainWindow::openFile(const QString& path) {
        if(loader.isRunning()){statusBar()->showMessage("A file is already loading");return;}
        ++streamLoadGeneration;
        addRecentFile(path);
        canvas->returnToPrediction={};canvas->referenceBack->setVisible(false);canvas->closeInterpolationPopup();
        pendingFile=path;findChild<QAction*>("openBitstream")->setEnabled(false);statusBar()->showMessage("Loading…");
        loader.setFuture(QtConcurrent::run([path]{
            LoadedStream result;
            QFile f(path);if(!f.open(QIODevice::ReadOnly)){result.error=f.errorString();return result;}
            if(f.size()>512ll*1024*1024){result.error="This initial byte viewer is limited to 512 MiB; mapped large-file loading is pending.";return result;}
            result.bytes=f.readAll();
            if(f.error()!=QFileDevice::NoError){result.error=f.errorString();return result;}
            result.nals=sqa::scanNals(std::span(reinterpret_cast<const std::uint8_t*>(result.bytes.constData()),std::size_t(result.bytes.size())));
            for(std::size_t i=0;i<result.nals.size();++i) {
                if(result.nals[i].type==7)result.sequences.emplace(i,sqa::parseSequence(result.nals[i]));
                else if(result.nals[i].type==6)result.seis.emplace(i,sqa::parseSei(result.nals[i]));
                else if(result.nals[i].type==5)result.extensions.emplace(i,sqa::parseSurveillanceExtension(result.nals[i]));
            }
            result.pictures=sqa::indexPictures(result.nals,result.sequences);
            result.parameters=sqa::indexPictureParameters(result.nals,result.sequences);
            result.patches=sqa::indexPatches(result.nals,result.sequences,result.parameters,result.pictures);
            result.decodedPictures.resize(result.pictures.size());
            for(auto& view:result.decodedPictures)view.state="Not decoded";
            const auto references=sqa::indexReferencePictures(result.nals,result.sequences,result.pictures);
            std::vector<std::optional<std::int64_t>> distances(result.pictures.size());
            for(std::size_t i=0;i<result.pictures.size();++i){
                const auto& p=result.pictures[i];
                if(references[i].logicalDoi && p.sequenceNal && result.sequences.contains(*p.sequenceNal))
                    distances[i]=2*(*references[i].logicalDoi+p.prefix.outputDelay-result.sequences.at(*p.sequenceNal).outputReorderDelay);
            }
            auto dpb = std::make_shared<sqa::DecodedPictureBuffer>(result.pictures.size()+1);
            const std::size_t initialCount = std::min<std::size_t>(5, result.pictures.size());
            sqa::DecodeContext ctx{
                result.nals, result.patches, result.sequences, result.pictures,
                result.parameters, references, distances
            };
            sqa::DecodeManager::decodeInitialPictures(initialCount, ctx, result.decodedPictures, dpb);
            result.dpb = std::move(dpb);
            result.references = std::move(references);
            result.distances = std::move(distances);
            result.decodedCount = initialCount;
            return result;
        }));
    }


    void MainWindow::dragEnterEvent(QDragEnterEvent* e) {if(e->mimeData()->hasUrls() && e->mimeData()->urls().size()==1 && e->mimeData()->urls().first().isLocalFile())e->acceptProposedAction();}


    void MainWindow::dropEvent(QDropEvent* e) {if(e->mimeData()->hasUrls() && e->mimeData()->urls().size()==1)openFile(e->mimeData()->urls().first().toLocalFile());}


    void MainWindow::closeEvent(QCloseEvent* e) {
        QSettings s;
        s.setValue("geometry", saveGeometry());
        s.setValue("layout", saveState());
        if(canvas) s.setValue("app/lastMode", canvas->mode);
        s.setValue("app/language", sqa::I18nManager::instance().currentLanguage() == sqa::Language::Chinese ? "zh_CN" : "en_US");
        QMainWindow::closeEvent(e);
    }


    void MainWindow::runAutomatedSnapshot(const QString& bitstreamPath, const QString& outputDir) {
        QDir().mkpath(outputDir);
        resize(1440, 900);
        openFile(bitstreamPath);

        auto* openAct = findChild<QAction*>("openBitstream");
        auto* selWidget = findChild<QWidget*>("selectionPanel");
        auto* synDock = findChild<QDockWidget*>("syntaxInfo");

        // Wait for bitstream to load and decode
        QElapsedTimer timer; timer.start();
        while((!openAct || !openAct->isEnabled() || frames->count() == 0) && timer.elapsed() < 8000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(50);
            if(!openAct) openAct = findChild<QAction*>("openBitstream");
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 200);

        auto saveWidget = [&](QWidget* widget, const QString& filename) {
            if(!widget) return;
            QPixmap pix = widget->grab();
            pix.save(QDir(outputDir).filePath(filename));
        };

        // Snapshot 1: Main window default view
        saveWidget(this, "01_main_window_default.png");
        saveWidget(selWidget, "02_selection_info.png");
        saveWidget(synDock, "03_syntax_info.png");
        saveWidget(streamDockWidget, "04_stream_view_thumbnails.png");

        // Snapshot 2: Bars view
        if(streamViewWidget) {
            streamViewWidget->setModeIndex(1);
            QCoreApplication::processEvents();
            saveWidget(streamDockWidget, "05_stream_view_bars.png");

            // Snapshot 3: Buffer view
            streamViewWidget->setModeIndex(3);
            QCoreApplication::processEvents();
            saveWidget(streamDockWidget, "06_stream_view_buffer.png");

            // Snapshot 4: Hierarchy view
            streamViewWidget->setModeIndex(4);
            QCoreApplication::processEvents();
            saveWidget(streamDockWidget, "07_stream_view_hierarchy.png");

            // Snapshot 5: Restore Thumbnails
            streamViewWidget->setModeIndex(0);
            QCoreApplication::processEvents();
        }

        // Snapshot 6: Canvas Prediction mode
        canvas->setMode("Prediction");
        canvas->pixelSelected(QPoint(2, 2));
        QCoreApplication::processEvents();
        saveWidget(canvas, "08_canvas_prediction.png");

        // Snapshot 7: Prediction details (full window + zoomed details)
        if(canvas->openDetails()) {
            canvas->details->scale = 0.85;
            canvas->details->offset = QPointF(40, 40);
            canvas->details->update();
            QCoreApplication::processEvents();
            saveWidget(this, "09_main_prediction_details.png");
            canvas->closeDetails();
        }

        // Snapshot 8: Transform mode & details (full window + fitted pipeline)
        canvas->setMode("Transform");
        canvas->pixelSelected(QPoint(2, 2));
        QCoreApplication::processEvents();
        saveWidget(canvas, "10_canvas_transform.png");
        if(canvas->openDetails()) {
            canvas->details->scale = 0.72;
            canvas->details->offset = QPointF(20, 20);
            canvas->details->selectedSample = DetailScene::SampleHit{0, QPoint(1, 0)};
            canvas->details->update();
            QCoreApplication::processEvents();
            saveWidget(this, "11_main_transform_details.png");
            canvas->closeDetails();
        }

        // Snapshot 9: Loop Filter (Deblocking) mode & details
        canvas->setMode("Loop Filter");
        canvas->pixelSelected(QPoint(2, 2));
        QCoreApplication::processEvents();
        saveWidget(canvas, "12_canvas_loop_filter.png");
        if(canvas->openDetails()) {
            QCoreApplication::processEvents();
            canvas->details->triggerFirstBoundaryClick();
            QCoreApplication::processEvents();
            saveWidget(canvas->details, "13_details_loop_filter.png");
            canvas->closeDetails();
        }

        // Snapshot 10: P frame (frame 1) Prediction & Inter MV details
        if(frames->count() > 1) {
            frames->setCurrentRow(1);
            QCoreApplication::processEvents();
            canvas->setMode("Prediction");
            QPoint mvPt(80, 16);
            qint64 bestDist = -1;
            for(const auto& mv : canvas->motionVectors) {
                const qint64 d = qAbs(mv.displacement.x()) + qAbs(mv.displacement.y());
                if(d > bestDist) {
                    bestDist = d;
                    mvPt = mv.predictionBlock.center();
                }
            }
            if(auto* selDock = selWidget ? qobject_cast<QDockWidget*>(selWidget->parentWidget() ? selWidget->parentWidget()->parentWidget() : nullptr) : nullptr) {
                resizeDocks({selDock}, {380}, Qt::Horizontal);
            }
            canvas->pixelSelected(mvPt);
            QCoreApplication::processEvents();
            saveWidget(this, "14_main_p_frame_mv.png");

            if(canvas->openDetails()) {
                canvas->details->scale = 0.85;
                canvas->details->offset = QPointF(40, 40);
                canvas->details->update();
                QCoreApplication::processEvents();
                saveWidget(this, "15_main_inter_mv_details.png");
                canvas->closeDetails();
            }
        }
    }


