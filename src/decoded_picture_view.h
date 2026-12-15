#pragma once

#include <QtWidgets>
#include <cmath>
#include <algorithm>
#include <array>
#include <vector>
#include <memory>
#include <optional>
#include <cstdint>
#include <span>
#include <map>
#include <set>

#include "core/lcu_types.h"
#include "core/filter_pipeline.h"
#include "core/dpb.h"
#include "core/reference_index.h"
#include "prediction_ui.h"

struct DecodedBlockView {
    QRect geometry;
    QString predictionMode;
    QString transform;
    std::vector<unsigned> predictionSamples,reconstructionSamples;
    std::vector<sqa::IntraPredictionBlock> predictionBlocks;
    std::optional<std::array<unsigned,2>> sawpModes;
    std::vector<unsigned> sawpMode0Weights;
    QString chromaModeLabel;
    std::vector<sqa::IntraPredictionTrace> intra;
    std::optional<sqa::InterPredictedBlock> independentInterPrediction;
    std::optional<sqa::DtPartition> intraPartition;
    std::optional<bool> lumaCbf;
    std::optional<bool> cbfU,cbfV;
    std::vector<sqa::LumaTransformBlock> lumaTransformCbf;
    bool isIntra = false;
};

struct TransformBlockView {
    QRect geometry;
    std::array<std::vector<std::int32_t>,3> stages;
    std::vector<std::int32_t> secTrans;
    bool hasSecondaryTransform = false;
    unsigned component=0;
    std::optional<unsigned> depth;
    std::optional<unsigned> quantizationQp;
    std::vector<unsigned> quantizationWeights;
    sqa::TransformCalculation calculation;
    QString secTransInfo;
    bool srccEnabled = false;
    std::optional<sqa::ScanRegion> scanRegion;

    TransformBlockView() = default;
    TransformBlockView(QRect g, std::array<std::vector<std::int32_t>,3> s, unsigned c = 0)
        : geometry(g), stages(std::move(s)), component(c) {}
    TransformBlockView(QRect g, std::array<std::vector<std::int32_t>,3> s, std::vector<std::int32_t> sec, bool hasSec, unsigned c = 0, QString info = {})
        : geometry(g), stages(std::move(s)), secTrans(std::move(sec)), hasSecondaryTransform(hasSec), component(c), secTransInfo(std::move(info)) {}
};

inline std::optional<bool> transformCbfForRegion(const DecodedBlockView* owner,unsigned component,const QRect& region) {
    if(!owner)return std::nullopt;
    if(component==0 && !owner->lumaTransformCbf.empty()) {
        for(const auto& tu:owner->lumaTransformCbf)
            if(QRect(int(tu.x),int(tu.y),int(tu.width),int(tu.height))==region)return tu.coded;
        return std::nullopt;
    }
    if(owner->geometry!=region)return std::nullopt;
    return component==0?owner->lumaCbf:component==1?owner->cbfU:owner->cbfV;
}

// Reconstruction labels describe parsed CBF, never differences between sample
// arrays (which may be missing or equal after clipping). component=3 means YUV.
inline std::optional<bool> reconstructionCbf(const DecodedBlockView& owner,unsigned component=3) {
    if(component>3 || !owner.geometry.isValid())return std::nullopt;
    if(component==1)return owner.cbfU;
    if(component==2)return owner.cbfV;
    auto luma=owner.lumaCbf;
    if(!owner.lumaTransformCbf.empty()) {
        QRegion covered;bool nonzero=false;
        for(const auto& tu:owner.lumaTransformCbf) {
            const QRect geometry(int(tu.x),int(tu.y),int(tu.width),int(tu.height));
            if(!geometry.isValid() || !owner.geometry.contains(geometry) ||
               !covered.intersected(QRegion(geometry)).isEmpty())return std::nullopt;
            covered|=QRegion(geometry);nonzero|=tu.coded;
        }
        const bool complete=QRegion(owner.geometry).subtracted(covered).isEmpty();
        if(luma && ((!*luma && nonzero) || (*luma && complete && !nonzero)))return std::nullopt;
        luma=nonzero?std::optional<bool>(true):complete?std::optional<bool>(false):luma;
    }
    if(component==0)return luma;
    for(const auto value:{luma,owner.cbfU,owner.cbfV})if(value && *value)return true;
    if(luma && owner.cbfU && owner.cbfV)return false;
    return std::nullopt;
}

inline QString transformKernelText(const TransformBlockView* transform) {
    if(!transform || !transform->calculation.primaryKnown)return "Inverse Transform\nH/V kernels: Unavailable (not retained)";
    const auto& c=transform->calculation;
    const auto name=[&](sqa::TrType type){return c.d4?QString("D4"):type==sqa::TrType::DCT2?QString("DCT2"):type==sqa::TrType::DCT8?QString("DCT8"):QString("DST7");};
    return QString("Inverse Transform\nH: %1, V: %2\nbitDepth: %3").arg(name(c.horizontal),name(c.vertical)).arg(c.bitDepth);
}
struct TransformRegionSummary {
    std::array<std::optional<std::size_t>,3> nonzero;
    std::array<QString,3> horizontal,vertical;
    std::optional<unsigned> qp;
    std::array<std::optional<unsigned>,3> componentQp;
    bool secondary{};
};
inline TransformRegionSummary transformRegionSummary(const QVector<TransformBlockView>& transforms,const DecodedBlockView& owner,bool compact=false) {
    TransformRegionSummary result;
    std::array<std::size_t,3> counts{};
    std::array<bool,3> shared{},unknown{},invalid{},active{};
    std::array<QRegion,3> covered;
    std::array<std::set<QString>,3> horizontal,vertical;
    std::set<unsigned> qps;bool qpUnavailable=false;
    const auto kernel=[&](const sqa::TransformCalculation& c,sqa::TrType type){
        if(c.d4)return QString("D4");
        if(type==sqa::TrType::DCT2)return QString(compact?"C2":"DCT2");
        if(type==sqa::TrType::DCT8)return QString(compact?"C8":"DCT8");
        return QString(compact?"S7":"DST7");
    };
    for(const auto& tu:transforms){
        if(tu.component>2)continue;
        const unsigned c=tu.component,scale=c?2:1;
        const QRect luma(tu.geometry.x()*int(scale),tu.geometry.y()*int(scale),tu.geometry.width()*int(scale),tu.geometry.height()*int(scale));
        if(!owner.geometry.intersects(luma))continue;
        if(tu.stages[0].size()!=std::size_t(tu.geometry.width())*tu.geometry.height()){unknown[c]=true;invalid[c]=true;continue;}
        const QRegion region(luma.intersected(owner.geometry));
        if(!covered[c].intersected(region).isEmpty())invalid[c]=true;
        covered[c]|=region;
        const auto nonzero=std::count_if(tu.stages[0].begin(),tu.stages[0].end(),[](auto value){return value!=0;});
        if(owner.geometry.contains(luma))counts[c]+=std::size_t(nonzero);
        else shared[c]=true; // Shared TU coefficients cannot be split among CUs.
        if(tu.quantizationQp)result.componentQp[c]=*tu.quantizationQp;
        if(c==0){if(tu.quantizationQp)qps.insert(*tu.quantizationQp);else qpUnavailable=true;}
        result.secondary|=tu.hasSecondaryTransform;
        if(nonzero){
            active[c]=true;
            if(tu.calculation.primaryKnown){horizontal[c].insert(kernel(tu.calculation,tu.calculation.horizontal));vertical[c].insert(kernel(tu.calculation,tu.calculation.vertical));}
            else unknown[c]=true;
        }
    }
    const std::array<std::optional<bool>,3> cbf{owner.lumaCbf,owner.cbfU,owner.cbfV};
    for(unsigned c=0;c<3;++c){
        const bool complete=QRegion(owner.geometry).subtracted(covered[c]).isEmpty();
        const bool knownZero=cbf[c] && !*cbf[c] && !active[c];
        if(!invalid[c] && ((complete && !shared[c]) || knownZero))result.nonzero[c]=counts[c];
        if(invalid[c] || (!complete && !knownZero) || (cbf[c] && !*cbf[c] && active[c]))unknown[c]=true;
        const QString unavailable=compact?"?":"Unavailable";
        if(unknown[c]){horizontal[c].insert(unavailable);vertical[c].insert(unavailable);}
        const auto join=[](const std::set<QString>& labels){QStringList values;for(const auto& value:labels)values.push_back(value);return values.join('/');};
        result.horizontal[c]=horizontal[c].empty()?QString("N/A"):join(horizontal[c]);
        result.vertical[c]=vertical[c].empty()?QString("N/A"):join(vertical[c]);
    }
    if(!qpUnavailable && !invalid[0] && QRegion(owner.geometry).subtracted(covered[0]).isEmpty() && qps.size()==1)result.qp=*qps.begin();
    return result;
}

inline QString transformSecondaryText(const TransformBlockView* transform) {
    if(!transform || !transform->calculation.secondaryKnown)return "Secondary Transform\nPass activation: Unavailable (not retained)";
    const auto& c=transform->calculation;
    QString text=QString("Secondary Transform (S4 top-left 4x4)\nH pass: %1, V pass: %2\n").arg(c.secondaryHorizontal?"enabled":"disabled",c.secondaryVertical?"enabled":"disabled");
    if(c.secondaryHorizontal)text+="H: C' = Clip3(-32768, 32767, (C * S4 + 64) >> 7)\n";
    if(c.secondaryVertical)text+="V: Sec = Clip3(-32768, 32767, (S4^T * C' + 64) >> 7)";
    return text;
}

inline QString transformInverseQuantizationText(const TransformBlockView* transform,unsigned bitDepth) {
    if(!transform)return "Inverse quantization unavailable: no captured TU";
    const auto w=unsigned(transform->geometry.width()),h=unsigned(transform->geometry.height());
    const auto qp=transform->quantizationQp;
    QString text="SVAC3 inverse quantization\n";
    text+=qp?QString("Effective component QP: %1\n").arg(*qp):"Effective component QP: Unavailable (not retained)\n";
    text+="v = (((Level * weight) >> 2) * dequantScale[QP % 64]) >> 4\n";
    if(transform->quantizationWeights.size()==std::size_t(w)*h) {
        const auto [low,high]=std::minmax_element(transform->quantizationWeights.begin(),transform->quantizationWeights.end());
        text+=QString("weight = captured effective TU matrix (%1..%2); 0 outside top-left 32x32\n").arg(*low).arg(*high);
    } else text+="weight = Unavailable (effective TU matrix not retained)\n";
    if(qp && *qp<=79 && w && h) {
        unsigned logArea=0;for(unsigned area=w*h;area>1;area>>=1)++logArea;
        const int shift=int(sqa::dequantShift[*qp%64])-int(*qp>=64?8:0)+int(logArea/2)+int(bitDepth)-14;
        text+=QString("scale = %1, shift = %2, bitDepth = %3\n").arg(sqa::dequantScale[*qp%64]).arg(shift).arg(bitDepth);
        text+=shift>0?QString("v = (v + %1) >> %2\n").arg(qlonglong(std::int64_t(1)<<(shift-1))).arg(shift):QString("v = v * 2^%1\n").arg(-shift);
    } else text+="shift = dequantShift[QP % 64] - (QP >= 64 ? 8 : 0) + floor(log2(W*H)/2) + bitDepth - 14\n";
    text+="v = Clip3(-32768, 32767, v)\n";
    if(w==2*h || h==2*w || w==8*h || h==8*w)text+="Rectangular scaling: Coeff = (v * 181 + 128) >> 8";
    else text+="Coeff = v";
    return text;
}

struct MotionVectorView {
    QRect predictionBlock;
    QPointF displacement; // Picture samples, after precision conversion by provider.
    unsigned list{},referenceIndex{};
    QString predictionMode;
    int rawMvX = 0;
    int rawMvY = 0;
};

inline QString interPredictionLabel(const sqa::DecodedInterLeaf& inter) {
    QString label = QString::fromLatin1(sqa::predictionName(inter.predictionClass));
    if(inter.affine) label += inter.affine->vertices == 3 ? " Affine 6-parameter" : " Affine 4-parameter";
    else if(inter.tools.etmvp) label += " ETMVP";
    else if(inter.tools.awp) label += " AWP";
    else if(inter.tools.umve) label += " UMVE";
    else if(inter.sbtmvp) label += " SBTMVP";
    else if(inter.mvap) label += " MVAP";
    else if(inter.tools.advanced) label += " Advanced";
    return label;
}

inline bool interPredictionHasSubblocks(const sqa::DecodedInterLeaf& inter) {
    return inter.affine.has_value() || inter.tools.etmvp || inter.tools.awp ||
           inter.sbtmvp || inter.mvap;
}

inline QVector<QRect> interPredictionSubblockGeometries(const sqa::DecodedInterLeaf& inter) {
    const auto& g=inter.geometry;
    const QRect cu(int(g.x),int(g.y),int(g.width),int(g.height));
    if(!cu.isValid() || !interPredictionHasSubblocks(inter)) return {};
    QVector<QRect> regions;
    if(inter.sbtmvp && g.width >= 2 && g.height >= 2) {
        const int halfW = int(g.width / 2);
        const int halfH = int(g.height / 2);
        regions.reserve(4);
        for(int qy = 0; qy < 2; ++qy) {
            const int y = int(g.y) + qy * halfH;
            const int h = qy == 0 ? halfH : int(g.height) - halfH;
            for(int qx = 0; qx < 2; ++qx) {
                const int x = int(g.x) + qx * halfW;
                const int w = qx == 0 ? halfW : int(g.width) - halfW;
                regions.append(QRect(x, y, w, h));
            }
        }
        return regions;
    }
    const int step = inter.tools.etmvp ? 8 : 4;
    for(int y = cu.y(); y <= cu.bottom(); y += step) {
        const int h = std::min(step, cu.bottom() + 1 - y);
        for(int x = cu.x(); x <= cu.right(); x += step) {
            const int w = std::min(step, cu.right() + 1 - x);
            regions.append(QRect(x, y, w, h));
        }
    }
    return regions;
}

inline QRect interPredictionRegionAt(const sqa::DecodedInterLeaf& inter, const QPoint& point) {
    const auto& g=inter.geometry;
    const QRect cu(int(g.x),int(g.y),int(g.width),int(g.height));
    if(!cu.contains(point)) return {};
    if(!interPredictionHasSubblocks(inter)) return cu;
    if(inter.sbtmvp) {
        for(const auto& sub : interPredictionSubblockGeometries(inter)) {
            if(sub.contains(point)) return sub;
        }
        return cu;
    }
    const int step = inter.tools.etmvp ? 8 : 4;
    const int x=int(g.x)+((point.x()-int(g.x))/step)*step;
    const int y=int(g.y)+((point.y()-int(g.y))/step)*step;
    return QRect(x,y,std::min(step,cu.right()+1-x),std::min(step,cu.bottom()+1-y));
}

inline bool motionRegionSelected(const std::optional<QRect>& selectedBlock,
                                const std::optional<QPoint>& selectedPixel,
                                const QRect& motionRegion) {
    if(selectedPixel) return motionRegion.contains(*selectedPixel);
    return selectedBlock && selectedBlock->contains(motionRegion);
}

struct DecodedPictureView {
    std::array<std::optional<sqa::SamplePlane>,3> samples;
    std::shared_ptr<const sqa::FilteredPicture> filterStages;
    std::vector<sqa::DecodedInterLeaf> interLeaves;
    std::array<std::vector<std::shared_ptr<const sqa::DecodedReferenceFrame>>,2> predictionReferences;
    QString filterError;
    QVector<sqa::CodingNode> codingNodes;
    std::vector<std::vector<sqa::CodingPathNode>> codingPaths;
    unsigned ctuSize=128;
    QImage reconstruction;
    QImage prediction;
    QImage yuv;
    QVector<DecodedBlockView> blocks;
    std::array<QVector<DecodedBlockView>,2> chromaBlocks;
    std::vector<sqa::DecodedChromaLeaf> chromaLeaves;
    QVector<TransformBlockView> transforms;
    QVector<MotionVectorView> motionVectors;
    QImage residual;
    QString state="Not decoded";
    QString error;
    std::vector<sqa::EntropySymbol> symbols;
    qsizetype readyY{},readyU{},readyV{};
    bool complete{};
    bool patchQpKnown{};
    bool effectiveCuQpUniformKnown{};
    sqa::EdgeMap edges{0, 0};
    int qp{};
};

// Quality metrics compare final in-loop-filter output. Reconstruction planes
// remain available for their own Mode and must never substitute this source.
inline const std::array<sqa::SamplePlane,3>* metricSamplePlanes(const DecodedPictureView& picture) {
    if(!picture.complete || !picture.filterError.isEmpty() || !picture.filterStages) return nullptr;
    const auto& planes=picture.filterStages->filtered;
    for(const auto& plane:planes)if(!plane.complete())return nullptr;
    return &planes;
}

struct CapturedEntropyInputBits {
    std::size_t bits{};
    std::size_t symbols{};
};

struct CapturedEntropyOwnerSummary {
    std::size_t bins{};
    std::size_t bypassBins{};
    std::size_t inputBits{};
};

// Summarize symbols whose complete owner geometry lies inside the selected
// rectangle. This is an owner-bin count, not a standalone arithmetic bitstream
// interval; ancestor owners outside the selection remain excluded.
inline CapturedEntropyOwnerSummary capturedEntropyOwnerSummaryForRegion(
    const DecodedPictureView& picture, const QRect& region) {
    CapturedEntropyOwnerSummary result;
    if(!region.isValid()) return result;
    const int right=region.x()+region.width(), bottom=region.y()+region.height();
    for(const auto& symbol : picture.symbols) {
        if(!symbol.owner) continue;
        const auto& owner=*symbol.owner;
        if(int(owner.x)<region.x() || int(owner.y)<region.y() ||
           int(owner.x+owner.width)>right || int(owner.y+owner.height)>bottom) continue;
        ++result.bins;
        if(!symbol.context) ++result.bypassBins;
        if(symbol.readBitsAfter>=symbol.readBitsBefore)
            result.inputBits+=symbol.readBitsAfter-symbol.readBitsBefore;
    }
    return result;
}

struct CapturedUnitBitstreamInfo {
    bool hasSymbols{false};
    std::size_t bins{0};
    std::size_t bypassBins{0};
    std::size_t inputBits{0};
    quint64 startFileByte{0};
    int startBit{0};
    quint64 endFileByte{0};
    int endBit{0};
    quint64 totalBits{0};
    quint64 totalBytes{0};
    double binsPerBit{0.0};
    double bypassPercent{0.0};
};

inline CapturedUnitBitstreamInfo capturedUnitBitstreamInfoForRegion(
    const DecodedPictureView& picture, const QRect& region) {
    CapturedUnitBitstreamInfo info;
    if(!region.isValid()) return info;
    const int right = region.x() + region.width();
    const int bottom = region.y() + region.height();
    const sqa::EntropySymbol* firstSym = nullptr;
    const sqa::EntropySymbol* lastSym = nullptr;
    for(const auto& symbol : picture.symbols) {
        if(!symbol.owner) continue;
        const auto& owner = *symbol.owner;
        if(int(owner.x) < region.x() || int(owner.y) < region.y() ||
           int(owner.x + owner.width) > right || int(owner.y + owner.height) > bottom) continue;
        if(!firstSym) firstSym = &symbol;
        lastSym = &symbol;
        ++info.bins;
        if(!symbol.context) ++info.bypassBins;
        if(symbol.readBitsAfter >= symbol.readBitsBefore)
            info.inputBits += symbol.readBitsAfter - symbol.readBitsBefore;
    }
    if(firstSym && lastSym) {
        info.hasSymbols = true;
        info.startFileByte = firstSym->fileByteBefore;
        info.startBit = int(firstSym->fileBitBefore);

        if(lastSym->readBitsAfter > firstSym->readBitsBefore) {
            info.totalBits = lastSym->readBitsAfter - firstSym->readBitsBefore;
            info.endFileByte = lastSym->fileByteAfter;
            info.endBit = int(lastSym->fileBitAfter);
        } else {
            info.totalBits = 0;
            info.endFileByte = info.startFileByte;
            info.endBit = info.startBit;
        }

        info.totalBytes = (info.totalBits + 7) / 8;
        if(info.totalBits > 0) {
            info.binsPerBit = double(info.bins) / double(info.totalBits);
        }
        if(info.bins > 0) {
            info.bypassPercent = (double(info.bypassBins) / double(info.bins)) * 100.0;
        }
    }
    return info;
}

// Count actual arithmetic-reader input-bit advances while syntax symbols were
// owned by this exact CU geometry. Ancestor split syntax is intentionally not
// reassigned to descendant CUs.
inline std::optional<CapturedEntropyInputBits> capturedEntropyInputBitsForCu(
    const DecodedPictureView& picture, const QRect& geometry) {
    CapturedEntropyInputBits result;
    bool found = false;
    for(const auto& symbol : picture.symbols) {
        if(!symbol.owner || int(symbol.owner->x) != geometry.x() ||
           int(symbol.owner->y) != geometry.y() ||
           int(symbol.owner->width) != geometry.width() ||
           int(symbol.owner->height) != geometry.height()) continue;
        found = true;
        ++result.symbols;
        if(symbol.readBitsAfter >= symbol.readBitsBefore)
            result.bits += symbol.readBitsAfter - symbol.readBitsBefore;
    }
    return found ? std::optional<CapturedEntropyInputBits>(result) : std::nullopt;
}

// Return PU regions actually retained by core. Intra partitions are explicit;
// inter partitions are represented by the prediction regions attached to the
// motion map (one whole CU for a uniform field, or the decoded subblocks).
inline QVector<QRect> predictionUnitGeometries(const DecodedPictureView& picture,
                                               const DecodedBlockView& block) {
    QVector<QRect> regions;
    // SAWP evaluates both intra predictors over the complete CU and blends
    // their samples; its diagonal weight mask is not a set of rectangular PUs.
    if(block.sawpModes) {
        if(block.geometry.isValid()) regions.append(block.geometry);
        return regions;
    }
    if(!block.predictionBlocks.empty()) {
        for(const auto& pu : block.predictionBlocks) {
            const QRect geometry(int(pu.x), int(pu.y), int(pu.width), int(pu.height));
            if(geometry.isValid() && !regions.contains(geometry)) regions.append(geometry);
        }
        return regions;
    }
    for(const auto& motion : picture.motionVectors) {
        if(block.geometry.contains(motion.predictionBlock) && !regions.contains(motion.predictionBlock))
            regions.append(motion.predictionBlock);
    }
    return regions;
}

// Classify the retained PU geometry/mode for the partition-type chart. AWP
// has a CU-wide blend region but retains per-4x4 motion subblocks, so classify
// it as Subblock; PU sizes continue to use the actual retained regions.
// Skip and UMVE without retained subdivision remain one 2Nx2N PU.
inline QString predictionPartitionType(const DecodedBlockView& block) {
    if(block.sawpModes) return "SAWP";
    if(!block.predictionBlocks.empty() && block.predictionBlocks.size() > 1) {
        if(int(block.predictionBlocks[0].width) == block.geometry.width() &&
           int(block.predictionBlocks[0].height) < block.geometry.height())
            return block.predictionBlocks.size() == 2 ? "2NxN" : "2NxN (DT)";
        if(int(block.predictionBlocks[0].height) == block.geometry.height() &&
           int(block.predictionBlocks[0].width) < block.geometry.width())
            return block.predictionBlocks.size() == 2 ? "Nx2N" : "Nx2N (DT)";
        return "DT";
    }
    if(block.predictionMode.contains("Affine", Qt::CaseInsensitive)) return "Affine";
    if(block.predictionMode.contains("AWP", Qt::CaseInsensitive) ||
       block.predictionMode.contains("SBTMVP", Qt::CaseInsensitive) ||
       block.predictionMode.contains("ETMVP", Qt::CaseInsensitive) ||
       block.predictionMode.contains("MVAP", Qt::CaseInsensitive)) return "Subblock";
    if(!block.predictionBlocks.empty() ||
       block.predictionMode.contains("Inter", Qt::CaseInsensitive) ||
       block.predictionMode.contains("Skip", Qt::CaseInsensitive) ||
       block.predictionMode.contains("Direct", Qt::CaseInsensitive)) return "2Nx2N";
    return "Unavailable";
}

inline bool isIntraPredictionBlock(const DecodedBlockView& block) {
    return block.isIntra || !block.predictionBlocks.empty() || block.sawpModes.has_value();
}

inline bool isPcmLumaBlock(const DecodedBlockView& block) {
    return !(block.intraPartition && block.intraPartition->split) &&
           block.predictionBlocks.size() == 1 &&
           block.predictionBlocks[0].resolvedMode == 33;
}

inline bool isPcmChromaBlock(const DecodedBlockView& block) {
    return block.chromaModeLabel.contains(QStringLiteral("(PCM)"), Qt::CaseInsensitive) &&
           (block.predictionBlocks.empty() || isPcmLumaBlock(block));
}

inline QString predictionModeCategory(const DecodedBlockView& block) {
    const auto& mode = block.predictionMode;
    if(mode.contains("Skip", Qt::CaseInsensitive)) return "Skip";
    if(mode.contains("Direct", Qt::CaseInsensitive)) return "Direct";
    if(mode.contains("Inter", Qt::CaseInsensitive)) return "Inter";
    if(mode.contains("Intra", Qt::CaseInsensitive) || mode.contains("SAWP", Qt::CaseInsensitive) ||
       isIntraPredictionBlock(block)) return "Intra";
    return "Unavailable";
}

inline bool statsOwnerInRegion(const QRect& owner,const std::optional<QRect>& region) {
    if(!region)return true;
    if(!region->isValid())throw std::invalid_argument("Invalid statistics region");
    if(region->intersects(owner) && !region->contains(owner))
        throw std::runtime_error("Statistics owner crosses Patch boundary");
    return region->contains(owner);
}
inline QRect patchStatisticsRegion(const sqa::Sequence& sequence,const sqa::PicturePrefix& picture,
                                  unsigned patchIndex,std::size_t patchCount) {
    if(!patchCount || !picture.width || !picture.height ||
       (picture.libraryPatchCount && *picture.libraryPatchCount!=patchCount))
        throw std::runtime_error("Patch set or picture geometry incomplete");
    if(patchCount==1) {
        if(patchIndex)throw std::runtime_error("Single Patch index is not zero");
        return QRect(0,0,int(picture.width),int(picture.height));
    }
    const auto grid=sqa::uniformPatchLcuRegion(sequence,picture,patchIndex);
    const unsigned lcu=1u<<sequence.lcuLog2,x=grid.x*lcu,y=grid.y*lcu;
    if(x>=picture.width || y>=picture.height)throw std::runtime_error("Patch region outside picture");
    return QRect(int(x),int(y),int(std::min(grid.width*lcu,picture.width-x)),int(std::min(grid.height*lcu,picture.height-y)));
}
inline std::map<QString,int> intraLumaModeHistogram(const DecodedPictureView& picture,
                                                     bool areaNormalized,std::optional<QRect> region=std::nullopt) {
    std::map<QString,int> modes;
    for(const auto& block:picture.blocks) {
        if(!statsOwnerInRegion(block.geometry,region))continue;
        if(block.sawpModes) {
            if(!areaNormalized) {
                ++modes[QString::number((*block.sawpModes)[0])];
                ++modes[QString::number((*block.sawpModes)[1])];
            } else if(block.sawpMode0Weights.size()==std::size_t(block.geometry.width()*block.geometry.height())) {
                std::uint64_t mode0Weight=0;
                for(const auto weight:block.sawpMode0Weights)mode0Weight+=weight;
                const int area=block.geometry.width()*block.geometry.height();
                const int mode0Area=int((mode0Weight+4)/8);
                modes[QString::number((*block.sawpModes)[0])]+=mode0Area;
                modes[QString::number((*block.sawpModes)[1])]+=area-mode0Area;
            } else {
                modes["Unavailable"]+=block.geometry.width()*block.geometry.height();
            }
            continue;
        }
        if(!isIntraPredictionBlock(block)) continue;
        if(block.predictionBlocks.empty()) {
            modes["Unavailable"]+=areaNormalized?block.geometry.width()*block.geometry.height():1;
            continue;
        }
        for(const auto& pu:block.predictionBlocks) {
            const int weight=areaNormalized?int(pu.width*pu.height):1;
            if(pu.resolvedMode)modes[QString::number(*pu.resolvedMode)]+=weight;
            else modes["Unavailable"]+=weight;
        }
    }
    return modes;
}

inline std::map<QString,std::uint64_t> statsHistogram(const DecodedPictureView& picture,
                                                       const QString& category,
                                                       bool areaNormalized,std::optional<QRect> region=std::nullopt) {
    std::map<QString,std::uint64_t> counts;
    const auto weightFor=[&](const QRect& geometry)->std::uint64_t {
        return areaNormalized?std::uint64_t(geometry.width())*std::uint64_t(geometry.height()):1;
    };
    if(category=="CU sizes") {
        for(const auto& block:picture.blocks) {
            if(!statsOwnerInRegion(block.geometry,region))continue;
            const auto& g=block.geometry;
            const QString label=g.width()==g.height()?QString("%1x%1").arg(g.width()):QString("%1x%2").arg(g.width()).arg(g.height());
            counts[label]+=weightFor(g);
        }
    } else if(category=="PU sizes") {
        for(const auto& block:picture.blocks) {
            if(!statsOwnerInRegion(block.geometry,region))continue;
            const auto pus=predictionUnitGeometries(picture,block);
            if(pus.isEmpty()) { counts["Unavailable"]+=weightFor(block.geometry); continue; }
            for(const auto& pu:pus) {
                const QString label=pu.width()==pu.height()?QString("%1x%1").arg(pu.width()):QString("%1x%2").arg(pu.width()).arg(pu.height());
                counts[label]+=weightFor(pu);
            }
        }
    } else if(category=="Partition types") {
        for(const auto& block:picture.blocks)if(statsOwnerInRegion(block.geometry,region))counts[predictionPartitionType(block)]+=weightFor(block.geometry);
    } else if(category=="Pred mode") {
        for(const auto& block:picture.blocks)if(statsOwnerInRegion(block.geometry,region))counts[predictionModeCategory(block)]+=weightFor(block.geometry);
    } else if(category=="Intra luma modes") {
        for(const auto& [label,count]:intraLumaModeHistogram(picture,areaNormalized,region))counts[label]+=std::uint64_t(count);
    } else if(category=="Intra chroma modes") {
        for(const auto& block:picture.blocks) {
            if(!statsOwnerInRegion(block.geometry,region))continue;
            if(!isIntraPredictionBlock(block))continue;
            QString label;
            if(!block.chromaModeLabel.isEmpty()) {
                label=block.chromaModeLabel;
                if(label.contains("(DM)"))label="DM";
            } else if(!block.predictionBlocks.empty() && block.predictionBlocks[0].resolvedMode)label="DM";
            else label="Unavailable";
            counts[label]+=weightFor(block.geometry);
        }
    } else if(category.startsWith("TU depth")) {
        int targetCu=0;
        if(category.contains("64"))targetCu=64;
        else if(category.contains("32"))targetCu=32;
        else if(category.contains("16"))targetCu=16;
        else if(category.contains("8"))targetCu=8;
        for(const auto& block:picture.blocks) {
            if(!statsOwnerInRegion(block.geometry,region))continue;
            if(qMax(block.geometry.width(),block.geometry.height())!=targetCu)continue;
            for(const auto& transform:picture.transforms) {
                if(transform.component!=0 || !block.geometry.contains(transform.geometry.center()))continue;
                const auto label=transform.depth?QString::number(*transform.depth):QString("Unavailable");
                counts[label]+=weightFor(transform.geometry);
            }
        }
    }
    return counts;
}

inline int displaySample(unsigned value,unsigned bitDepth) {
    const auto maximum=(1u<<bitDepth)-1;
    return int((std::uint64_t(value)*255+maximum/2)/maximum);
}
inline std::optional<std::map<QString,std::uint64_t>> cuOwnedBitHistogram(
        const DecodedPictureView& picture,const QString& category) {
    if(category!="CU sizes" && category!="Pred mode" && category!="Partition types" && category!="Intra chroma modes")return std::nullopt;
    std::map<std::array<int,4>,std::uint64_t> ownerBits;
    for(const auto& symbol:picture.symbols)if(symbol.owner && symbol.readBitsAfter>=symbol.readBitsBefore) {
        const auto& g=*symbol.owner;
        ownerBits[{int(g.x),int(g.y),int(g.width),int(g.height)}]+=symbol.readBitsAfter-symbol.readBitsBefore;
    }
    std::map<QString,std::uint64_t> result;
    for(const auto& block:picture.blocks) {
        QString label;
        const auto& g=block.geometry;
        if(category=="CU sizes")label=QString("%1x%2").arg(g.width()).arg(g.height());
        else if(category=="Pred mode")label=predictionModeCategory(block);
        else if(category=="Partition types")label=predictionPartitionType(block);
        else if(isIntraPredictionBlock(block)) {
            label=block.chromaModeLabel;
            if(label.contains("(DM)"))label="DM";
            if(label.isEmpty() && !block.predictionBlocks.empty() && block.predictionBlocks[0].resolvedMode)label="DM";
        }
        if(label.isEmpty() || label=="Unavailable")continue;
        const auto found=ownerBits.find({g.x(),g.y(),g.width(),g.height()});
        if(found!=ownerBits.end() && found->second)result[label]+=found->second;
    }
    return result;
}
struct StreamStatisticsCapture {
    std::map<QString,std::uint64_t> histogram;
    std::size_t completePictures{},partialPictures{},unavailablePictures{};
    bool bitAttributionSupported=true;
};
inline StreamStatisticsCapture streamStatsHistogram(std::span<const DecodedPictureView> pictures,
        const QString& category,bool areaNormalized,bool bitsNormalized=false) {
    StreamStatisticsCapture result;
    if(bitsNormalized && category!="CU sizes" && category!="Pred mode" && category!="Partition types" && category!="Intra chroma modes")result.bitAttributionSupported=false;
    for(const auto& picture:pictures) {
        if(picture.complete)++result.completePictures;
        else if(!picture.blocks.empty() || !picture.symbols.empty())++result.partialPictures;
        else {++result.unavailablePictures;continue;}
        if(!result.bitAttributionSupported)continue;
        const auto histogram=bitsNormalized?*cuOwnedBitHistogram(picture,category):statsHistogram(picture,category,areaNormalized);
        for(const auto& [label,count]:histogram)result.histogram[label]+=count;
    }
    return result;
}

inline QImage lumaImage(const sqa::SamplePlane& plane) {
    QImage image(int(plane.width()),int(plane.height()),QImage::Format_RGB32);
    image.fill(QColor(25,27,31));
    for(unsigned y=0;y<plane.height();++y)for(unsigned x=0;x<plane.width();++x)
        if(const auto sample=plane.sample(int(x),int(y))) {
            const auto value=displaySample(*sample,plane.bitDepth());
            image.setPixel(int(x),int(y),qRgb(value,value,value));
        }
    return image;
}

inline QImage yuvImage(const sqa::SamplePlane& yPlane,const sqa::SamplePlane& uPlane,const sqa::SamplePlane& vPlane) {
    QImage image(int(yPlane.width()),int(yPlane.height()),QImage::Format_RGB32);
    image.fill(QColor(25,27,31));
    for(unsigned y=0;y<yPlane.height();++y)for(unsigned x=0;x<yPlane.width();++x) {
        const auto yy=yPlane.sample(int(x),int(y));
        const auto uu=uPlane.sample(int(x/2),int(y/2));
        const auto vv=vPlane.sample(int(x/2),int(y/2));
        if(!yy || !uu || !vv)continue;
        const auto Y=displaySample(*yy,yPlane.bitDepth());
        const auto U=displaySample(*uu,uPlane.bitDepth())-128;
        const auto V=displaySample(*vv,vPlane.bitDepth())-128;
        const auto r=qBound(0,Y+((403*V+128)>>8),255);
        const auto g=qBound(0,Y-((48*U+120*V+128)>>8),255);
        const auto b=qBound(0,Y+((475*U+128)>>8),255);
        image.setPixel(int(x),int(y),qRgb(r,g,b));
    }
    return image;
}

inline void publishPredictionYuv(QImage& image, const sqa::CodingNode& node,
                                 const std::vector<unsigned>& predY,
                                 const std::vector<unsigned>& predU,
                                 const std::vector<unsigned>& predV,
                                 unsigned bitDepth) {
    if(predY.size() != std::size_t(node.width) * node.height) return;
    const bool hasChroma = (predU.size() == std::size_t(node.width / 2) * (node.height / 2) &&
                            predV.size() == predU.size());
    for(unsigned y = 0; y < node.height; ++y) {
        for(unsigned x = 0; x < node.width; ++x) {
            const auto yVal = predY[y * node.width + x];
            const auto Y = displaySample(yVal, bitDepth);
            if(hasChroma) {
                const auto uVal = predU[(y / 2) * (node.width / 2) + (x / 2)];
                const auto vVal = predV[(y / 2) * (node.width / 2) + (x / 2)];
                const auto U = displaySample(uVal, bitDepth) - 128;
                const auto V = displaySample(vVal, bitDepth) - 128;
                const auto r = qBound(0, Y + ((403 * V + 128) >> 8), 255);
                const auto g = qBound(0, Y - ((48 * U + 120 * V + 128) >> 8), 255);
                const auto b = qBound(0, Y + ((475 * U + 128) >> 8), 255);
                image.setPixel(int(node.x + x), int(node.y + y), qRgb(r, g, b));
            } else {
                image.setPixel(int(node.x + x), int(node.y + y), qRgb(Y, Y, Y));
            }
        }
    }
}

inline void publishPredictionWithSeparateChroma(QImage& image,const sqa::CodingNode& node,
                                                const std::vector<unsigned>& predY,
                                                const std::vector<sqa::DecodedChromaLeaf>& chromaLeaves,
                                                unsigned bitDepth) {
    if(predY.size()!=std::size_t(node.width)*node.height)return;
    for(unsigned y=0;y<node.height;++y)for(unsigned x=0;x<node.width;++x){
        const unsigned lumaX=node.x+x,lumaY=node.y+y;
        const auto Y=displaySample(predY[std::size_t(y)*node.width+x],bitDepth);
        std::optional<std::pair<unsigned,unsigned>> chroma;
        for(const auto& leaf:chromaLeaves){
            const auto& g=leaf.geometry;
            const unsigned gx=g.x/2,gy=g.y/2,gw=g.width/2,gh=g.height/2;
            if(lumaX<g.x || lumaY<g.y || lumaX>=g.x+g.width || lumaY>=g.y+g.height || leaf.chromaSamples.size()<2 || !gw || !gh)continue;
            const auto expected=std::size_t(gw)*gh;
            if(leaf.chromaSamples[0].prediction.size()!=expected || leaf.chromaSamples[1].prediction.size()!=expected)continue;
            const auto index=std::size_t(lumaY/2-gy)*gw+(lumaX/2-gx);
            chroma=std::pair{leaf.chromaSamples[0].prediction[index],leaf.chromaSamples[1].prediction[index]};
            break;
        }
        if(!chroma){image.setPixel(int(lumaX),int(lumaY),qRgb(Y,Y,Y));continue;}
        const auto U=displaySample(chroma->first,bitDepth)-128,V=displaySample(chroma->second,bitDepth)-128;
        const auto r=qBound(0,Y+((403*V+128)>>8),255);
        const auto g=qBound(0,Y-((48*U+120*V+128)>>8),255);
        const auto b=qBound(0,Y+((475*U+128)>>8),255);
        image.setPixel(int(lumaX),int(lumaY),qRgb(r,g,b));
    }
}

inline void publishPrediction(QImage& image, const sqa::CodingNode& node, const sqa::ReconstructedLeaf& leaf,
                              const std::vector<sqa::ReconstructedLeaf>& chromaSamples,
                              const std::vector<sqa::DecodedChromaLeaf>& separateChroma,
                              unsigned bitDepth) {
    std::vector<unsigned> predU;
    std::vector<unsigned> predV;
    const unsigned chromaW = node.width / 2;
    const unsigned chromaH = node.height / 2;
    const std::size_t expectedSize = std::size_t(chromaW) * chromaH;

    if(chromaSamples.size() >= 2 &&
       chromaSamples[0].prediction.size() == expectedSize &&
       chromaSamples[1].prediction.size() == expectedSize) {
        predU = chromaSamples[0].prediction;
        predV = chromaSamples[1].prediction;
    } else {
        publishPredictionWithSeparateChroma(image,node,leaf.prediction,separateChroma,bitDepth);
        return;
    }
    publishPredictionYuv(image, node, leaf.prediction, predU, predV, bitDepth);
}

inline DecodedPictureView makePictureView(const sqa::FirstLcuPrefix& decoded,unsigned bitDepth,bool effectiveCuQpUniformKnown=false,bool srccEnabled=false) {
    DecodedPictureView view;
    view.patchQpKnown=decoded.decodedQp.has_value();
    view.effectiveCuQpUniformKnown=effectiveCuQpUniformKnown && view.patchQpKnown;
    view.symbols=decoded.symbols;
    if(decoded.decodedQp)view.qp=int(*decoded.decodedQp);
    view.samples={decoded.decodedLuma,decoded.decodedU,decoded.decodedV};
    view.interLeaves=decoded.interLeaves;
    auto retainPath=[&](const auto& path){for(const auto& entry:path){const auto& n=entry.geometry;
        if(std::none_of(view.codingNodes.begin(),view.codingNodes.end(),[&](const auto& old){return old.x==n.x && old.y==n.y && old.width==n.width && old.height==n.height;}))view.codingNodes.append(n);
    }};
    if(!decoded.firstLeafPath.empty())view.codingPaths.push_back(decoded.firstLeafPath);
    retainPath(decoded.firstLeafPath);
    for(const auto& leaf:decoded.followingLeaves){if(!leaf.path.empty())view.codingPaths.push_back(leaf.path);retainPath(leaf.path);}
    for(const auto& leaf:decoded.interLeaves){if(!leaf.path.empty())view.codingPaths.push_back(leaf.path);retainPath(leaf.path);}
    if(!decoded.decodedLuma)return view;
    const auto& luma=*decoded.decodedLuma;
    view.edges=sqa::derivePictureEdges(decoded,luma.width(),luma.height());
    view.readyY=qsizetype(luma.readyCount());
    if(decoded.decodedU)view.readyU=qsizetype(decoded.decodedU->readyCount());
    if(decoded.decodedV)view.readyV=qsizetype(decoded.decodedV->readyCount());
    view.chromaLeaves=decoded.chromaLeaves;
    view.reconstruction=lumaImage(luma);
    view.prediction=QImage(int(luma.width()),int(luma.height()),QImage::Format_RGB32);
    view.prediction.fill(QColor(25,27,31));
    view.residual=QImage(int(luma.width()),int(luma.height()),QImage::Format_RGB32);
    view.residual.fill(QColor(25,27,31));
    auto appendTransform=[&](unsigned x,unsigned y,unsigned w,unsigned h,const sqa::QuantizedBlock& q,const std::vector<std::int32_t>& dq,const std::vector<std::int32_t>& residual,const std::vector<std::int32_t>& secTrans = {}, bool forceSecTrans = false, QString info = {}, std::optional<unsigned> depth = 0) {
        (void)forceSecTrans; // Stage matrices are retained core outputs only.
        if(q.matrix.size()!=std::size_t(w)*h || dq.size()!=q.matrix.size() || residual.size()!=q.matrix.size())return;
        TransformBlockView block{QRect(int(x),int(y),int(w),int(h)),{}};
        block.depth=depth;
        block.srccEnabled=srccEnabled;
        block.scanRegion=q.region;
        block.stages[0].assign(q.matrix.begin(),q.matrix.end());block.stages[1]=dq;block.stages[2]=residual;
        if(!secTrans.empty()) {
            block.hasSecondaryTransform = true;
            block.secTrans = secTrans;
        }
        if(block.hasSecondaryTransform) {
            block.secTransInfo = std::move(info);
        }
        view.transforms.append(std::move(block));
        for(unsigned row=0;row<h;++row)for(unsigned col=0;col<w;++col){const int value=std::clamp(128+residual[row*w+col],0,255);view.residual.setPixel(int(x+col),int(y+row),qRgb(value,value,value));}
    };
    if(decoded.decodedU && decoded.decodedV) {
        view.yuv=yuvImage(luma,*decoded.decodedU,*decoded.decodedV);
    }
    auto appendChroma=[&](const sqa::CodingNode& node,const std::vector<sqa::ReconstructedLeaf>& components,const std::optional<sqa::ChromaIntraPrefix>& prefix) {
        for(std::size_t c=0;c<components.size() && c<2;++c){
            const auto& samples=components[c];
            if(samples.prediction.size()!=std::size_t(node.width/2)*(node.height/2) || samples.reconstructed.size()!=samples.prediction.size())continue;
            view.chromaBlocks[c].append({QRect(int(node.x/2),int(node.y/2),int(node.width/2),int(node.height/2)),{}, {},samples.prediction,samples.reconstructed,{}});
            view.chromaBlocks[c].back().intra=samples.intra;
            if(prefix){view.chromaBlocks[c].back().chromaModeLabel=prediction_ui::chromaModeLabel(prefix->mode,prefix->lumaMode);view.chromaBlocks[c].back().cbfU=prefix->codedU;view.chromaBlocks[c].back().cbfV=prefix->codedV;}
        }
    };
    for(const auto& chroma:decoded.chromaLeaves){
        appendChroma(chroma.geometry,chroma.chromaSamples,chroma.chromaPrefix);
        if(chroma.interPrediction)for(unsigned c=0;c<2;++c){
            const QRect g(chroma.geometry.x/2,chroma.geometry.y/2,chroma.geometry.width/2,chroma.geometry.height/2);
            auto it=std::find_if(view.chromaBlocks[c].begin(),view.chromaBlocks[c].end(),[&](const auto& b){return b.geometry==g;});
            if(it!=view.chromaBlocks[c].end()){it->independentInterPrediction=chroma.interPrediction;it->predictionMode="Inter (separate chroma owner)";it->isIntra=false;}
        }
    }
    auto append=[&](const sqa::CodingNode& node,const sqa::ReconstructedLeaf& leaf,std::span<const sqa::IntraPredictionBlock> modes,const QString& transform,const std::optional<sqa::ChromaIntraPrefix>& prefix={},const std::vector<sqa::ReconstructedLeaf>& chromaSamples={},const std::optional<sqa::DtPartition>& partition={}) {
        publishPrediction(view.prediction,node,leaf,chromaSamples,decoded.chromaLeaves,bitDepth);
        QStringList names;
        for(const auto& mode:modes)names.append(mode.resolvedMode?QString::number(*mode.resolvedMode):"?");
        view.blocks.append({QRect(int(node.x),int(node.y),int(node.width),int(node.height)),names.isEmpty()?"Unavailable":names.join(", "),transform,leaf.prediction,leaf.reconstructed,{modes.begin(),modes.end()}});
        view.blocks.back().intra=leaf.intra;
        view.blocks.back().isIntra=!modes.empty() || !leaf.intra.empty();
        view.blocks.back().intraPartition=partition;
        if(prefix){
            view.blocks.back().chromaModeLabel=prediction_ui::chromaModeLabel(prefix->mode,prefix->lumaMode);
        } else if(!modes.empty() && modes[0].resolvedMode){
            view.blocks.back().chromaModeLabel=QString::number(*modes[0].resolvedMode)+(*modes[0].resolvedMode==33?" (PCM)":" (DM)");
        }
    };
    if(decoded.reconstructedLeaf && !decoded.firstLeafPath.empty()) {
        const auto& node=decoded.firstLeafPath.back().geometry;
        const auto partition=decoded.intraTools?std::optional<sqa::DtPartition>(decoded.intraTools->dt):std::nullopt;
        append(node,*decoded.reconstructedLeaf,decoded.intraBlocks,QString("%1 TB").arg(decoded.lumaTransforms.size()),decoded.firstLeafChromaPrefix,decoded.firstLeafChromaSamples,partition);
        if(!decoded.lumaTransforms.empty()) view.blocks.back().lumaTransformCbf=decoded.lumaTransforms;
        else if(decoded.firstLeafResidualPrefix) view.blocks.back().lumaCbf=decoded.firstLeafResidualPrefix->coded;
        if(decoded.firstLeafChromaPrefix) {
            view.blocks.back().cbfU=decoded.firstLeafChromaPrefix->codedU;
            view.blocks.back().cbfV=decoded.firstLeafChromaPrefix->codedV;
        }
        appendChroma(node,decoded.firstLeafChromaSamples,decoded.firstLeafChromaPrefix);
        for(std::size_t i=0;i<decoded.lumaTransforms.size() && i<decoded.quantizedBlocks.size() && i<decoded.dequantizedBlocks.size() && i<decoded.residualBlocks.size();++i){
            const auto& t=decoded.lumaTransforms[i];
            const auto& sec = (i < decoded.secTransBlocks.size() ? decoded.secTransBlocks[i] : std::vector<std::int32_t>{});
            appendTransform(t.x,t.y,t.width,t.height,decoded.quantizedBlocks[i],decoded.dequantizedBlocks[i],decoded.residualBlocks[i],sec,!sec.empty(),{},1);
        }
        if(decoded.lumaTransforms.empty() && decoded.quantizedBlocks.size()==1 && !decoded.dequantizedBlocks.empty() && !decoded.residualBlocks.empty()){
            const auto& secondary=decoded.secTransBlocks.empty()?std::vector<std::int32_t>{}:decoded.secTransBlocks.front();
            const auto previousCount=view.transforms.size();
            appendTransform(node.x,node.y,node.width,node.height,decoded.quantizedBlocks.front(),decoded.dequantizedBlocks.front(),decoded.residualBlocks.front(),secondary);
            if(view.transforms.size()>previousCount && !decoded.transformCalculations.empty())view.transforms.back().calculation=decoded.transformCalculations.front();
        }
        for(unsigned c=0;c<2 && c<decoded.firstLeafChromaQuantized.size() && c<decoded.firstLeafChromaDequantized.size() && c<decoded.firstLeafChromaResidual.size();++c){
            TransformBlockView tu{QRect(node.x/2,node.y/2,node.width/2,node.height/2),{decoded.firstLeafChromaQuantized[c].matrix,decoded.firstLeafChromaDequantized[c],decoded.firstLeafChromaResidual[c]},c+1};
            tu.srccEnabled=srccEnabled;
            tu.scanRegion=decoded.firstLeafChromaQuantized[c].region;
            tu.quantizationQp=decoded.firstLeafChromaQps[c];tu.calculation=decoded.firstLeafChromaCalculations[c];
            if(!tu.calculation.primaryKnown){tu.calculation.primaryKnown=true;tu.calculation.horizontal=sqa::TrType::DCT2;tu.calculation.vertical=sqa::TrType::DCT2;tu.calculation.bitDepth=bitDepth;}
            if(c<decoded.firstLeafChromaSecTrans.size() && !decoded.firstLeafChromaSecTrans[c].empty()){tu.secTrans=decoded.firstLeafChromaSecTrans[c];tu.hasSecondaryTransform=true;}
            view.transforms.append(std::move(tu));
        }
    }
    for(const auto& leaf:decoded.followingLeaves)if(leaf.reconstructed && !leaf.path.empty()) {
        const auto& node=leaf.path.back().geometry;
        QString transform;
        if(leaf.transform)transform=QString("IST %1%2").arg(leaf.transform->ist).arg(leaf.transform->est?" 路 EST":"");
        else if(!leaf.transforms.empty())transform=QString("%1 TB").arg(leaf.transforms.size());
        else transform="No residual transform";
        const auto partition=leaf.tools?std::optional<sqa::DtPartition>(leaf.tools->dt):std::nullopt;
        append(node,*leaf.reconstructed,leaf.blocks,transform,leaf.combinedChroma,leaf.combinedChromaSamples,partition);
        if(!leaf.transforms.empty()) view.blocks.back().lumaTransformCbf=leaf.transforms;
        else if(leaf.residualPrefix) view.blocks.back().lumaCbf=leaf.residualPrefix->coded;
        if(leaf.combinedChroma) {
            view.blocks.back().cbfU=leaf.combinedChroma->codedU;
            view.blocks.back().cbfV=leaf.combinedChroma->codedV;
        }
        if(leaf.sawp) {
            auto& block=view.blocks.back();
            block.sawpModes=leaf.sawp->modes;
            block.sawpMode0Weights=leaf.sawpWeights;
            block.isIntra=true;
            const auto mode0=prediction_ui::modeLabel(leaf.sawp->modes[0],false);
            const auto mode1=prediction_ui::modeLabel(leaf.sawp->modes[1],false);
            block.predictionMode=QString("SAWP: %1 + %2").arg(mode0,mode1);
        }
        appendChroma(node,leaf.combinedChromaSamples,leaf.combinedChroma);
        for(unsigned c=0;c<2 && c<leaf.combinedChromaQuantized.size() && c<leaf.combinedChromaDequantized.size() && c<leaf.combinedChromaResidual.size();++c) {
            TransformBlockView tb{QRect(node.x/2,node.y/2,node.width/2,node.height/2),{leaf.combinedChromaQuantized[c].matrix,leaf.combinedChromaDequantized[c],leaf.combinedChromaResidual[c]},c+1};
            tb.srccEnabled=srccEnabled;
            tb.scanRegion=leaf.combinedChromaQuantized[c].region;
            tb.calculation=leaf.combinedChromaCalculations[c];
            tb.quantizationQp=leaf.combinedChromaQps[c];
            if(!tb.calculation.primaryKnown){tb.calculation.primaryKnown=true;tb.calculation.horizontal=sqa::TrType::DCT2;tb.calculation.vertical=sqa::TrType::DCT2;tb.calculation.bitDepth=bitDepth;}
            if(c < leaf.combinedChromaSecTrans.size() && !leaf.combinedChromaSecTrans[c].empty()) {
                tb.secTrans = leaf.combinedChromaSecTrans[c];
                tb.hasSecondaryTransform = true;
            }
            view.transforms.append(std::move(tb));
        }
        const bool isEst = leaf.transform && leaf.transform->est;
        for(std::size_t i=0;i<leaf.transforms.size() && i<leaf.dtQuantized.size() && i<leaf.dtDequantized.size() && i<leaf.dtResidual.size();++i){
            const auto& t=leaf.transforms[i];
            const auto& sec = (i < leaf.dtSecTrans.size() ? leaf.dtSecTrans[i] : std::vector<std::int32_t>{});
            appendTransform(t.x,t.y,t.width,t.height,leaf.dtQuantized[i],leaf.dtDequantized[i],leaf.dtResidual[i],sec,!sec.empty() || isEst,{},1);
        }
        if(leaf.transforms.empty() && leaf.quantized){
            const auto previousCount=view.transforms.size();
            appendTransform(node.x,node.y,node.width,node.height,*leaf.quantized,leaf.dequantized,leaf.residual,leaf.secTrans,!leaf.secTrans.empty());
            if(view.transforms.size()>previousCount)view.transforms.back().calculation=leaf.calculation;
        }
    }
    for(auto& b:view.blocks){
        for(const auto& chroma:decoded.chromaLeaves) {
            const QRect owner(int(chroma.geometry.x),int(chroma.geometry.y),int(chroma.geometry.width),int(chroma.geometry.height));
            if(owner!=b.geometry) continue;
            if(chroma.codedBlockFlags[0]) b.cbfU=chroma.codedBlockFlags[0];
            if(chroma.codedBlockFlags[1]) b.cbfV=chroma.codedBlockFlags[1];
        }
        if(!b.predictionBlocks.empty() || b.sawpModes.has_value()){
            const sqa::DecodedChromaLeaf* bestChroma = nullptr;
            for(const auto& cl:decoded.chromaLeaves){
                const QRect owner(int(cl.geometry.x),int(cl.geometry.y),int(cl.geometry.width),int(cl.geometry.height));
                if(!cl.chromaPrefix || !owner.contains(b.geometry)) continue;
                if(!bestChroma || owner==b.geometry ||
                   (QRect(int(bestChroma->geometry.x),int(bestChroma->geometry.y),int(bestChroma->geometry.width),int(bestChroma->geometry.height))!=b.geometry && owner.width()*owner.height()<bestChroma->geometry.width*bestChroma->geometry.height))
                    bestChroma=&cl;
                if(owner==b.geometry) break;
            }
            const bool hasDerivedDm = b.chromaModeLabel.endsWith(QStringLiteral(" (DM)")) ||
                                      b.chromaModeLabel.endsWith(QStringLiteral(" (PCM)"));
            if(bestChroma && (QRect(int(bestChroma->geometry.x),int(bestChroma->geometry.y),int(bestChroma->geometry.width),int(bestChroma->geometry.height))==b.geometry || hasDerivedDm)){
                b.chromaModeLabel=prediction_ui::chromaModeLabel(bestChroma->chromaPrefix->mode,bestChroma->chromaPrefix->lumaMode);
            }
        }
    }
    for(const auto& chroma:decoded.chromaLeaves)for(unsigned c=0;c<2;++c){
        if(c>=chroma.chromaQuantized.size() || c>=chroma.chromaDequantized.size() || c>=chroma.chromaResidual.size())continue;
        const auto& g=chroma.geometry;
        TransformBlockView tb{QRect(g.x/2,g.y/2,g.width/2,g.height/2),{chroma.chromaQuantized[c].matrix,chroma.chromaDequantized[c],chroma.chromaResidual[c]},c+1};
        tb.srccEnabled=srccEnabled;
        tb.scanRegion=chroma.chromaQuantized[c].region;
        tb.quantizationQp=chroma.chromaQps[c];
        tb.calculation=chroma.calculations[c];
        if(!tb.calculation.primaryKnown){
            tb.calculation.primaryKnown=true;
            tb.calculation.horizontal=sqa::TrType::DCT2;
            tb.calculation.vertical=sqa::TrType::DCT2;
            tb.calculation.bitDepth=bitDepth;
        }
        if(c < chroma.chromaSecTrans.size() && !chroma.chromaSecTrans[c].empty()) {
            tb.secTrans = chroma.chromaSecTrans[c];
            tb.hasSecondaryTransform = true;
        }
        view.transforms.append(std::move(tb));
    }
    for(const auto& inter:decoded.interLeaves){
        const auto& g=inter.geometry;const QRect geometry(g.x,g.y,g.width,g.height);
        const QString label=interPredictionLabel(inter);
        bool found=false;
        for(auto& b:view.blocks)if(b.geometry==geometry){
            b.predictionMode=label;
            b.transform=inter.predictionClass==sqa::PredictionClass::Skip?"No residual transform":"Inter transform";
            b.isIntra=false;
            b.predictionSamples = inter.prediction.y;
            b.reconstructionSamples = inter.reconstruction.y;
            found=true;
            break;
        }
        if(!found){
            view.blocks.append({geometry,label,inter.predictionClass==sqa::PredictionClass::Skip?"No residual transform":"Inter transform",inter.prediction.y,inter.reconstruction.y,{}});
        }
        if(inter.prediction.lumaOnly)
            publishPredictionWithSeparateChroma(view.prediction,g,inter.prediction.y,decoded.chromaLeaves,bitDepth);
        else
            publishPredictionYuv(view.prediction,g,inter.prediction.y,inter.prediction.u,inter.prediction.v,bitDepth);
        for(unsigned c=1;c<3 && !inter.prediction.lumaOnly;++c){
            const auto& pred=c==1?inter.prediction.u:inter.prediction.v;const auto& rec=c==1?inter.reconstruction.u:inter.reconstruction.v;
            view.chromaBlocks[c-1].append({QRect(g.x/2,g.y/2,g.width/2,g.height/2),label,{},pred,rec,{}});
        }
        for(unsigned c=0;c<3;++c)if(inter.quantized[c]){
            if(c==0){
                const auto& tg=inter.lumaTransformGeometry?*inter.lumaTransformGeometry:g;
                appendTransform(tg.x,tg.y,tg.width,tg.height,*inter.quantized[c],inter.dequantized[c],inter.residual[c],{},false,{},inter.lumaTransformDepth);
            }
            else {
                TransformBlockView tb{QRect(g.x/2,g.y/2,g.width/2,g.height/2),{inter.quantized[c]->matrix,inter.dequantized[c],inter.residual[c]},c};
                tb.srccEnabled=srccEnabled;
                tb.scanRegion=inter.quantized[c]->region;
                view.transforms.append(std::move(tb));
            }
        }
        for(auto& owner:view.blocks)if(owner.geometry==geometry){owner.lumaCbf=inter.codedBlockFlags[0];owner.cbfU=inter.codedBlockFlags[1];owner.cbfV=inter.codedBlockFlags[2];}
        for(unsigned c=0;c<2;++c)for(auto& owner:view.chromaBlocks[c])if(owner.geometry==QRect(int(g.x/2),int(g.y/2),int(g.width/2),int(g.height/2))){owner.cbfU=inter.codedBlockFlags[1];owner.cbfV=inter.codedBlockFlags[2];}
        // A uniform field is one arrow; SBTMVP retains its 4 quadrant subblocks;
        // ETMVP retains 8x8 MC subblocks; other varying subblock modes retain
        // their real 4x4 cells.
        const auto& samples=inter.motion.samples;
        const bool varyingAffine = inter.affine.has_value() && !samples.empty() && !std::all_of(samples.begin(), samples.end(), [&](const auto& m){ return m == samples.front(); });
        const bool uniform = !varyingAffine && !samples.empty() && std::all_of(samples.begin(),samples.end(),[&](const auto& m){return m==samples.front();});
        const unsigned wScu = inter.motion.widthInScu ? inter.motion.widthInScu : (g.width / 4);
        const unsigned hScu = inter.motion.heightInScu ? inter.motion.heightInScu : (g.height / 4);
        auto appendMotionSample = [&](const QRect& pu, const sqa::MotionSample& sample, unsigned localX, unsigned localY) {
            for(unsigned list=0;list<2;++list)if(sample.valid(list)){
                auto delta=QPointF(sample.mv[list].x/4.,sample.mv[list].y/4.);
                int rx = sample.mv[list].x, ry = sample.mv[list].y;
                if(inter.affine){
                    const auto mv=sqa::affineSubblockMotion(g,*inter.affine,localX,localY);
                    delta=QPointF(mv.x/16.,mv.y/16.);
                    rx = sqa::roundMotion(mv.x, 2);
                    ry = sqa::roundMotion(mv.y, 2);
                }
                view.motionVectors.append({pu,delta,list,unsigned(sample.refIndex[list]),label,rx,ry});
            }
        };
        if(uniform) {
            appendMotionSample(geometry, samples.front(), 0, 0);
        } else if(inter.sbtmvp && !samples.empty() && wScu >= 2 && hScu >= 2) {
            const auto quadrants = interPredictionSubblockGeometries(inter);
            for(int q = 0; q < quadrants.size(); ++q) {
                const unsigned sx = unsigned(q % 2) * (wScu / 2);
                const unsigned sy = unsigned(q / 2) * (hScu / 2);
                const std::size_t idx = std::size_t(sy) * wScu + sx;
                if(idx < samples.size()) appendMotionSample(quadrants[q], samples[idx], sx * 4, sy * 4);
            }
        } else if(inter.tools.etmvp && !samples.empty()) {
            for(const auto& sub : interPredictionSubblockGeometries(inter)) {
                const unsigned sx = unsigned(sub.x() - int(g.x)) / 4;
                const unsigned sy = unsigned(sub.y() - int(g.y)) / 4;
                const std::size_t idx = std::size_t(sy) * wScu + sx;
                if(idx < samples.size()) appendMotionSample(sub, samples[idx], sx * 4, sy * 4);
            }
        } else {
            for(std::size_t i=0;i<samples.size();++i){
                const unsigned localX = unsigned(i % wScu) * 4;
                const unsigned localY = unsigned(i / wScu) * 4;
                const QRect pu(g.x + int(localX), g.y + int(localY), 4, 4);
                appendMotionSample(pu, samples[i], localX, localY);
            }
        }
    }
    for(auto& tu:view.transforms){
        if(tu.component==0){
            for(std::size_t i=0;i<decoded.lumaTransforms.size() && i<decoded.transformCalculations.size();++i){const auto& g=decoded.lumaTransforms[i];if(tu.geometry==QRect(g.x,g.y,g.width,g.height))tu.calculation=decoded.transformCalculations[i];}
            for(const auto& leaf:decoded.followingLeaves)for(std::size_t i=0;i<leaf.transforms.size() && i<leaf.dtCalculations.size();++i){const auto& g=leaf.transforms[i];if(tu.geometry==QRect(g.x,g.y,g.width,g.height))tu.calculation=leaf.dtCalculations[i];}
        }
        for(const auto& leaf:decoded.interLeaves){
            const auto& g=tu.component==0 && leaf.lumaTransformGeometry?*leaf.lumaTransformGeometry:leaf.geometry;
            const int scale=tu.component?2:1;
            if(tu.geometry==QRect(g.x/scale,g.y/scale,g.width/scale,g.height/scale)) {
                tu.calculation=leaf.calculations[tu.component];
                if(tu.component>0 && !tu.calculation.primaryKnown){
                    tu.calculation.primaryKnown=true;
                    tu.calculation.horizontal=sqa::TrType::DCT2;
                    tu.calculation.vertical=sqa::TrType::DCT2;
                    tu.calculation.bitDepth=bitDepth;
                }
            }
        }

        if(tu.component==0 && view.effectiveCuQpUniformKnown)tu.quantizationQp=decoded.decodedQp;
        if(tu.component>0)for(const auto& chroma:decoded.chromaLeaves){
            const auto& g=chroma.geometry;
            if(tu.geometry==QRect(int(g.x/2),int(g.y/2),int(g.width/2),int(g.height/2)) && chroma.chromaQuantized.size()>tu.component-1)
                {
                    tu.quantizationQp=chroma.chromaQps[tu.component-1];
                    tu.calculation=chroma.calculations[tu.component-1];
                    if(!tu.calculation.primaryKnown){
                        tu.calculation.primaryKnown=true;
                        tu.calculation.horizontal=sqa::TrType::DCT2;
                        tu.calculation.vertical=sqa::TrType::DCT2;
                        tu.calculation.bitDepth=bitDepth;
                    }
                }
        }
    }
    view.complete=decoded.issues.empty() && luma.complete() && decoded.decodedU && decoded.decodedU->complete() && decoded.decodedV && decoded.decodedV->complete() && decoded.tree && decoded.tree->empty();
    view.state=view.complete?"Decoded 路 pre-filter":"Partially decoded 路 pre-filter";
    if(!decoded.issues.empty())view.error=QString::fromStdString(decoded.issues.back());
    for(auto& transform:view.transforms) {
        const unsigned w=transform.geometry.width(),h=transform.geometry.height();
        if(decoded.activeWeightMatrices)transform.quantizationWeights=sqa::transformWeightQuantMatrix(*decoded.activeWeightMatrices,w,h);
        else {
            transform.quantizationWeights.assign(w*h,64);
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)if(x>=32 || y>=32)transform.quantizationWeights[y*w+x]=0;
        }
    }
    return view;
}

struct LoadedStream {
    std::vector<sqa::PatchIndexEntry> patches;
    QByteArray bytes;
    QString error;
    std::vector<sqa::NalUnit> nals;
    std::map<std::size_t,sqa::Sequence> sequences;
    std::vector<sqa::PictureIndexEntry> pictures;
    std::map<std::size_t,sqa::PictureParameters> parameters;
    std::map<std::size_t,sqa::SeiReport> seis;
    std::map<std::size_t,sqa::SurveillanceExtensionReport> extensions;
    std::vector<DecodedPictureView> decodedPictures;
    std::shared_ptr<sqa::DecodedPictureBuffer> dpb;
    std::vector<sqa::PictureReferences> references;
    std::vector<std::optional<std::int64_t>> distances;
    std::size_t decodedCount = 0;
};
