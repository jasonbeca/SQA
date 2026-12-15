#pragma once

#include <QtWidgets>
#include <cmath>
#include <algorithm>
#include "canvas.h"
#include "core/deblocking_edge_summary.h"
#include "core/filter_sample_comparison.h"

namespace sqa {

class CanvasRenderers {
public:
    static QRect calculateVisibleImageRect(const QRect& vp, const QRect& target, double sx, double sy, int imgWidth, int imgHeight) {
        if (sx <= 0.0 || sy <= 0.0 || imgWidth <= 0 || imgHeight <= 0) return QRect(0, 0, imgWidth, imgHeight);
        const QRectF visibleScreenRect = QRectF(vp).intersected(target);
        if (visibleScreenRect.isEmpty()) return QRect();
        const int imgLeft = std::clamp(int(std::floor((visibleScreenRect.left() - target.x()) / sx)), 0, imgWidth);
        const int imgTop = std::clamp(int(std::floor((visibleScreenRect.top() - target.y()) / sy)), 0, imgHeight);
        const int imgRight = std::clamp(int(std::ceil((visibleScreenRect.right() - target.x()) / sx)), 0, imgWidth);
        const int imgBottom = std::clamp(int(std::ceil((visibleScreenRect.bottom() - target.y()) / sy)), 0, imgHeight);
        return QRect(imgLeft, imgTop, std::max(0, imgRight - imgLeft), std::max(0, imgBottom - imgTop));
    }

    static void renderCodingFlow(QPainter& p, const Canvas& c, const QRect& vp, const std::function<QRectF(QRect)>& mapped, const QRect& visibleImgRect = QRect()) {
        p.save();
        QFont flowFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        flowFont.setPixelSize(10);
        p.setFont(flowFont);
        p.setPen(QColor(210, 210, 90));
        for (qsizetype idx = 0; idx < c.blocks.size(); ++idx) {
            const auto& b = c.blocks[idx];
            if (!visibleImgRect.isEmpty() && !b.geometry.intersects(visibleImgRect)) continue;
            const auto mr = mapped(b.geometry);
            if (!mr.intersects(vp)) continue;
            const QString text = c.number(idx);
            if (mr.width() >= 6 && mr.height() >= 6) {
                p.drawText(mr, Qt::AlignCenter, text);
            }
        }
        p.restore();
    }

    static void renderPredictionSkipHatching(QPainter& p, const Canvas& c, const QRect& vp, const std::function<QRectF(QRect)>& mapped, const QRect& visibleImgRect = QRect()) {
        QVector<QRect> shaded;
        for (const auto& mv : c.motionVectors) {
            if (!visibleImgRect.isEmpty() && !mv.predictionBlock.intersects(visibleImgRect)) continue;
            if (mv.predictionMode.startsWith("Skip", Qt::CaseInsensitive) && !shaded.contains(mv.predictionBlock)) {
                const auto mr = mapped(mv.predictionBlock);
                if (mr.intersects(vp)) {
                    shaded.append(mv.predictionBlock);
                    p.fillRect(mr.adjusted(1, 1, -1, -1), QBrush(QColor(35, 75, 75), Qt::BDiagPattern));
                }
            }
        }
    }

    static void renderBlockSplitGrid(QPainter& p, const Canvas& c, const QRect& vp, const std::function<QRectF(QRect)>& mapped, const QRect& visibleImgRect = QRect()) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        if (c.mode == "Prediction" || c.mode == "Ref") {
            p.setPen(QPen(QColor(50, 220, 50), 0.5)); // Bright green thin line for PU partition lines (0.5)
            for (const auto& b : c.blocks) {
                if (!visibleImgRect.isEmpty() && !b.geometry.intersects(visibleImgRect)) continue;
                if (b.predictionBlocks.size() > 1 && mapped(b.geometry).intersects(vp)) {
                    for (const auto& pb : b.predictionBlocks) {
                        p.drawRect(mapped(QRect(pb.x, pb.y, pb.width, pb.height)));
                    }
                }
            }
            for (const auto& inter : c.interLeaves) {
                const QRect interGeom(inter.geometry.x, inter.geometry.y, inter.geometry.width, inter.geometry.height);
                if (!visibleImgRect.isEmpty() && !interGeom.intersects(visibleImgRect)) continue;
                if (interPredictionHasSubblocks(inter) && mapped(interGeom).intersects(vp)) {
                    for (const auto& subRect : interPredictionSubblockGeometries(inter)) {
                        p.drawRect(mapped(subRect));
                    }
                }
            }
        }
        if (c.mode == "Transform") {
            // 1. Passive / Implicit TU splits: dashed yellow lines
            QPen dashPen(QColor(215, 215, 60), 0.5);
            dashPen.setDashPattern({6, 4});
            p.setPen(dashPen);
            if (c.transformTreeFilter != Canvas::TransformTreeFilter::C) {
                for (const auto& b : c.blocks) {
                    if (!visibleImgRect.isEmpty() && !b.geometry.intersects(visibleImgRect)) continue;
                    const auto r = b.geometry;
                    if (!mapped(r).intersects(vp)) continue;
                    if (b.predictionBlocks.size() > 1) {
                        for (const auto& pb : b.predictionBlocks) {
                            p.drawRect(mapped(QRect(pb.x, pb.y, pb.width, pb.height)));
                        }
                    }
                }
            }
            // 2. Explicit TU splits: solid yellow lines
            p.setPen(QPen(QColor(235, 230, 45), 0.5, Qt::SolidLine));
            for (const auto& tb : c.transforms) {
                if (c.transformTreeFilter == Canvas::TransformTreeFilter::L && tb.component != 0) continue;
                if (c.transformTreeFilter == Canvas::TransformTreeFilter::C && tb.component == 0) continue;
                if (tb.component == 0) {
                    if (!visibleImgRect.isEmpty() && !tb.geometry.intersects(visibleImgRect)) continue;
                    const auto cu = std::find_if(c.blocks.begin(), c.blocks.end(), [&](const auto& b) {
                        return b.geometry.contains(tb.geometry.topLeft());
                    });
                    if (cu != c.blocks.end()) {
                        if (cu->predictionBlocks.size() > 1 || cu->geometry.width() > 32 || cu->geometry.height() > 32) continue;
                        if (tb.geometry != cu->geometry) {
                            const auto mr = mapped(tb.geometry);
                            if (mr.intersects(vp)) p.drawRect(mr);
                        }
                    }
                } else {
                    const QRect lumaGeom(tb.geometry.x() * 2, tb.geometry.y() * 2, tb.geometry.width() * 2, tb.geometry.height() * 2);
                    if (!visibleImgRect.isEmpty() && !lumaGeom.intersects(visibleImgRect)) continue;
                    const auto mr = mapped(lumaGeom);
                    if (mr.intersects(vp)) p.drawRect(mr);
                }
            }

            // 3. Secondary Transform (ST) indicator
            p.save();
            QFont stFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            stFont.setPixelSize(11);
            stFont.setBold(true);
            p.setFont(stFont);
            p.setPen(QColor(245, 235, 35)); // Bright yellow
            for (const auto& tb : c.transforms) {
                const bool hasSec = (c.transformTreeFilter == Canvas::TransformTreeFilter::C) ?
                    (tb.component > 0 && tb.hasSecondaryTransform) :
                    (c.transformTreeFilter == Canvas::TransformTreeFilter::L ? (tb.component == 0 && tb.hasSecondaryTransform) : tb.hasSecondaryTransform);
                if (hasSec) {
                    const int scale = tb.component ? 2 : 1;
                    const QRect lumaGeom(tb.geometry.x() * scale, tb.geometry.y() * scale, tb.geometry.width() * scale, tb.geometry.height() * scale);
                    if (!visibleImgRect.isEmpty() && !lumaGeom.intersects(visibleImgRect)) continue;
                    const auto mr = mapped(lumaGeom);
                    if (mr.intersects(vp) && mr.width() >= 16 && mr.height() >= 14) {
                        p.drawText(mr.adjusted(2, 2, -3, -2), Qt::AlignBottom | Qt::AlignRight, "ST");
                    }
                }
            }
            p.restore();
        }
        if (c.mode == "Loop Filter") {
            p.setPen(QPen(QColor(200, 200, 32), 0.5, Qt::SolidLine)); // Yellow grid for Loop Filter
        } else {
            p.setPen(QPen(QColor(12, 71, 138), 0.5, Qt::SolidLine)); // CTU internal partition lines (0.5 fine line)
        }
        if (c.mode == "Transform" && c.transformTreeFilter == Canvas::TransformTreeFilter::C && !c.chromaLeaves.empty()) {
            for (const auto& cl : c.chromaLeaves) {
                const QRect r(int(cl.geometry.x), int(cl.geometry.y), int(cl.geometry.width), int(cl.geometry.height));
                if (!visibleImgRect.isEmpty() && !r.intersects(visibleImgRect)) continue;
                const auto mr = mapped(r);
                if (mr.intersects(vp)) p.drawRect(mr);
            }
        } else {
            for (const auto& b : c.blocks) {
                if (!visibleImgRect.isEmpty() && !b.geometry.intersects(visibleImgRect)) continue;
                const auto mr = mapped(b.geometry);
                if (mr.intersects(vp)) p.drawRect(mr);
            }
        }
        p.restore();
    }

    static void renderLoopFilterEdges(QPainter& p, const Canvas& c, const QRect& vp, const std::function<QRectF(QRect)>& mapped, const QRect& visibleImgRect = QRect()) {
        if (!visibleImgRect.isEmpty() && (visibleImgRect.width() <= 0 || visibleImgRect.height() <= 0)) return;
        const auto strengths = c.filterStages
            ? sqa::summarizeDeblockingEdges(c.filterStages->deblockingDecisions) : sqa::DeblockEdgeStrengths{};
        const auto colorForEdge = [&](bool vertical, unsigned x, unsigned y) {
            const auto found = strengths.find({0, vertical, x, y});
            if (found == strengths.end() || !found->second) return QColor(145, 145, 145); // Unavailable
            const int fs = *found->second;
            if (fs == 0) return QColor(225, 40, 40);
            if (fs == 1) return QColor(245, 140, 30);
            if (fs <= 3) return QColor(245, 235, 35);
            return QColor(50, 220, 50);
        };
        const unsigned startScuX = visibleImgRect.isEmpty() ? 0 : unsigned(std::max(0, visibleImgRect.left() / 4));
        const unsigned endScuX = visibleImgRect.isEmpty() ? c.edges.widthInScu : std::min<unsigned>(c.edges.widthInScu, (unsigned(visibleImgRect.right()) + 4) / 4);
        const unsigned startScuY = visibleImgRect.isEmpty() ? 0 : unsigned(std::max(0, visibleImgRect.top() / 4));
        const unsigned endScuY = visibleImgRect.isEmpty() ? c.edges.heightInScu : std::min<unsigned>(c.edges.heightInScu, (unsigned(visibleImgRect.bottom()) + 4) / 4);

        for (unsigned sy = startScuY; sy < endScuY; ++sy) {
            for (unsigned sx = startScuX; sx < endScuX; ++sx) {
                if (c.edges.ver(sx, sy) != sqa::EdgeFilterType::None) {
                    const auto edge = mapped(QRect(sx * 4, sy * 4, 1, 4));
                    if (edge.intersects(vp)) {
                        p.setPen(QPen(colorForEdge(true, sx * 4, sy * 4), 2));
                        p.drawLine(QPointF(edge.left(), edge.top()), QPointF(edge.left(), edge.bottom()));
                    }
                }
                if (c.edges.hor(sx, sy) != sqa::EdgeFilterType::None) {
                    const auto edge = mapped(QRect(sx * 4, sy * 4, 4, 1));
                    if (edge.intersects(vp)) {
                        p.setPen(QPen(colorForEdge(false, sx * 4, sy * 4), 2));
                        p.drawLine(QPointF(edge.left(), edge.top()), QPointF(edge.right(), edge.top()));
                    }
                }
            }
        }
    }

    static void drawCenteredPcmLabel(QPainter& p, const QRectF& mr) {
        const auto fm = p.fontMetrics();
        const QString label = QStringLiteral("PCM");
        if (mr.height() >= fm.height() && mr.width() >= fm.horizontalAdvance(label) + 4) {
            p.save();
            p.setPen(Qt::white);
            p.drawText(mr, Qt::AlignCenter, label);
            p.restore();
        }
    }

    static void renderTransformInfo(QPainter& p, const Canvas& c, const QRect& vp, const std::function<QRectF(QRect)>& mapped, const QRect& visibleImgRect = QRect()) {
        p.save();
        QFont transFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        transFont.setPixelSize(10);
        p.setFont(transFont);
        QVector<DecodedBlockView> targetBlocks;
        if (c.transformTreeFilter == Canvas::TransformTreeFilter::C && !c.chromaLeaves.empty()) {
            for (const auto& cl : c.chromaLeaves) {
                DecodedBlockView cb;
                cb.geometry = QRect(int(cl.geometry.x), int(cl.geometry.y), int(cl.geometry.width), int(cl.geometry.height));
                cb.cbfU = cl.codedBlockFlags[0];
                cb.cbfV = cl.codedBlockFlags[1];
                if (cl.chromaPrefix) {
                    cb.chromaModeLabel = prediction_ui::chromaModeLabel(cl.chromaPrefix->mode, cl.chromaPrefix->lumaMode);
                }
                targetBlocks.append(std::move(cb));
            }
        } else {
            targetBlocks = c.blocks;
        }
        for (const auto& b : targetBlocks) {
            if (!visibleImgRect.isEmpty() && !b.geometry.intersects(visibleImgRect)) continue;
            const auto mr = mapped(b.geometry);
            if (!mr.intersects(vp)) continue;

            const bool isPcmBlock = (c.transformTreeFilter == Canvas::TransformTreeFilter::C)
                ? isPcmChromaBlock(b)
                : isPcmLumaBlock(b);
            if (isPcmBlock) {
                drawCenteredPcmLabel(p, mr);
                continue;
            }

            const auto summary = transformRegionSummary(c.transforms, b);
            const auto compactKernel = [](QString text) {
                return text.replace("DCT2", "C2").replace("DCT8", "C8").replace("DST7", "S7").replace("Unavailable", "?");
            };
            const auto countLabel = [](const std::optional<std::size_t>& value) {
                return value ? QString::number(qulonglong(*value)) : QStringLiteral("?");
            };
            const QString nzY = countLabel(summary.nonzero[0]), nzCb = countLabel(summary.nonzero[1]), nzCr = countLabel(summary.nonzero[2]);
            const bool hasSec = (c.transformTreeFilter == Canvas::TransformTreeFilter::C) ?
                (summary.secondary && (summary.nonzero[1].value_or(0) > 0 || summary.nonzero[2].value_or(0) > 0)) :
                summary.secondary;

            // Diagonal hatching for Secondary Transform or transformed blocks
            if (hasSec) {
                p.save();
                p.setClipRect(mr);
                p.setPen(QPen(QColor(180, 180, 50, 70), 1.0));
                for (qreal x = mr.left() - mr.height(); x < mr.right(); x += 8.0) {
                    p.drawLine(QPointF(x, mr.bottom()), QPointF(x + mr.height(), mr.top()));
                }
                p.restore();
            }

            p.setPen(QColor(70, 210, 150));
            const auto fm = p.fontMetrics();

            if (c.transformTreeFilter == Canvas::TransformTreeFilter::C) {
                // 1. Coeffs text at top (Cb/Cr)
                const QString coeffsFull = QString("Coeffs: %1/%2").arg(nzCb, nzCr);
                const QString coeffsShort = QString("%1/%2").arg(nzCb, nzCr);
                if (mr.width() >= fm.horizontalAdvance(coeffsFull) + 8 && mr.height() >= 32) {
                    p.drawText(QRectF(mr.left() + 4, mr.top() + 2, mr.width() - 8, 16), Qt::AlignLeft | Qt::AlignVCenter, coeffsFull);
                } else if (mr.width() >= fm.horizontalAdvance(coeffsShort) + 4 && mr.height() >= 18) {
                    p.drawText(QRectF(mr.left() + 2, mr.top() + 1, mr.width() - 4, 14), Qt::AlignCenter, coeffsShort);
                } else if (mr.width() >= 8 && mr.height() >= 8 && ((summary.nonzero[1] && *summary.nonzero[1] > 0) || (summary.nonzero[2] && *summary.nonzero[2] > 0))) {
                    p.drawText(mr, Qt::AlignCenter, ".");
                }

                // 2. Transform kernel texts (yellow)
                p.setPen(QColor(245, 235, 35));
                if (mr.width() >= 90 && mr.height() >= 55) {
                    p.drawText(QRectF(mr.left() + 6, mr.top() + 20, mr.width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter,
                               QString("H - Cb: %1, Cr: %2").arg(summary.horizontal[1], summary.horizontal[2]));
                    p.drawText(QRectF(mr.left() + 6, mr.top() + 36, mr.width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter,
                               QString("V - Cb: %1, Cr: %2").arg(summary.vertical[1], summary.vertical[2]));
                } else if (mr.width() >= 35 && mr.height() >= 32) {
                    p.drawText(QRectF(mr.left() + 2, mr.top() + 14, mr.width() - 4, 14), Qt::AlignCenter,
                               QString("%1, %2").arg(compactKernel(summary.horizontal[1]), compactKernel(summary.horizontal[2])));
                    p.drawText(QRectF(mr.left() + 2, mr.top() + 26, mr.width() - 4, 14), Qt::AlignCenter,
                               QString("%1, %2").arg(compactKernel(summary.vertical[1]), compactKernel(summary.vertical[2])));
                }

                // 3. Chroma QP at bottom-left
                p.setPen(QColor(230, 230, 230));
                if (mr.width() >= 32 && mr.height() >= 24) {
                    QString qpStr;
                    if (summary.componentQp[1] && summary.componentQp[2]) {
                        if (*summary.componentQp[1] == *summary.componentQp[2]) qpStr = QString::number(*summary.componentQp[1]);
                        else qpStr = QString("%1/%2").arg(*summary.componentQp[1]).arg(*summary.componentQp[2]);
                    } else if (summary.componentQp[1]) {
                        qpStr = QString::number(*summary.componentQp[1]);
                    } else if (summary.componentQp[2]) {
                        qpStr = QString::number(*summary.componentQp[2]);
                    } else {
                        qpStr = QStringLiteral("Unavailable");
                    }
                    p.drawText(QRectF(mr.left() + 4, mr.bottom() - 16, mr.width() - 8, 14), Qt::AlignLeft | Qt::AlignVCenter,
                               QString("QP:%1").arg(qpStr));
                }
            } else if (c.transformTreeFilter == Canvas::TransformTreeFilter::L) {
                // 1. Coeffs text at top (Y only)
                const QString coeffsFull = QString("Coeffs: %1").arg(nzY);
                const QString coeffsShort = nzY;
                if (mr.width() >= fm.horizontalAdvance(coeffsFull) + 8 && mr.height() >= 32) {
                    p.drawText(QRectF(mr.left() + 4, mr.top() + 2, mr.width() - 8, 16), Qt::AlignLeft | Qt::AlignVCenter, coeffsFull);
                } else if (mr.width() >= fm.horizontalAdvance(coeffsShort) + 4 && mr.height() >= 18) {
                    p.drawText(QRectF(mr.left() + 2, mr.top() + 1, mr.width() - 4, 14), Qt::AlignCenter, coeffsShort);
                } else if (mr.width() >= 8 && mr.height() >= 8 && summary.nonzero[0] && *summary.nonzero[0] > 0) {
                    p.drawText(mr, Qt::AlignCenter, ".");
                }

                // 2. Transform kernel texts (yellow, Y only)
                p.setPen(QColor(245, 235, 35));
                if (mr.width() >= 70 && mr.height() >= 55) {
                    p.drawText(QRectF(mr.left() + 6, mr.top() + 20, mr.width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter,
                               QString("H - Y: %1").arg(summary.horizontal[0]));
                    p.drawText(QRectF(mr.left() + 6, mr.top() + 36, mr.width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter,
                               QString("V - Y: %1").arg(summary.vertical[0]));
                } else if (mr.width() >= 25 && mr.height() >= 32) {
                    p.drawText(QRectF(mr.left() + 2, mr.top() + 14, mr.width() - 4, 14), Qt::AlignCenter,
                               compactKernel(summary.horizontal[0]));
                    p.drawText(QRectF(mr.left() + 2, mr.top() + 26, mr.width() - 4, 14), Qt::AlignCenter,
                               compactKernel(summary.vertical[0]));
                }

                // 3. Actual captured QP at bottom-left
                p.setPen(QColor(230, 230, 230));
                if (mr.width() >= 32 && mr.height() >= 24) {
                    p.drawText(QRectF(mr.left() + 4, mr.bottom() - 16, mr.width() - 8, 14), Qt::AlignLeft | Qt::AlignVCenter,
                               QString("QP:%1").arg(summary.qp ? QString::number(*summary.qp) : QStringLiteral("Unavailable")));
                }

                // 4. Sub-block ISP/DT indicator (bright green)
                if (b.predictionBlocks.size() > 1 && mr.width() >= 24 && mr.height() >= 16) {
                    p.setPen(QColor(50, 220, 50));
                    p.drawText(QRectF(mr.right() - 28, mr.top() + 2, 26, 14), Qt::AlignRight | Qt::AlignVCenter, "DT");
                }
            } else {
                // LC Mode: Full YUV
                // 1. Coeffs text at top (cyan / light green)
                if (mr.width() >= fm.horizontalAdvance("Coeffs: 0/0/0") + 8 && mr.height() >= 32) {
                    p.drawText(QRectF(mr.left() + 4, mr.top() + 2, mr.width() - 8, 16), Qt::AlignLeft | Qt::AlignVCenter,
                               QString("Coeffs: %1/%2/%3").arg(nzY, nzCb, nzCr));
                } else if (mr.width() >= fm.horizontalAdvance("0/0/0") + 4 && mr.height() >= 18) {
                    p.drawText(QRectF(mr.left() + 2, mr.top() + 1, mr.width() - 4, 14), Qt::AlignCenter,
                               QString("%1/%2/%3").arg(nzY, nzCb, nzCr));
                } else if (mr.width() >= 8 && mr.height() >= 8 && (std::any_of(summary.nonzero.begin(), summary.nonzero.end(), [](const auto& count) { return count && *count > 0; }))) {
                    p.drawText(mr, Qt::AlignCenter, ".");
                }

                // 2. Transform kernel texts (yellow)
                p.setPen(QColor(245, 235, 35));
                if (mr.width() >= 115 && mr.height() >= 55) {
                    p.drawText(QRectF(mr.left() + 6, mr.top() + 20, mr.width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter,
                               QString("H - Y: %1, Cb: %2, Cr: %3").arg(summary.horizontal[0], summary.horizontal[1], summary.horizontal[2]));
                    p.drawText(QRectF(mr.left() + 6, mr.top() + 36, mr.width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter,
                               QString("V - Y: %1, Cb: %2, Cr: %3").arg(summary.vertical[0], summary.vertical[1], summary.vertical[2]));
                } else if (mr.width() >= 45 && mr.height() >= 32) {
                    p.drawText(QRectF(mr.left() + 2, mr.top() + 14, mr.width() - 4, 14), Qt::AlignCenter,
                               QString("%1, %2, %3").arg(compactKernel(summary.horizontal[0]), compactKernel(summary.horizontal[1]), compactKernel(summary.horizontal[2])));
                    p.drawText(QRectF(mr.left() + 2, mr.top() + 26, mr.width() - 4, 14), Qt::AlignCenter,
                               QString("%1, %2, %3").arg(compactKernel(summary.vertical[0]), compactKernel(summary.vertical[1]), compactKernel(summary.vertical[2])));
                }

                // 3. Actual captured QP at bottom-left
                p.setPen(QColor(230, 230, 230));
                if (mr.width() >= 32 && mr.height() >= 24) {
                    p.drawText(QRectF(mr.left() + 4, mr.bottom() - 16, mr.width() - 8, 14), Qt::AlignLeft | Qt::AlignVCenter,
                               QString("QP:%1").arg(summary.qp ? QString::number(*summary.qp) : QStringLiteral("Unavailable")));
                }

                // 4. Sub-block ISP/DT indicator (bright green)
                if (b.predictionBlocks.size() > 1 && mr.width() >= 24 && mr.height() >= 16) {
                    p.setPen(QColor(50, 220, 50));
                    p.drawText(QRectF(mr.right() - 28, mr.top() + 2, 26, 14), Qt::AlignRight | Qt::AlignVCenter, "DT");
                }
            }
        }
        p.restore();
    }

    static void renderReconstructionInfo(QPainter& p, const Canvas& c, const QRect& vp, const std::function<QRectF(QRect)>& mapped, const QRect& visibleImgRect = QRect()) {
        p.setPen(QColor(220, 215, 45));
        QFont recFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        recFont.setPixelSize(11);
        p.setFont(recFont);
        for (const auto& b : c.blocks) {
            if (!visibleImgRect.isEmpty() && !b.geometry.intersects(visibleImgRect)) continue;
            const auto mr = mapped(b.geometry);
            if (!mr.intersects(vp)) continue;
            const unsigned component = c.selectedComponent == "Y" ? 0 : c.selectedComponent == "Cb" ? 1 : c.selectedComponent == "Cr" ? 2 : 3;
            const bool isPcmBlock = (component == 1 || component == 2) ? isPcmChromaBlock(b) : isPcmLumaBlock(b);
            if (isPcmBlock) {
                drawCenteredPcmLabel(p, mr);
                continue;
            }
            const auto cbf = reconstructionCbf(b, component);
            if (!cbf || *cbf) {
                const auto fm = p.fontMetrics();
                const QString label = cbf ? QStringLiteral("Non-zero CBF") : QStringLiteral("CBF unavailable");
                const QString compact = cbf ? QStringLiteral("NZ") : QStringLiteral("CBF ?");
                if (mr.height() >= fm.height()) {
                    if (mr.width() >= fm.horizontalAdvance(label) + 4) {
                        p.drawText(mr, Qt::AlignCenter, label);
                    } else if (mr.width() >= fm.horizontalAdvance(compact) + 2) {
                        p.drawText(mr, Qt::AlignCenter, compact);
                    }
                }
            }
        }
    }

    static void renderSaoFilterInfo(QPainter& p, const Canvas& c, const QRect& vp, const std::function<QRectF(QRect)>& mapped,
                                    const QImage* image, const QRect& target) {
        p.setPen(QColor(220, 215, 45));
        QFont saoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        saoFont.setPixelSize(11);
        p.setFont(saoFont);
        const int cols = (image->width() + c.ctuSize - 1) / c.ctuSize;
        const int rows = (image->height() + c.ctuSize - 1) / c.ctuSize;
        for (int cy = 0; cy < rows; ++cy) {
            for (int cx = 0; cx < cols; ++cx) {
                QRect ctuRect(cx * c.ctuSize, cy * c.ctuSize, c.ctuSize, c.ctuSize);
                QRectF mr = mapped(ctuRect);
                if (!mr.intersects(vp)) continue;

                // CTU Col and Row index labels on boundary
                p.save();
                p.setPen(QColor(200, 200, 200));
                if (cy == 0) {
                    p.drawText(QRectF(mr.left(), target.top() - 20, mr.width(), 16), Qt::AlignCenter, QString::number(cx));
                }
                if (cx == 0) {
                    p.drawText(QRectF(target.left() - 28, mr.top(), 24, mr.height()), Qt::AlignRight | Qt::AlignVCenter, QString::number(cy));
                }
                p.restore();

                // Selected CTU purple rounded rectangle
                if (c.selectedBlock && c.selectedBlock->contains(ctuRect.center())) {
                    p.save();
                    p.setPen(QPen(QColor(225, 30, 225), 2.0));
                    p.drawRoundedRect(mr.adjusted(2, 2, -2, -2), 6.0, 6.0);
                    p.restore();
                }

                // Render the decoded SAO syntax for this CTU; never use example values.
                const auto saoIndex = std::size_t(cy) * std::size_t(c.filterStages ? c.filterStages->lcuColumns : 0) + std::size_t(cx);
                QStringList lines;
                bool mergedLeft = false, mergedUp = false;
                if (c.filterStages && saoIndex < c.filterStages->saoParameters.size()) {
                    const auto& params = c.filterStages->saoParameters[saoIndex];
                    mergedLeft = params.mergedLeft;
                    mergedUp = params.mergedUp;
                    static const char* names[3] = {"Y", "Cb", "Cr"};
                    static const char* eoNames[4] = {"EO-0", "EO-90", "EO-135", "EO-45"};
                    for (unsigned comp = 0; comp < 3; ++comp) {
                        const auto& value = params.component[comp];
                        if (!value.enabled) { lines << QString("%1: OFF").arg(names[comp]); continue; }
                        if (value.type == 4) {
                            QStringList bands;
                            for (unsigned band = 0; band < 32; ++band) if (value.offsets[band]) bands << QString("%1:%2").arg(band).arg(value.offsets[band]);
                            lines << QString("%1: BO %2").arg(names[comp], bands.isEmpty() ? QString("(zero offsets)") : bands.join(' '));
                        } else if (value.type < 4) {
                            QStringList offsets;
                            for (int category = -2; category <= 2; ++category) {
                                offsets << QString("%1:%2").arg(category > 0 ? QString("+%1").arg(category) : QString::number(category)).arg(value.offsets[unsigned(category + 2)]);
                            }
                            lines << QString("%1: %2 %3").arg(names[comp], eoNames[value.type], offsets.join(' '));
                        } else lines << QString("%1: Invalid SAO type %2").arg(names[comp]).arg(value.type);
                    }
                } else lines << "SAO parameters unavailable";
                p.save();
                p.setPen(QColor(220, 215, 45));
                QStringList annotations = lines;
                if (mergedLeft) annotations << "<- Merge Left";
                if (mergedUp) annotations << "^ Merge Up";
                const QRectF textR = mr.adjusted(5, 5, -5, -5);
                p.drawText(textR, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, annotations.join('\n'));
                p.restore();
            }
        }
    }

    static void renderPredictionInfo(QPainter& p, const Canvas& c, const QRect& vp, const std::function<QRectF(QRect)>& mapped,
                                     const QImage* image, const QRect& target, double sx, double sy, const QRect& visibleImgRect = QRect()) {
        if (c.showInfo && c.mode == "Prediction") {
            for (const auto& b : c.blocks) {
                if (!visibleImgRect.isEmpty() && !b.geometry.intersects(visibleImgRect)) continue;
                if (!mapped(b.geometry).intersects(vp)) continue;
                if (c.layer("Block Info") && b.predictionMode.startsWith("SAWP:")) {
                    const auto r = mapped(b.geometry);
                    if (r.width() >= 18 && r.height() >= p.fontMetrics().height() + 2) {
                        const QString compact = b.predictionMode;
                        const auto parts = compact.mid(6).split(" + ");
                        QStringList choices{compact};
                        if (parts.size() == 2) choices.append(QString("SAWP %1/%2").arg(parts[0].section(':', 0, 0), parts[1].section(':', 0, 0)));
                        choices.append("SAWP");
                        const auto text = prediction_ui::fitting(p.fontMetrics(), r.width() - 4, choices);
                        if (!text.isEmpty()) {
                            p.save();
                            p.setClipRect(r.adjusted(1, 1, -1, -1), Qt::IntersectClip);
                            p.setPen(prediction_ui::intra);
                            p.drawText(r.adjusted(2, 2, -2, -2), Qt::AlignTop | Qt::AlignHCenter, text);
                            p.restore();
                        }
                    }
                }
                for (const auto& pb : b.predictionBlocks) {
                    const auto r = mapped(QRect(pb.x, pb.y, pb.width, pb.height));
                    if (c.layer("Block Info") && pb.resolvedMode) prediction_ui::intraLabel(p, r, *pb.resolvedMode, c.hexNumbers);
                }
            }
            if (c.layer("Block Info")) for (const auto& b : c.blocks) {
                if (!visibleImgRect.isEmpty() && !b.geometry.intersects(visibleImgRect)) continue;
                if (!b.chromaModeLabel.isEmpty()) {
                    const QRectF r = mapped(b.geometry);
                    if (r.intersects(vp) && r.height() >= p.fontMetrics().height() + 2) {
                        QString full = b.chromaModeLabel;
                        if (c.hexNumbers) {
                            const auto match = QRegularExpression("^([0-9]+)(.*)$").match(full);
                            if (match.hasMatch()) full = c.number(match.captured(1).toInt()) + match.captured(2);
                        }
                        QString text = prediction_ui::fitting(p.fontMetrics(), r.width() - 4, {"Chroma " + full, full});
                        if (text.isEmpty()) {
                            QRegularExpression re("([0-9A-Fa-f]+)\\s*(\\(DM\\)|\\(PCM\\))?");
                            auto m = re.match(full);
                            if (m.hasMatch()) {
                                QString compact = m.captured(1) + (m.captured(2).isEmpty() ? "" : " " + m.captured(2));
                                text = prediction_ui::fitting(p.fontMetrics(), r.width() - 4, {compact, m.captured(1)});
                            }
                        }
                        if (!text.isEmpty()) {
                            p.save();
                            p.setClipRect(r.adjusted(1, 1, -1, -1), Qt::IntersectClip);
                            p.setPen(prediction_ui::chroma);
                            p.drawText(r.adjusted(2, 2, -2, -2), Qt::AlignBottom | Qt::AlignRight, text);
                            p.restore();
                        }
                    }
                }
            }
        }
        if (c.showInfo && (c.mode == "Prediction" || c.mode == "Ref" || c.mode == "Simple Motion")) {
            p.setPen(QPen(QColor(70, 130, 255), 1));
            if ((c.mode == "Prediction" || c.mode == "Ref") && c.layer("Block Info")) for (const auto& inter : c.interLeaves) {
                const auto& g = inter.geometry;
                const QRect interGeom(g.x, g.y, g.width, g.height);
                if (!visibleImgRect.isEmpty() && !interGeom.intersects(visibleImgRect)) continue;
                const auto region = mapped(interGeom);
                if (!region.intersects(vp)) continue;
                const auto block = std::find_if(c.blocks.begin(), c.blocks.end(), [&](const auto& candidate) {
                    return candidate.geometry == interGeom;
                });
                const auto label = block != c.blocks.end() && !block->predictionMode.isEmpty()
                    ? block->predictionMode
                    : QString::fromLatin1(sqa::predictionName(inter.predictionClass));
                QStringList labelChoices{label};
                const auto className = QString::fromLatin1(sqa::predictionName(inter.predictionClass));
                if (label.startsWith(className + " ")) {
                    const auto detail = label.mid(className.size() + 1);
                    if (detail.startsWith("Affine 6-parameter")) labelChoices.append(className + " Affine6");
                    else if (detail.startsWith("Affine 4-parameter")) labelChoices.append(className + " Affine4");
                    else if (detail.startsWith("Affine")) labelChoices.append(className + " Affine");
                    else if (detail.startsWith("SBTMVP")) labelChoices.append(className + " SBTMVP");
                    else if (detail.startsWith("ETMVP")) labelChoices.append(className + " ETMVP");
                    else if (detail.startsWith("MVAP")) labelChoices.append(className + " MVAP");
                    else if (detail.startsWith("AWP")) labelChoices.append(className + " AWP");
                    else if (detail.startsWith("UMVE")) labelChoices.append(className + " UMVE");
                    labelChoices.append(className);
                }
                p.save();
                p.setClipRect(region.adjusted(1, 1, -1, -1), Qt::IntersectClip);
                p.setPen(prediction_ui::inter);
                p.drawText(region.adjusted(2, 2, -2, -2), Qt::AlignTop | Qt::AlignHCenter, prediction_ui::fitting(p.fontMetrics(), region.width() - 4, labelChoices));
                p.restore();
            }
            if (c.mode == "Simple Motion" && c.layer("Block Split Grid")) for (const auto& block : c.blocks) {
                if (!visibleImgRect.isEmpty() && !block.geometry.intersects(visibleImgRect)) continue;
                if (!mapped(block.geometry).intersects(vp)) continue;
                for (const auto& pb : block.predictionBlocks) p.drawRect(QRectF(target.x() + pb.x * sx, target.y() + pb.y * sy, pb.width * sx, pb.height * sy));
            }
            for (const auto& mv : c.motionVectors) {
                if (!visibleImgRect.isEmpty() && !mv.predictionBlock.intersects(visibleImgRect)) continue;
                const auto region = mapped(mv.predictionBlock);
                if (!region.intersects(vp)) continue;
                const auto center = QRectF(mv.predictionBlock).center();
                const QPointF from(target.x() + center.x() * sx, target.y() + center.y() * sy), to = from + QPointF(mv.displacement.x() * sx, mv.displacement.y() * sy);
                const bool isMvSelected = motionRegionSelected(c.selectedBlock, c.selectedPixel, mv.predictionBlock);
                const QColor mvColor = isMvSelected ? (mv.list ? QColor(225, 60, 255) : QColor(245, 235, 35)) : (mv.list ? QColor(180, 50, 220) : prediction_ui::l0);
                const qreal penWidth = isMvSelected ? 2.0 : 1.0;
                p.setPen(QPen(mvColor, penWidth, mv.referenceIndex ? Qt::DashLine : Qt::SolidLine));
                const bool isZeroMv = (mv.rawMvX == 0 && mv.rawMvY == 0 && (mv.displacement.isNull() || (mv.displacement.x() == 0 && mv.displacement.y() == 0)));
                if (c.layer("MV") && !isZeroMv) {
                    p.drawLine(from, to);
                    const auto delta = to - from;
                    const auto length = std::hypot(delta.x(), delta.y());
                    if (length > 1 && c.mode != "Simple Motion") {
                        const auto direction = delta / length;
                        const QPointF side(-direction.y(), direction.x());
                        p.drawLine(to, to - direction * 6 + side * 3);
                        p.drawLine(to, to - direction * 6 - side * 3);
                    }
                }
                if ((c.mode == "Prediction" || c.mode == "Ref") && (c.layer("Block Info") || c.layer("MV")) && region.height() >= 10 && region.width() >= 12) {
                    p.save();
                    p.setClipRect(region.adjusted(1, 1, -1, -1), Qt::IntersectClip);
                    p.setPen(mvColor);
                    const auto fullVal = QString("%1, %2=>%3").arg(mv.rawMvX).arg(mv.rawMvY).arg(c.number(mv.referenceIndex));
                    const auto midVal = QString("%1, %2").arg(mv.rawMvX).arg(mv.rawMvY);
                    const auto compactVal = QString::number(mv.rawMvX);
                    const auto text = prediction_ui::fitting(p.fontMetrics(), int(region.width()) - 4, {fullVal, midVal, compactVal});
                    if (!text.isEmpty()) {
                        const auto align = (region.height() > 32) ? (Qt::AlignVCenter | Qt::AlignHCenter) : (Qt::AlignBottom | Qt::AlignHCenter);
                        p.drawText(region.adjusted(2, 2, -2, -2 - mv.list * p.fontMetrics().height()), align, text);
                    }
                    if (c.layer("Block Info") && c.interLeaves.empty()) {
                        p.setPen(prediction_ui::inter);
                        p.drawText(region.adjusted(2, 2, -2, -2), Qt::AlignTop | Qt::AlignHCenter, prediction_ui::fitting(p.fontMetrics(), region.width() - 4, {mv.predictionMode}));
                    }
                    p.restore();
                }
            }
        }
    }

    static void renderSelectionAndHover(QPainter& p, const Canvas& c, const QRect& /*vp*/, const std::function<QRectF(QRect)>& mapped) {
        if (c.hoveredBlock && (!c.selectedBlock || *c.hoveredBlock != *c.selectedBlock)) {
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(QColor(210, 80, 210, 160), 1.5));
            const auto hr = mapped(*c.hoveredBlock).adjusted(-6.5, -6.5, 6.5, 6.5);
            p.drawRoundedRect(hr, 3.5, 3.5);
            p.restore();
        }
        if (c.selectedBlock) {
            const auto r = *c.selectedBlock;
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            if ((c.mode == "Prediction" || c.mode == "Ref") && c.selectedPixel) {
                const auto cu = std::find_if(c.blocks.begin(), c.blocks.end(), [&](const auto& b) { return b.geometry.contains(*c.selectedPixel); });
                if (cu != c.blocks.end()) {
                    QRect targetLeaf = c.predictionRegion(*cu);
                    if (targetLeaf != r) {
                        p.setPen(QPen(QColor(245, 235, 35), 2.0)); // Yellow for selected child/PU block
                        const auto yr = mapped(targetLeaf).adjusted(-8.5, -8.5, 8.5, 8.5);
                        p.drawRoundedRect(yr, 7.0, 7.0);
                    }
                }
            }
            if (c.mode == "Transform" && c.selectedPixel) {
                const auto tb = std::find_if(c.transforms.begin(), c.transforms.end(), [&](const auto& t) {
                    if (c.transformTreeFilter == Canvas::TransformTreeFilter::C) {
                        return t.component > 0 && QRect(t.geometry.x() * 2, t.geometry.y() * 2, t.geometry.width() * 2, t.geometry.height() * 2).contains(*c.selectedPixel);
                    }
                    return t.component == 0 && t.geometry.contains(*c.selectedPixel);
                });
                if (tb != c.transforms.end()) {
                    const int scale = tb->component ? 2 : 1;
                    const QRect tuGeom(tb->geometry.x() * scale, tb->geometry.y() * scale, tb->geometry.width() * scale, tb->geometry.height() * scale);
                    if (tuGeom != r) {
                        p.setPen(QPen(QColor(0, 210, 230), 2.0)); // Sky blue for selected TU
                        const auto tyr = mapped(tuGeom).adjusted(-8.5, -8.5, 8.5, 8.5);
                        p.drawRoundedRect(tyr, 7.0, 7.0);
                    }
                }
            }
            p.setPen(QPen(QColor(225, 30, 225), 2.0)); // Purple outer bounding box for selected CU / parent
            const auto sr = mapped(r).adjusted(-11.0, -11.0, 11.0, 11.0);
            p.drawRoundedRect(sr, 9.0, 9.0);
            p.restore();
        }
    }
};

} // namespace sqa
