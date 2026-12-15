#pragma once

#include "patch.h"
#include "context.h"
#include "partition.h"
#include "leaf.h"
#include "coefficients.h"
#include "dequant.h"
#include "transform.h"
#include "reconstruction.h"
#include "entropy_session.h"
#include "tree_cursor.h"
#include "coding_map.h"
#include "intra_mode_map.h"
#include "sawp.h"
#include "motion.h"
#include "inter_prediction.h"
#include "affine_motion.h"
#include "sao.h"
#include "weight_quant.h"
#include "qp_group.h"
#include "mosaic_syntax.h"

#include <iostream>
#include <bit>
#include <string>
#include <vector>
#include <array>
#include <optional>
#include <memory>

namespace sqa {

struct EntropySymbol {
    std::string name;
    unsigned value{};
    std::optional<unsigned> context;
    std::size_t readBitsBefore{}, readBitsAfter{};
    // Geometry of the CU whose syntax reader consumed this bin. LCU controls
    // and deferred/non-CU syntax intentionally remain unowned.
    std::optional<CodingNode> owner;
    std::size_t fileByteBefore{}, fileBitBefore{};
    std::size_t fileByteAfter{}, fileBitAfter{};
    bool privateArithmetic{};
    bool mosaicArithmetic{};
};

struct LcuFilterControls {
    std::array<bool, 3> esao{}, alf{};
    std::array<bool, 2> ccsao{};
    std::array<unsigned, 3> esaoSet{};
    std::array<unsigned, 2> ccsaoSet{};
};

// Caller supplies one adaptive-bin reader and one bypass-bin reader. This
// retains context sharing across components and subsequent LCUs.
template<class ContextBin, class BypassBin>
LcuFilterControls readLcuFilterControls(const PicturePrefix& picture, ContextBin contextBin, BypassBin bypassBin) {
    LcuFilterControls out;
    auto setIndex = [&](unsigned maximum, const std::string& name) {
        unsigned index = 0;
        while (index < maximum && !bypassBin(name)) ++index;
        return index;
    };
    for (unsigned c = 0; c < 3; ++c) {
        const auto& p = picture.esao[c];
        out.esao[c] = p.enabled;
        if (p.enabled && p.lcuControl) {
            if (p.sets.empty() || p.sets.size() > 2) throw std::runtime_error("Invalid ESAO sets for LCU");
            out.esao[c] = contextBin(470, "esao_lcu_enable_flag[" + std::to_string(c) + "]");
            if (out.esao[c] && p.sets.size() > 1) {
                out.esaoSet[c] = setIndex(unsigned(p.sets.size() - 1), "esao_lcu_set_index[" + std::to_string(c) + "]");
            }
        }
    }
    for (unsigned c = 0; c < 2; ++c) {
        const auto& p = picture.ccsao[c];
        out.ccsao[c] = p.enabled;
        if (p.enabled && p.lcuControl) {
            if (p.sets.empty() || p.sets.size() > 4) throw std::runtime_error("Invalid CCSAO sets for LCU");
            out.ccsao[c] = contextBin(473, "ccsao_lcu_enable_flag[" + std::to_string(c + 1) + "]");
            if (out.ccsao[c] && p.sets.size() > 1) {
                out.ccsaoSet[c] = setIndex(unsigned(p.sets.size() - 1), "ccsao_lcu_set_index[" + std::to_string(c + 1) + "]");
            }
        }
    }
    for (unsigned c = 0; c < 3; ++c) {
        if (picture.alf.enabled[c]) {
            out.alf[c] = contextBin(465, "alf_lcu_enable_flag[" + std::to_string(c) + "]");
        }
    }
    return out;
}

struct CodingPathNode {
    CodingNode geometry;
    SplitMode split;
};

struct FollowingIntraLeaf {
    std::optional<ChromaIntraPrefix> combinedChroma;
    std::vector<QuantizedBlock> combinedChromaQuantized;
    std::vector<ReconstructedLeaf> combinedChromaSamples;
    std::vector<std::vector<std::int32_t>> combinedChromaDequantized, combinedChromaResidual, combinedChromaSecTrans;
    TransformCalculation calculation;
    std::array<TransformCalculation, 2> combinedChromaCalculations;
    std::array<std::optional<unsigned>, 2> combinedChromaQps;
    std::optional<SawpModes> sawp;
    std::vector<unsigned> sawpWeights, sawpPrediction;
    std::vector<LumaTransformBlock> transforms;
    std::vector<TransformCalculation> dtCalculations;
    std::vector<QuantizedBlock> dtQuantized;
    std::vector<std::vector<std::int32_t>> dtDequantized, dtResidual, dtSecTrans;
    std::vector<CodingPathNode> path;
    std::optional<IntraToolPrefix> tools;
    std::vector<IntraPredictionBlock> blocks;
    std::optional<UnsplitIntraResidualPrefix> residualPrefix;
    std::optional<QuantizedBlock> quantized;
    std::optional<IntraTransformSelection> transform;
    std::vector<std::int32_t> dequantized, residual, secTrans;
    std::optional<ReconstructedLeaf> reconstructed;
};

struct DecodedChromaLeaf {
    CodingNode geometry;
    std::optional<InterPredictedBlock> interPrediction;
    std::optional<ChromaIntraPrefix> chromaPrefix;
    std::array<std::optional<bool>, 2> codedBlockFlags;
    std::vector<QuantizedBlock> chromaQuantized;
    std::array<TransformCalculation, 2> calculations;
    std::array<unsigned, 2> chromaQps{};
    std::vector<std::vector<std::int32_t>> chromaDequantized, chromaResidual, chromaSecTrans;
    std::vector<ReconstructedLeaf> chromaSamples;
};

struct DecodedInterLeaf {
    struct PbtTransform {
        CodingNode geometry;
        QuantizedBlock quantized;
        std::vector<std::int32_t> dequantized, residual;
        TransformCalculation calculation;
    };
    // Four actual raster-order luma TUs; aggregate component buffers below
    // remain in CU raster order for consumers that need full component planes.
    std::vector<PbtTransform> pbtTransforms;
    struct MotionDerivation {
        MotionVector predictor{}, difference{};
        unsigned precisionShift{};
        std::optional<OrdinaryMvpDerivation> spatial;
    };
    CodingNode geometry;
    std::vector<CodingPathNode> path;
    PredictionClass predictionClass = PredictionClass::Inter;
    SkipToolPrefix tools;
    BgcParameters bgc;
    bool sbtmvp{}, mvap{}, sbtTransform{};
    std::optional<unsigned> skipCandidateIndex;
    // UMVE refinement parameters actually parsed for this CU (base candidate
    // index, refine step, direction and the set-selection flag) plus the two
    // base candidates they were applied to. Display-only retention of real
    // syntax; the final motion lives in `motion`.
    struct UmveParameters {
        bool setFlag{};
        unsigned baseIndex{}, stepIndex{}, directionIndex{};
        std::array<MotionSample, 2> baseCandidates{};
        unsigned baseCandidateCount{};
    };
    std::optional<UmveParameters> umve;
    // Provenance of the two AWP candidates selected by awp_cand_index0/1.
    // origin: 0 = temporal slot, 1..6 = neighbour F,G,C,A,B,D, 7 = scaled
    // padding derived from candidate 0.
    struct AwpCandidateInfo {
        unsigned listIndex{};
        unsigned origin{};
        bool mvrApplied{};
        unsigned mvrIndex{};
        MotionSample motion;
    };
    std::array<AwpCandidateInfo, 2> awpCandidates{};
    unsigned interPredictionFilter{}, interPredictionCorrection{};
    std::optional<AffineMotion> affine;
    unsigned affineCandidateIndex{};
    std::vector<AffineMotion> affineCandidates;
    // Effective component coded-block flags retained from the actual residual
    // syntax path, including implicit zero for owned Skip components. A
    // disengaged value means this owner has no known component flag.
    std::optional<bool> ctpZeroFlag;
    std::optional<unsigned> lumaTransformDepth;
    std::optional<CodingNode> lumaTransformGeometry;
    std::array<std::optional<bool>, 3> codedBlockFlags;
    // Ordinary Inter stores one L0 predictor/MVD pair; Affine stores one pair
    // per decoded control point. These are syntax-derived core values, not a
    // reconstructed/fabricated candidate list.
    std::vector<MotionDerivation> motionDerivations;
    EtmvpMotionField motion;
    struct HmvpUpdate {
        unsigned capacity{};
        bool applied{};
        MotionSample input;
        std::vector<MotionSample> before,after;
    };
    std::optional<HmvpUpdate> rcmHmvpUpdate;
    InterPredictedBlock prediction, reconstruction;
    std::array<TransformCalculation, 3> calculations;
    std::array<std::optional<QuantizedBlock>, 3> quantized;
    // QP actually passed to inverse quantization, absent for unprocessed components.
    std::array<std::optional<unsigned>,3> quantizationQps;
    std::array<std::vector<std::int32_t>, 3> dequantized, residual;
};

struct FirstLcuPrefix {
    bool privacyPermission{true};
    std::shared_ptr<PrivacyMap> privacyMap;
    struct PrivacyUnit {CodingNode geometry;bool privateUnit{};bool chromaOnly{};bool withheld{};};
    std::vector<PrivacyUnit> privacyUnits;
    std::vector<MosaicSyntax> mosaicUnits;
    std::optional<EntropySession> privacyEntropy;
    // Picture-local identities shared across both active lists; no sample pointers
    // are retained after decoding. Used by deblocking reference equivalence.
    std::array<std::vector<unsigned>,2> filterReferenceIdentities;
    std::optional<WeightQuantMatrices> activeWeightMatrices;
    std::optional<unsigned> decodedQp;
    using Node = CodingPathNode;
    std::vector<LcuFilterControls> lcuFilters;
    std::vector<SaoLcuParameters> saoLcus;
    std::vector<unsigned> lcuAddresses;
    // Full-picture CTU QPs when independently decoded patches have different QPs.
    std::vector<unsigned> lcuQps;
    std::vector<int> scuQps; // actual luma-CU QP per 4x4; -1 outside this patch
    std::vector<CuQpRecord> cuQps;
    std::vector<CuQpRecord> mosaicCuQps;
    std::vector<unsigned> lcuPatchIndices;
    bool crossPatchLoopFilter{true};
    std::vector<DecodedChromaLeaf> chromaLeaves;
    std::vector<FollowingIntraLeaf> followingLeaves;
    std::vector<DecodedInterLeaf> interLeaves;
    std::optional<SpatialMotionMap> spatialMotion;
    std::optional<ChromaIntraPrefix> chromaPrefix;
    std::vector<QuantizedBlock> chromaQuantized;
    std::array<unsigned, 2> chromaQps{};
    std::vector<std::vector<std::int32_t>> chromaDequantized, chromaResidual;
    std::vector<ReconstructedLeaf> chromaSamples;
    // Preserve the first luma leaf's chroma predictions before later
    // deferred chroma traversal reuses chromaSamples for its first owner.
    std::vector<ReconstructedLeaf> firstLeafChromaSamples;
    std::array<TransformCalculation, 2> chromaCalculations, firstLeafChromaCalculations;
    std::array<std::optional<unsigned>, 2> firstLeafChromaQps;
    std::vector<std::vector<std::int32_t>> chromaSecTrans, firstLeafChromaSecTrans;
    // Preserve the first luma leaf's transform stages before convenience
    // chroma fields are reassigned to the first deferred chroma owner.
    std::vector<QuantizedBlock> firstLeafChromaQuantized;
    std::vector<std::vector<std::int32_t>> firstLeafChromaDequantized, firstLeafChromaResidual;
    std::optional<SamplePlane> decodedU, decodedV;
    std::vector<Node> firstLeafPath;
    bool firstLeafReached{};
    // The first ancestor that switches Component owns deferred chroma.
    // Chroma geometry uses luma coordinates, as in coding_unit syntax.
    std::optional<CodingNode> deferredChroma;
    bool firstLeafLumaOnly{};
    std::optional<PredictionClass> firstPrediction;
    std::optional<ChromaIntraPrefix> firstLeafChromaPrefix;
    std::optional<SkipToolPrefix> skipTools;
    std::optional<unsigned> etmvpCandidate;
    std::optional<EtmvpMotionField> etmvpMotion;
    std::optional<IntraToolPrefix> intraTools;
    std::vector<IntraPredictionBlock> intraBlocks;
    std::optional<UnsplitIntraResidualPrefix> firstLeafResidualPrefix;
    std::optional<IntraTransformSelection> firstLeafTransform;
    std::vector<LumaTransformBlock> lumaTransforms;
    std::optional<ScanRegion> firstCodedScanRegion;
    std::vector<CoefficientSignificance> firstCoefficientGroup;
    std::vector<QuantizedCoefficient> firstQuantizedCoefficients;
    std::vector<QuantizedBlock> quantizedBlocks;
    std::vector<TransformCalculation> transformCalculations;
    std::vector<std::vector<std::int32_t>> dequantizedBlocks;
    std::vector<std::vector<std::int32_t>> residualBlocks, secTransBlocks;
    std::optional<ReconstructedLeaf> reconstructedLeaf;
    std::optional<SamplePlane> decodedLuma;
    std::optional<EntropySession> entropy;
    std::optional<TreeCursor> tree;
    std::optional<CodingMap> codingMap;
    std::vector<Node> nextLeafPath;
    std::optional<IntraModeMap> intraModeMap;
    FimcState fimc;
    std::optional<IntraToolPrefix> nextIntraTools;
    std::vector<IntraPredictionBlock> nextIntraBlocks;
    std::optional<UnsplitIntraResidualPrefix> nextResidualPrefix;
    std::optional<QuantizedBlock> nextQuantizedBlock;
    std::optional<IntraTransformSelection> nextTransformSelection;
    std::vector<std::int32_t> nextDequantized, nextResidual;
    std::optional<ReconstructedLeaf> nextReconstructed;
    // 0 unconstrained, 1 intra-only, 2 inter-only.
    unsigned predictionConstraint{};
    std::optional<SplitMode> rootSplit;
    bool complete{};
    LcuFilterControls filters;
    std::vector<EntropySymbol> symbols;
    std::vector<std::string> issues;
    std::size_t consumedEntropyBits{};
};

} // namespace sqa
