#pragma once
#include "sample_plane.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace sqa {
// Captured before publishing this prediction block. Index zero is the corner;
// the remaining entries are top/left samples in increasing picture coordinates.
struct IntraReferenceSamples {
    std::vector<std::optional<unsigned>> originalTop,originalLeft;
    std::vector<unsigned> top,left;
};
struct TscpmAnalysis {
    int a{},b{},shift{};
    std::array<std::optional<int>,4> lumaReferences,chromaReferences;
    std::vector<std::int32_t> linearPrediction;
};
struct IntraPredictionTrace {
    unsigned x{},y{},width{},height{},mode{},bitDepth{};
    bool mipf{},ipf{},iip{},chroma{};
    IntraReferenceSamples references;
    std::vector<std::int32_t> beforeRefinement,beforeClip;
    std::optional<TscpmAnalysis> tscpm;
    // SAWP contribution, in eighths; empty for an unblended predictor.
    std::vector<unsigned> blendWeights;
};
inline void captureIntraReferences(IntraPredictionTrace* trace,const SamplePlane& plane,
    unsigned x,unsigned y,unsigned w,unsigned h,unsigned mode,bool mipf,bool ipf,bool iip,bool chroma,
    std::span<const unsigned> top={},std::span<const unsigned> left={}) {
    if(!trace)return;
    *trace={};trace->x=x;trace->y=y;trace->width=w;trace->height=h;trace->mode=mode;
    trace->bitDepth=plane.bitDepth();
    trace->mipf=mipf;trace->ipf=ipf;trace->iip=iip;trace->chroma=chroma;
    auto& refs=trace->references;
    refs.top.assign(top.begin(),top.end());refs.left.assign(left.begin(),left.end());
    refs.originalTop.push_back(plane.sample(int(x)-1,int(y)-1));
    refs.originalLeft=refs.originalTop;
    for(unsigned i=0;i<2*w;++i)refs.originalTop.push_back(plane.sample(int(x+i),int(y)-1));
    for(unsigned i=0;i<2*h;++i)refs.originalLeft.push_back(plane.sample(int(x)-1,int(y+i)));
    trace->beforeRefinement.resize(w*h);trace->beforeClip.resize(w*h);
}
}
