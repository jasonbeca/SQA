#pragma once

#include <QtWidgets>
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

#include "core/dpb.h"
#include "core/inter_prediction.h"
#include "core/lcu_types.h"
#include "detail_scene.h"
#include "prediction_ui.h"

namespace sqa {

struct ReferenceBlockPatch {
    unsigned component{0}; // 0=Y, 1=Cb, 2=Cr
    unsigned list{0};      // 0=Forward (L0), 1=Backward (L1)
    unsigned referenceIndex{0};
    std::optional<unsigned> awpCandidate;
    std::optional<unsigned> awpWeight; // Out of 8
    bool available{false};
    QString unavailableReason;
    unsigned referenceFrameIndex{0};
    unsigned referenceDoi{0};
    bool referenceLibrary{false};
    std::optional<unsigned> referenceLibraryIndex;
    unsigned bitDepth{8};
    MotionVector motion{};
    bool affine{false};
    std::optional<unsigned> resamplingScale;
    unsigned dx{0}, dy{0};
    unsigned phases{4};
    QRect coreRect;      // Core WxH region in reference component coordinates
    QRect fetchRect;     // Full fetched window (core + interpolation padding) in reference component coords
    QRect localCoreRect; // Core WxH region in local fetch matrix coordinates (padLeft, padTop, coreW, coreH)
    int padLeft{0}, padRight{0}, padTop{0}, padBottom{0};
    int clampedCount{0};
    int planeWidth{0}, planeHeight{0};
    QVector<std::optional<qint32>> values;
    QVector<bool> clamped;
    QVector<bool> inCore;
};

inline QString referenceDirectionLabel(unsigned list, std::optional<unsigned> awpCandidate = std::nullopt) {
    const QString dir = (list == 0) ? QStringLiteral("Forward (L0)") : QStringLiteral("Backward (L1)");
    if (awpCandidate) {
        return QStringLiteral("AWP Cand %1 · %2").arg(*awpCandidate).arg(dir);
    }
    return dir;
}

inline QColor referenceDirectionColor(unsigned list) {
    return (list == 0) ? QColor(245, 140, 30) : QColor(60, 150, 230);
}

inline QString referenceFrameDescriptor(const ReferenceBlockPatch& patch) {
    QString desc = QStringLiteral("Frame %1 (DOI=%2)").arg(patch.referenceFrameIndex).arg(patch.referenceDoi);
    if (patch.referenceLibrary) {
        if (patch.referenceLibraryIndex) {
            desc += QStringLiteral(" [LIB #%1]").arg(*patch.referenceLibraryIndex);
        } else {
            desc += QStringLiteral(" [LIB]");
        }
    }
    return desc;
}

// Extract the raw integer reference block window (plus SVAC3 MC interpolation
// border when fractional phase is non-zero) for one component and one list
// (Forward L0 or Backward L1) from the recorded InterPredictionRegion pool.
// Returns std::nullopt if no region for `list` covers `localRegion`.
inline std::optional<ReferenceBlockPatch> extractReferenceBlockPatch(
    const InterPredictedBlock& block,
    unsigned component,
    const QRect& localRegion,
    const std::vector<InterPredictionRegion>& regionPool,
    unsigned list,
    const std::array<std::vector<std::shared_ptr<const DecodedReferenceFrame>>, 2>& predictionReferences,
    std::optional<unsigned> awpCandidate = std::nullopt,
    std::optional<unsigned> awpWeight = std::nullopt)
{
    if (component >= 3 || list > 1 || !localRegion.isValid() || localRegion.width() <= 0 || localRegion.height() <= 0) {
        return std::nullopt;
    }

    auto findCovering = [&](unsigned lx, unsigned ly) -> const InterPredictionRegion* {
        for (const auto& r : regionPool) {
            if (r.list != list) continue;
            if (lx >= r.x && ly >= r.y && (lx - r.x) < r.width && (ly - r.y) < r.height) {
                return &r;
            }
        }
        return nullptr;
    };

    const InterPredictionRegion* firstRegion = nullptr;
    int minCoreX = std::numeric_limits<int>::max();
    int maxCoreX = std::numeric_limits<int>::min();
    int minCoreY = std::numeric_limits<int>::max();
    int maxCoreY = std::numeric_limits<int>::min();
    bool anyDx = false;
    bool anyDy = false;
    unsigned anchorDx = 0;
    unsigned anchorDy = 0;

    for (int ly = localRegion.top(); ly <= localRegion.bottom(); ++ly) {
        for (int lx = localRegion.left(); lx <= localRegion.right(); ++lx) {
            if (lx < 0 || ly < 0) continue;
            const auto* reg = findCovering(unsigned(lx), unsigned(ly));
            if (!reg) continue;
            const auto pos = interSampleSourcePosition(*reg, component, unsigned(lx), unsigned(ly));
            if (!firstRegion) {
                firstRegion = reg;
                anchorDx = pos.dx;
                anchorDy = pos.dy;
            }
            minCoreX = std::min(minCoreX, pos.x);
            maxCoreX = std::max(maxCoreX, pos.x);
            minCoreY = std::min(minCoreY, pos.y);
            maxCoreY = std::max(maxCoreY, pos.y);
            anyDx = anyDx || (pos.dx != 0);
            anyDy = anyDy || (pos.dy != 0);
        }
    }

    if (!firstRegion || minCoreX > maxCoreX || minCoreY > maxCoreY) {
        return std::nullopt;
    }

    ReferenceBlockPatch patch;
    patch.component = component;
    patch.list = list;
    patch.referenceIndex = firstRegion->referenceIndex;
    patch.awpCandidate = awpCandidate;
    patch.awpWeight = awpWeight;
    patch.motion = firstRegion->motion;
    patch.affine = firstRegion->affine;
    patch.resamplingScale = firstRegion->resamplingScale;
    patch.dx = anchorDx;
    patch.dy = anchorDy;
    patch.phases = (firstRegion->affine || firstRegion->resamplingScale)
        ? (component == 0 ? 16u : 32u)
        : (component == 0 ? 4u : 8u);

    // SVAC3 MC interpolation tap spans:
    // Luma 8-tap (origin=3): [-3, +4] -> left/top=3, right/bottom=4
    // Chroma 4-tap (origin=1): [-1, +2] -> left/top=1, right/bottom=2
    const int tapLeftTop = (component == 0) ? 3 : 1;
    const int tapRightBottom = (component == 0) ? 4 : 2;
    patch.padLeft = anyDx ? tapLeftTop : 0;
    patch.padRight = anyDx ? tapRightBottom : 0;
    patch.padTop = anyDy ? tapLeftTop : 0;
    patch.padBottom = anyDy ? tapRightBottom : 0;

    patch.coreRect = QRect(minCoreX, minCoreY, maxCoreX - minCoreX + 1, maxCoreY - minCoreY + 1);
    patch.fetchRect = QRect(
        minCoreX - patch.padLeft,
        minCoreY - patch.padTop,
        patch.coreRect.width() + patch.padLeft + patch.padRight,
        patch.coreRect.height() + patch.padTop + patch.padBottom
    );
    patch.localCoreRect = QRect(patch.padLeft, patch.padTop, patch.coreRect.width(), patch.coreRect.height());

    if (list >= predictionReferences.size() ||
        patch.referenceIndex >= predictionReferences[list].size() ||
        !predictionReferences[list][patch.referenceIndex]) {
        patch.available = false;
        patch.unavailableReason = QStringLiteral("Filtered reference L%1[%2] is unavailable")
            .arg(list).arg(patch.referenceIndex);
        return patch;
    }

    const auto& refFrame = *predictionReferences[list][patch.referenceIndex];
    const SamplePlane& plane = (component == 0) ? refFrame.y : (component == 1) ? refFrame.u : refFrame.v;
    if (!plane.complete() || plane.width() == 0 || plane.height() == 0) {
        patch.available = false;
        patch.unavailableReason = QStringLiteral("Filtered reference Frame %1 component plane is incomplete")
            .arg(refFrame.frameIndex);
        return patch;
    }

    patch.referenceFrameIndex = refFrame.frameIndex;
    patch.referenceDoi = refFrame.doi;
    patch.referenceLibrary = refFrame.library;
    patch.referenceLibraryIndex = refFrame.libraryIndex;
    patch.bitDepth = plane.bitDepth();
    patch.planeWidth = int(plane.width());
    patch.planeHeight = int(plane.height());

    const int fetchW = patch.fetchRect.width();
    const int fetchH = patch.fetchRect.height();
    patch.values.reserve(fetchW * fetchH);
    patch.clamped.reserve(fetchW * fetchH);
    patch.inCore.reserve(fetchW * fetchH);

    for (int y = 0; y < fetchH; ++y) {
        const int ry = patch.fetchRect.y() + y;
        const int cy = std::clamp(ry, 0, patch.planeHeight - 1);
        for (int x = 0; x < fetchW; ++x) {
            const int rx = patch.fetchRect.x() + x;
            const int cx = std::clamp(rx, 0, patch.planeWidth - 1);
            const bool isClamped = (rx < 0 || ry < 0 || rx >= patch.planeWidth || ry >= patch.planeHeight);
            if (isClamped) ++patch.clampedCount;
            const auto sample = plane.interSample(unsigned(cx), unsigned(cy), block.privacyReadLevel);
            patch.values.append(sample ? std::optional<qint32>(qint32(*sample)) : std::nullopt);
            patch.clamped.append(isClamped);
            patch.inCore.append(patch.localCoreRect.contains(x, y));
        }
    }

    patch.available = true;
    return patch;
}

struct ReferenceDirectionRow {
    QString title;
    unsigned list{0};
    std::optional<unsigned> awpCandidate;
    std::array<std::optional<ReferenceBlockPatch>, 3> components;
};

struct ReferenceComponentSource {
    const InterPredictedBlock* block{nullptr};
    QRect localRegion;
    bool separateChromaIntra{false};
};

// Build ordered reference rows (Forward L0, Backward L1, or AWP Cand 0 / Cand 1)
// across Y/Cb/Cr for a selected Inter CU or subblock.
inline std::vector<ReferenceDirectionRow> collectReferenceDirectionRows(
    const std::array<ReferenceComponentSource, 3>& sources,
    const std::array<std::vector<std::shared_ptr<const DecodedReferenceFrame>>, 2>& predictionReferences,
    const std::optional<std::array<unsigned, 2>>& awpWeights = std::nullopt)
{
    std::vector<ReferenceDirectionRow> rows;
    const bool isAwp = sources[0].block && sources[0].block->awp.has_value();

    if (isAwp) {
        for (unsigned cand = 0; cand < 2; ++cand) {
            const auto weight = awpWeights ? std::optional<unsigned>((*awpWeights)[cand]) : std::nullopt;
            for (unsigned list = 0; list < 2; ++list) {
                ReferenceDirectionRow row;
                row.list = list;
                row.awpCandidate = cand;
                row.title = referenceDirectionLabel(list, cand);
                bool anyComponent = false;
                for (unsigned c = 0; c < 3; ++c) {
                    const auto& src = sources[c];
                    if (!src.block || !src.block->awp) continue;
                    const auto& pool = src.block->awp->candidateRegions[cand][c];
                    auto patch = extractReferenceBlockPatch(
                        *src.block, c, src.localRegion, pool, list, predictionReferences, cand, weight);
                    if (patch) {
                        anyComponent = true;
                        row.components[c] = std::move(patch);
                    }
                }
                if (anyComponent) {
                    rows.push_back(std::move(row));
                }
            }
        }
        return rows;
    }

    for (unsigned list = 0; list < 2; ++list) {
        ReferenceDirectionRow row;
        row.list = list;
        row.title = referenceDirectionLabel(list);
        bool anyComponent = false;
        for (unsigned c = 0; c < 3; ++c) {
            const auto& src = sources[c];
            if (!src.block) continue;
            auto patch = extractReferenceBlockPatch(
                *src.block, c, src.localRegion, src.block->regions[c], list, predictionReferences);
            if (patch) {
                anyComponent = true;
                row.components[c] = std::move(patch);
            }
        }
        if (anyComponent) {
            rows.push_back(std::move(row));
        }
    }
    return rows;
}

inline DetailMatrix makeReferenceDetailMatrix(const ReferenceBlockPatch& patch, const QPointF& position) {
    static const char* const compNames[3] = {"Y", "Cb", "Cr"};
    const QString compName = compNames[std::min(patch.component, 2u)];
    const QString dirLabel = referenceDirectionLabel(patch.list, patch.awpCandidate);
    const bool hasPadding = (patch.padLeft > 0 || patch.padRight > 0 || patch.padTop > 0 || patch.padBottom > 0);

    DetailMatrix m;
    m.block = patch.fetchRect;
    m.position = position;
    m.color = referenceDirectionColor(patch.list);
    m.fillMode = DetailMatrix::FillMode::Reference;
    m.gridColor = QColor(93, 93, 157);
    m.sampleComponent = int(patch.component);
    m.maxSampleValue = (1 << std::clamp(int(patch.bitDepth), 8, 12)) - 1;
    m.coreRect = patch.localCoreRect;
    m.coreBorderColor = QColor(245, 235, 35);
    m.paddingTextColor = QColor(150, 155, 165);
    m.clampedCells = patch.clamped;

    if (!patch.available) {
        m.label = QStringLiteral("%1 [L%2] · refIdx=%3 (Unavailable)")
            .arg(compName).arg(patch.list).arg(patch.referenceIndex);
        m.note = patch.unavailableReason;
        m.noteWidth = qMax(double(patch.fetchRect.width()) * DetailScene::cell, 380.0);
        return m;
    }

    m.values = patch.values;
    const QString frameText = referenceFrameDescriptor(patch);
    if (hasPadding) {
        m.label = QStringLiteral("%1 [L%2] · Frame %3 · Fetch (%4, %5) %6x%7")
            .arg(compName).arg(patch.list).arg(patch.referenceFrameIndex)
            .arg(patch.fetchRect.x()).arg(patch.fetchRect.y())
            .arg(patch.fetchRect.width()).arg(patch.fetchRect.height());
    } else {
        m.label = QStringLiteral("%1 [L%2] · Frame %3 · Ref (%4, %5) %6x%7")
            .arg(compName).arg(patch.list).arg(patch.referenceFrameIndex)
            .arg(patch.coreRect.x()).arg(patch.coreRect.y())
            .arg(patch.coreRect.width()).arg(patch.coreRect.height());
    }

    QString note;
    note += QStringLiteral("%1 | refIdx=%2 -> %3\n")
        .arg(dirLabel).arg(patch.referenceIndex).arg(frameText);
    note += QStringLiteral("MV = (%1, %2) [%3] | Phase = (%4/%6, %5/%6)\n")
        .arg(patch.motion.x).arg(patch.motion.y)
        .arg(patch.affine ? QStringLiteral("1/16-pel") : QStringLiteral("1/4-pel"))
        .arg(patch.dx).arg(patch.dy).arg(patch.phases);
    note += QStringLiteral("Core ref = (%1, %2) %3x%4")
        .arg(patch.coreRect.x()).arg(patch.coreRect.y())
        .arg(patch.coreRect.width()).arg(patch.coreRect.height());
    if (hasPadding) {
        note += QStringLiteral("\nMC %1-tap pad: L=%2, R=%3, T=%4, B=%5 -> Fetch = (%6, %7) %8x%9")
            .arg(patch.component == 0 ? 8 : 4)
            .arg(patch.padLeft).arg(patch.padRight).arg(patch.padTop).arg(patch.padBottom)
            .arg(patch.fetchRect.x()).arg(patch.fetchRect.y())
            .arg(patch.fetchRect.width()).arg(patch.fetchRect.height());
    } else {
        note += QStringLiteral(" (integer MV, no interpolation padding)");
    }
    if (patch.awpWeight) {
        note += QStringLiteral("\nAWP weight: %1/8").arg(*patch.awpWeight);
    }
    if (patch.clampedCount > 0) {
        note += QStringLiteral("\nBoundary clamped: %1 samples extended from picture edge (%2x%3)")
            .arg(patch.clampedCount).arg(patch.planeWidth).arg(patch.planeHeight);
    }
    m.note = note;
    m.noteWidth = qMax(double(patch.fetchRect.width()) * DetailScene::cell, 400.0);

    const int fetchW = patch.fetchRect.width();
    const int fetchH = patch.fetchRect.height();
    m.sampleTips.reserve(fetchW * fetchH);
    for (int y = 0; y < fetchH; ++y) {
        const int ry = patch.fetchRect.y() + y;
        const int cy = std::clamp(ry, 0, std::max(0, patch.planeHeight - 1));
        for (int x = 0; x < fetchW; ++x) {
            const int rx = patch.fetchRect.x() + x;
            const int cx = std::clamp(rx, 0, std::max(0, patch.planeWidth - 1));
            const int idx = y * fetchW + x;
            QString tip = (idx < patch.inCore.size() && patch.inCore[idx])
                ? QStringLiteral("Role: Core reference block (%1x%2)").arg(patch.coreRect.width()).arg(patch.coreRect.height())
                : QStringLiteral("Role: %1-tap interpolation padding border").arg(patch.component == 0 ? 8 : 4);
            if (idx < patch.clamped.size() && patch.clamped[idx]) {
                tip += QStringLiteral("\nBoundary: Clamped from (%1, %2) to (%3, %4) [picture %5x%6]")
                    .arg(rx).arg(ry).arg(cx).arg(cy).arg(patch.planeWidth).arg(patch.planeHeight);
            }
            m.sampleTips.append(std::move(tip));
        }
    }
    return m;
}

} // namespace sqa
