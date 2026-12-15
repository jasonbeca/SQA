#pragma once
#include "leaf.h"
#include "coefficients.h"
#include "motion.h"
#include "sawp.h"
#include <optional>

namespace sqa {
// Public mode2 CU syntax consumed before the private CU. In permission1
// decoding it is not reconstructed and must not replace final private data.
struct MosaicSyntax {
    CodingNode geometry;
    bool chromaOnly{},lumaOnly{};
    PredictionClass prediction{PredictionClass::Intra};
    unsigned qp{},lumaModeForChroma{};
    std::optional<IntraToolPrefix> intra;
    std::optional<SawpModes> sawp;
    std::vector<IntraPredictionBlock> blocks;
    std::optional<ChromaIntraPrefix> chroma;
    std::optional<SkipToolPrefix> skip;
    std::optional<UnsplitIntraResidualPrefix> residual;
    std::optional<IntraTransformSelection> transform;
    std::vector<LumaTransformBlock> lumaTransforms;
    std::array<std::vector<QuantizedBlock>,3> quantized;
    std::array<std::vector<unsigned>,3> raw;
    std::vector<MotionSample> motion;
};
} // namespace sqa
