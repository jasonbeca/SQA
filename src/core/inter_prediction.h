#pragma once
#include "affine_motion.h"
#include "interpolation.h"
#include "motion.h"
#include "sample_plane.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <stdexcept>
#include <vector>
#include <iostream>

namespace sqa {
enum class ReferenceSampleStage { PreFilter, Filtered };
struct SpatialMvpCandidate {
    int x{},y{},sourceIndex{-1};
    bool initiallyAvailable{};
    std::optional<bool> sourceInterLayer,targetInterLayer;
    std::optional<MotionVector> rawMotion,value,lowerMotion,scaledLowerMotion;
    std::optional<std::pair<unsigned,unsigned>> lowerPosition;
    std::optional<int> lowerReferenceIndex;
    std::optional<std::int64_t> sourceDistance,targetDistance;
};
struct OrdinaryMvpDerivation {
    unsigned list{};int targetIndex{};
    std::array<SpatialMvpCandidate,3> candidates;
};

struct ReferencePictureSamples {
    const SamplePlane* y{};
    const SamplePlane* u{};
    const SamplePlane* v{};
    ReferenceSampleStage stage{ReferenceSampleStage::PreFilter};
    bool intraPicture=false;
    std::vector<ReferencePictureSamples> list0;
    std::vector<ReferencePictureSamples> list1;
    std::optional<std::int64_t> currentDistance;
    std::vector<std::optional<std::int64_t>> referenceDistances;
    std::vector<std::optional<std::int64_t>> referenceDistances1;
    std::shared_ptr<PrivacyMap> privacyConsumer;
    // CModel marks both Library and inter-layer references for MVP identity.
    bool libraryMotionIdentity{};
    std::array<std::vector<std::optional<MotionVector>>,2> rcmMvp;
    // Original com_vrc_mc scale_shift: 0 = half-size reference, 2 = double.
    // Samples remain in their real reference geometry; no pre-upsampled proxy.
    std::optional<unsigned> resamplingScale;
    unsigned predictionWidth()const{return !resamplingScale?y->width():*resamplingScale==0?y->width()*2:y->width()/2;}
    unsigned predictionHeight()const{return !resamplingScale?y->height():*resamplingScale==0?y->height()*2:y->height()/2;}
    bool interLayer{};
    const SpatialMotionMap* spatialMotion{};
    std::array<std::vector<std::optional<std::int64_t>>,2> producerReferenceDistances;
    bool ssvcSpatialMvp{};
    unsigned predictionLcuSize{};
    unsigned privacyLevel()const{return privacyConsumer?privacyConsumer->readLevel():2;}
    const ReferencePictureSamples& selected(unsigned list, unsigned index) const {
        const auto& l = (list == 0) ? list0 : list1;
        if(!l.empty()) {
            if(index >= l.size()) {
                std::cerr << "THROW: list=" << list << " index=" << index << " l.size()=" << l.size() << "\n";
                throw std::runtime_error("Prediction reference index outside active list");
            }
            return l[index];
        }
        if(index) throw std::runtime_error("Additional filtered reference samples are unavailable");
        return *this;
    }
    const ReferencePictureSamples& selected(unsigned index) const {
        return selected(0, index);
    }
    MotionVector spatialMotionForReference(MotionVector motion, int sourceIndex, int targetIndex, unsigned list = 0) const {
        if(sourceIndex == targetIndex) return motion;
        const auto& refDists = (list == 0) ? referenceDistances : referenceDistances1;
        if(!currentDistance || sourceIndex < 0 || targetIndex < 0 ||
           unsigned(sourceIndex) >= refDists.size() || unsigned(targetIndex) >= refDists.size() ||
           !refDists[sourceIndex] || !refDists[targetIndex])
            throw std::runtime_error("Spatial reference motion distances unavailable");
        return scaleMotionDistance(motion, *currentDistance - *refDists[targetIndex], *currentDistance - *refDists[sourceIndex]);
    }
    std::optional<MotionVector> ordinarySpatialMotion(const CodingNode& node,int neighbourX,int neighbourY,
            MotionVector motion,int sourceIndex,int targetIndex,unsigned list,SpatialMvpCandidate* trace=nullptr)const {
        const auto& active=list?list1:list0;
        auto information=[&](int index)->const ReferencePictureSamples*{
            if(active.empty())return index==0?this:nullptr;
            return index>=0 && unsigned(index)<active.size()?&active[unsigned(index)]:nullptr;
        };
        const auto* sourceInfo=information(sourceIndex);const auto* targetInfo=information(targetIndex);
        if(trace) {
            if(sourceInfo)trace->sourceInterLayer=sourceInfo->interLayer;
            if(targetInfo)trace->targetInterLayer=targetInfo->interLayer;
            const auto& distances=list?referenceDistances1:referenceDistances;
            if(currentDistance && sourceIndex>=0 && unsigned(sourceIndex)<distances.size() && distances[sourceIndex])trace->sourceDistance=*currentDistance-*distances[sourceIndex];
            if(currentDistance && targetIndex>=0 && unsigned(targetIndex)<distances.size() && distances[targetIndex])trace->targetDistance=*currentDistance-*distances[targetIndex];
        }
        if(!ssvcSpatialMvp)return spatialMotionForReference(motion,sourceIndex,targetIndex,list);
        const auto& source=selected(list,unsigned(sourceIndex));
        const auto& target=selected(list,unsigned(targetIndex));
        if(target.interLayer)return source.interLayer?std::optional<MotionVector>(motion):std::nullopt;
        if(!source.interLayer)return spatialMotionForReference(motion,sourceIndex,targetIndex,list);
        if(trace)trace->sourceDistance.reset();
        if((!source.spatialMotion && !source.intraPicture) || !source.y || !predictionLcuSize || !currentDistance)
            throw std::runtime_error("Inter-layer MVP source motion metadata unavailable");
        const int xMin=int(node.x/predictionLcuSize*predictionLcuSize/4),yMin=int(node.y/predictionLcuSize*predictionLcuSize/4);
        const int xMax=std::min(xMin+int(predictionLcuSize/4)-1,int(predictionWidth()/4));
        const int yMax=std::min(yMin+int(predictionLcuSize/4)-1,int(predictionHeight()/4));
        const unsigned bx=unsigned(std::clamp(neighbourX/4,xMin,xMax))/2;
        const unsigned by=unsigned(std::clamp(neighbourY/4,yMin,yMax))/2;
        const auto [cx,cy]=etmvpColocatedScu(bx,by,(source.y->width()+3)/4,(source.y->height()+3)/4);
        if(trace)trace->lowerPosition=std::pair{cx*4,cy*4};
        if(source.y->privacyMap() && source.y->privacyMap()->level(cx*4,cy*4)>privacyLevel())return std::nullopt;
        if(source.intraPicture)return std::nullopt;
        const auto lower=source.spatialMotion->at(int(cx*4),int(cy*4));
        if(!lower || !lower->valid(list))return std::nullopt;
        const auto index=unsigned(lower->refIndex[list]);
        if(trace){trace->lowerReferenceIndex=int(index);trace->lowerMotion=lower->mv[list];}
        const auto& distances=source.producerReferenceDistances[list];
        const auto& targets=list?referenceDistances1:referenceDistances;
        if(index>=distances.size() || !distances[index] || targetIndex<0 || unsigned(targetIndex)>=targets.size() || !targets[targetIndex])
            throw std::runtime_error("Inter-layer MVP producer reference distance unavailable");
        const auto scaled=scaleMotionDistance(lower->mv[list],*currentDistance-*targets[targetIndex],*currentDistance-*distances[index]);
        if(trace){trace->sourceDistance=*currentDistance-*distances[index];trace->scaledLowerMotion=scaled;}
        return MotionVector{motion.x+2*scaled.x,motion.y+2*scaled.y};
    }
};

struct InterPredictionRegion {
    unsigned x{},y{},width{},height{}; // Relative component coordinates in the CU.
    int sourceX{},sourceY{}; // Integer source anchor used by motion compensation.
    unsigned dx{},dy{};
    bool affine{};
    MotionVector motion; // Quarter-luma units, or 1/16-luma units for affine.
    unsigned list{},referenceIndex{};
    std::optional<unsigned> resamplingScale;
    int resamplingGmvX{},resamplingGmvY{}; // Sixteenth-luma source coordinates.
};
struct AwpPredictionInfo {
    unsigned index{};
    bool isPSlice{};
    std::array<std::array<std::vector<InterPredictionRegion>,3>,2> candidateRegions;
    bool refine{};
};
struct InterPredictionBoundary {
    unsigned width{},height{},bitDepth{};
    bool planeAvailable{};
    bool aboveAvailable{},leftAvailable{};
    std::vector<std::optional<unsigned>> above,left;
};
struct InterPredictedBlock {
    unsigned width{},height{};
    std::vector<unsigned> y,u,v;
    std::array<std::vector<InterPredictionRegion>,3> regions;
    std::optional<AwpPredictionInfo> awp;
    std::array<std::vector<unsigned>,3> preFilterSamples;
    std::array<InterPredictionBoundary,3> postFilterBoundary;
    unsigned interPredictionFilter{},interPredictionCorrection{},interPredictionCorrectionSize{16};
    bool lumaOnly{};
    unsigned privacyReadLevel{2};
    std::optional<unsigned> bgcIndex;
};

inline unsigned bidirectionalPredictionSample(unsigned first,unsigned second,unsigned bitDepth,std::optional<unsigned> bgcIndex={}) {
    if((bitDepth!=8 && bitDepth!=10) || (bgcIndex && *bgcIndex>1))throw std::invalid_argument("Invalid bidirectional/BGC parameters");
    const unsigned maximum=(1u<<bitDepth)-1;
    if(first>maximum || second>maximum)throw std::invalid_argument("Bidirectional sample outside bit depth");
    const int average=int((first+second+1)>>1);
    if(!bgcIndex)return unsigned(average);
    const int difference=*bgcIndex?int(first)-int(second):int(second)-int(first);
    // Arithmetic shift has floor semantics, including negative differences
    // whose magnitude is not a multiple of eight.
    const int correction=difference>=0?difference/8:-((-difference+7)/8);
    return unsigned(std::clamp(average+correction,0,int(maximum)));
}

namespace inter_prediction_detail {
inline int floorDiv(int value,int divisor) {
    if(divisor<=0)throw std::invalid_argument("Invalid motion denominator");
    if(value>=0)return value/divisor;
    return -int((std::uint64_t(-std::int64_t(value))+unsigned(divisor)-1)/unsigned(divisor));
}
inline unsigned phase(int value,int divisor) {
    const auto base=floorDiv(value,divisor);
    return unsigned(value-base*divisor);
}
inline unsigned referenceSample(const SamplePlane& plane,int x,int y,unsigned privacyLevel=2) {
    x=std::clamp(x,0,int(plane.width())-1);y=std::clamp(y,0,int(plane.height())-1);
    const auto value=plane.interSample(unsigned(x),unsigned(y),privacyLevel);
    if(!value)throw std::runtime_error("Reference sample is not ready");
    return *value;
}
inline void predictResampledHpRegion(const SamplePlane& plane,InterpolationComponent component,int hpX,int hpY,unsigned scale,
        unsigned width,unsigned height,std::vector<unsigned>& destination,unsigned destinationWidth,unsigned destinationX,unsigned destinationY,
        std::vector<InterPredictionRegion>& regions,MotionVector motion,unsigned privacyLevel,bool affine=false) {
    if(scale!=0 && scale!=2)throw std::invalid_argument("Unsupported reference resampling ratio");
    const int gmvX=floorDiv(hpX*int(1u<<scale),2),gmvY=floorDiv(hpY*int(1u<<scale),2);
    const int denominator=component==InterpolationComponent::Luma?16:32;
    const int step=1<<(3+(component==InterpolationComponent::Chroma)+scale);
    InterPredictionRegion region{destinationX,destinationY,width,height,floorDiv(gmvX,denominator),floorDiv(gmvY,denominator),phase(gmvX,denominator),phase(gmvY,denominator),affine,motion};
    region.resamplingScale=scale;region.resamplingGmvX=gmvX;region.resamplingGmvY=gmvY;
    regions.push_back(region);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const int px=gmvX+int(x)*step,py=gmvY+int(y)*step;
        const int bx=floorDiv(px,denominator),by=floorDiv(py,denominator);
        destination[std::size_t(destinationY+y)*destinationWidth+destinationX+x]=interpolateAffineInter(component,phase(px,denominator),phase(py,denominator),plane.bitDepth(),[&](int ox,int oy){return referenceSample(plane,bx+ox,by+oy,privacyLevel);});
    }
}
inline void predictRegion(const SamplePlane& plane,InterpolationComponent component,int qx,int qy,
                          unsigned width,unsigned height,std::vector<unsigned>& destination,
                          unsigned destinationWidth,unsigned destinationX,unsigned destinationY,
                          std::vector<InterPredictionRegion>& regions,MotionVector motion,unsigned privacyLevel=2,
                          std::optional<unsigned> resamplingScale=std::nullopt) {
    if(resamplingScale) {
        predictResampledHpRegion(plane,component,qx*4,qy*4,*resamplingScale,width,height,destination,destinationWidth,destinationX,destinationY,regions,motion,privacyLevel);
        return;
    }
    const int denominator=component==InterpolationComponent::Luma?4:8;
    const auto dx=phase(qx,denominator),dy=phase(qy,denominator);
    const auto baseX=floorDiv(qx,denominator),baseY=floorDiv(qy,denominator);
    regions.push_back({destinationX,destinationY,width,height,baseX,baseY,dx,dy,false,motion});
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto sample=interpolateOrdinaryInter(component,dx,dy,plane.bitDepth(),[&](int ox,int oy){
            return referenceSample(plane,baseX+int(x)+ox,baseY+int(y)+oy,privacyLevel);
        });
        destination[std::size_t(destinationY+y)*destinationWidth+destinationX+x]=sample;
    }
}
}

// Ordinary ETMVP motion compensation for one P-picture CU. The motion field is
// sampled once per 8x8 luma / 4x4 chroma MC region, matching the reference
// decoder. Only the ordinary unidirectional L0/ref0 route is accepted here;
// bidirectional, multiple-reference, VRC/privacy, BIO and DMVR remain separate
// tools. A pre-filter picture is rejected so it cannot accidentally become a
// decoded reference picture.
inline void predictSubblockWithMotion(const ReferencePictureSamples& reference, const MotionSample& m,
                                      unsigned nodeX, unsigned nodeY, unsigned nodeWidth,
                                      unsigned sx, unsigned sy, unsigned bw, unsigned bh,
                                      InterPredictedBlock& out) {
    const bool hasL0 = m.refIndex[0] >= 0;
    const bool hasL1 = m.refIndex[1] >= 0;
    if(!hasL0 && !hasL1) throw std::runtime_error("predictSubblockWithMotion: no valid reference index");

    const unsigned cw = nodeWidth / 2;
    const unsigned cbw = bw / 2;
    const unsigned cbh = bh / 2;
    const unsigned csx = sx / 2;
    const unsigned csy = sy / 2;

    if(hasL0 && hasL1) {
        const auto& sel0 = reference.selected(0, unsigned(m.refIndex[0]));
        const auto& sel1 = reference.selected(1, unsigned(m.refIndex[1]));
        const int lumaQx0 = int((nodeX + sx) * 4) + m.mv[0].x;
        const int lumaQy0 = int((nodeY + sy) * 4) + m.mv[0].y;
        const int lumaQx1 = int((nodeX + sx) * 4) + m.mv[1].x;
        const int lumaQy1 = int((nodeY + sy) * 4) + m.mv[1].y;

        std::vector<unsigned> buf0(bw * bh), buf1(bw * bh);
        std::vector<InterPredictionRegion> r0, r1;
        inter_prediction_detail::predictRegion(*sel0.y, InterpolationComponent::Luma, lumaQx0, lumaQy0, bw, bh, buf0, bw, 0, 0, r0, m.mv[0],reference.privacyLevel(),sel0.resamplingScale);
        inter_prediction_detail::predictRegion(*sel1.y, InterpolationComponent::Luma, lumaQx1, lumaQy1, bw, bh, buf1, bw, 0, 0, r1, m.mv[1],reference.privacyLevel(),sel1.resamplingScale);
        r0[0].x = sx; r0[0].y = sy; r0[0].list = 0; r0[0].referenceIndex = unsigned(m.refIndex[0]);
        r1[0].x = sx; r1[0].y = sy; r1[0].list = 1; r1[0].referenceIndex = unsigned(m.refIndex[1]);
        out.regions[0].push_back(r0[0]);
        out.regions[0].push_back(r1[0]);
        for(unsigned y = 0; y < bh; ++y) {
            for(unsigned x = 0; x < bw; ++x) {
                out.y[std::size_t(sy + y) * nodeWidth + sx + x] = (buf0[y * bw + x] + buf1[y * bw + x] + 1) >> 1;
            }
        }

        std::vector<unsigned> u0(cbw * cbh), u1(cbw * cbh);
        std::vector<unsigned> v0(cbw * cbh), v1(cbw * cbh);
        std::vector<InterPredictionRegion> ru0, ru1, rv0, rv1;
        inter_prediction_detail::predictRegion(*sel0.u, InterpolationComponent::Chroma, lumaQx0, lumaQy0, cbw, cbh, u0, cbw, 0, 0, ru0, m.mv[0],reference.privacyLevel(),sel0.resamplingScale);
        inter_prediction_detail::predictRegion(*sel1.u, InterpolationComponent::Chroma, lumaQx1, lumaQy1, cbw, cbh, u1, cbw, 0, 0, ru1, m.mv[1],reference.privacyLevel(),sel1.resamplingScale);
        inter_prediction_detail::predictRegion(*sel0.v, InterpolationComponent::Chroma, lumaQx0, lumaQy0, cbw, cbh, v0, cbw, 0, 0, rv0, m.mv[0],reference.privacyLevel(),sel0.resamplingScale);
        inter_prediction_detail::predictRegion(*sel1.v, InterpolationComponent::Chroma, lumaQx1, lumaQy1, cbw, cbh, v1, cbw, 0, 0, rv1, m.mv[1],reference.privacyLevel(),sel1.resamplingScale);
        ru0[0].x = csx; ru0[0].y = csy; ru0[0].list = 0; ru0[0].referenceIndex = unsigned(m.refIndex[0]);
        ru1[0].x = csx; ru1[0].y = csy; ru1[0].list = 1; ru1[0].referenceIndex = unsigned(m.refIndex[1]);
        rv0[0].x = csx; rv0[0].y = csy; rv0[0].list = 0; rv0[0].referenceIndex = unsigned(m.refIndex[0]);
        rv1[0].x = csx; rv1[0].y = csy; rv1[0].list = 1; rv1[0].referenceIndex = unsigned(m.refIndex[1]);
        out.regions[1].push_back(ru0[0]);
        out.regions[1].push_back(ru1[0]);
        out.regions[2].push_back(rv0[0]);
        out.regions[2].push_back(rv1[0]);
        for(unsigned y = 0; y < cbh; ++y) {
            for(unsigned x = 0; x < cbw; ++x) {
                out.u[std::size_t(csy + y) * cw + csx + x] = (u0[y * cbw + x] + u1[y * cbw + x] + 1) >> 1;
                out.v[std::size_t(csy + y) * cw + csx + x] = (v0[y * cbw + x] + v1[y * cbw + x] + 1) >> 1;
            }
        }
    } else {
        const unsigned list = hasL0 ? 0 : 1;
        const unsigned refIdx = unsigned(m.refIndex[list]);
        const auto& sel = reference.selected(list, refIdx);
        const int lumaQx = int((nodeX + sx) * 4) + m.mv[list].x;
        const int lumaQy = int((nodeY + sy) * 4) + m.mv[list].y;
        inter_prediction_detail::predictRegion(*sel.y, InterpolationComponent::Luma, lumaQx, lumaQy, bw, bh, out.y, nodeWidth, sx, sy, out.regions[0], m.mv[list],reference.privacyLevel(),sel.resamplingScale);
        inter_prediction_detail::predictRegion(*sel.u, InterpolationComponent::Chroma, lumaQx, lumaQy, cbw, cbh, out.u, cw, csx, csy, out.regions[1], m.mv[list],reference.privacyLevel(),sel.resamplingScale);
        inter_prediction_detail::predictRegion(*sel.v, InterpolationComponent::Chroma, lumaQx, lumaQy, cbw, cbh, out.v, cw, csx, csy, out.regions[2], m.mv[list],reference.privacyLevel(),sel.resamplingScale);
        out.regions[0].back().list = list; out.regions[0].back().referenceIndex = refIdx;
        out.regions[1].back().list = list; out.regions[1].back().referenceIndex = refIdx;
        out.regions[2].back().list = list; out.regions[2].back().referenceIndex = refIdx;
    }
}

inline InterPredictedBlock predictEtmvpPBlock(const CodingNode& node,const EtmvpMotionField& motion,
                                               const ReferencePictureSamples& reference) {
    if(reference.stage!=ReferenceSampleStage::Filtered)throw std::runtime_error("Inter prediction requires filtered reference samples");
    if(!reference.y || !reference.u || !reference.v)throw std::invalid_argument("Missing reference component plane");
    if(!reference.y->complete() || !reference.u->complete() || !reference.v->complete())throw std::runtime_error("Reference picture samples are incomplete");
    if(reference.y->bitDepth()!=reference.u->bitDepth() || reference.y->bitDepth()!=reference.v->bitDepth())throw std::invalid_argument("Reference component bit depths differ");
    if(reference.y->bitDepth()!=8 && reference.y->bitDepth()!=10)throw std::invalid_argument("Unsupported inter prediction bit depth");
    if(reference.y->width()!=reference.u->width()*2 || reference.y->height()!=reference.u->height()*2 || reference.u->width()!=reference.v->width() || reference.u->height()!=reference.v->height())throw std::invalid_argument("ETMVP prediction currently requires 4:2:0 reference planes");
    if(!node.width || !node.height || node.width%4 || node.height%4 || node.x%4 || node.y%4 || node.x+node.width>reference.predictionWidth() || node.y+node.height>reference.predictionHeight())throw std::invalid_argument("Invalid ETMVP prediction geometry");
    if(motion.widthInScu!=node.width/4 || motion.heightInScu!=node.height/4 || motion.samples.size()!=std::size_t(motion.widthInScu)*motion.heightInScu)throw std::invalid_argument("ETMVP motion field geometry mismatch");

    InterPredictedBlock out;out.width=node.width;out.height=node.height;
    out.y.resize(std::size_t(node.width)*node.height);
    out.u.resize(std::size_t(node.width/2)*(node.height/2));out.v.resize(out.u.size());
    for(unsigned sy=0;sy<node.height;sy+=8)for(unsigned sx=0;sx<node.width;sx+=8) {
        const unsigned bw=std::min(8u,node.width-sx),bh=std::min(8u,node.height-sy);
        const auto& m=motion.at(sx/4,sy/4);
        predictSubblockWithMotion(reference, m, node.x, node.y, node.width, sx, sy, bw, bh, out);
    }
    return out;
}

inline InterPredictedBlock predictOrdinaryInterBlock(const CodingNode& node,const MotionVector& mv,
                                                    const ReferencePictureSamples& references,
                                                    unsigned refIdx=0, unsigned list=0) {
    const auto& reference=references.selected(list, refIdx);
    if(reference.stage!=ReferenceSampleStage::Filtered)throw std::runtime_error("Inter prediction requires filtered reference samples");
    if(!reference.y || !reference.u || !reference.v)throw std::invalid_argument("Missing reference component plane");
    if(!reference.y->complete() || !reference.u->complete() || !reference.v->complete())throw std::runtime_error("Reference picture samples are incomplete");
    if(reference.y->bitDepth()!=reference.u->bitDepth() || reference.y->bitDepth()!=reference.v->bitDepth())throw std::invalid_argument("Reference component bit depths differ");
    if(reference.y->bitDepth()!=8 && reference.y->bitDepth()!=10)throw std::invalid_argument("Unsupported inter prediction bit depth");

    InterPredictedBlock out;out.width=node.width;out.height=node.height;
    out.y.resize(std::size_t(node.width)*node.height);
    out.u.resize(std::size_t(node.width/2)*(node.height/2));out.v.resize(out.u.size());

    for(unsigned sy=0;sy<node.height;sy+=8)for(unsigned sx=0;sx<node.width;sx+=8) {
        const unsigned bw=std::min(8u,node.width-sx),bh=std::min(8u,node.height-sy);
        const int lumaQx=int((node.x+sx)*4)+mv.x,lumaQy=int((node.y+sy)*4)+mv.y;
        inter_prediction_detail::predictRegion(*reference.y,InterpolationComponent::Luma,lumaQx,lumaQy,bw,bh,out.y,node.width,sx,sy,out.regions[0],mv,reference.privacyLevel(),reference.resamplingScale);
        const int chromaQx=lumaQx,chromaQy=lumaQy;
        inter_prediction_detail::predictRegion(*reference.u,InterpolationComponent::Chroma,chromaQx,chromaQy,bw/2,bh/2,out.u,node.width/2,sx/2,sy/2,out.regions[1],mv,reference.privacyLevel(),reference.resamplingScale);
        inter_prediction_detail::predictRegion(*reference.v,InterpolationComponent::Chroma,chromaQx,chromaQy,bw/2,bh/2,out.v,node.width/2,sx/2,sy/2,out.regions[2],mv,reference.privacyLevel(),reference.resamplingScale);
    }
    for(auto& regions:out.regions)for(auto& region:regions) {
        region.list=list;
        region.referenceIndex=refIdx;
    }
    return out;
}

inline InterPredictedBlock predictBiInterBlock(const CodingNode& node,
                                              const MotionVector& mv0, unsigned refIdx0,
                                              const MotionVector& mv1, unsigned refIdx1,
                                              const ReferencePictureSamples& references,std::optional<unsigned> bgcIndex={}) {
    const auto pred0 = predictOrdinaryInterBlock(node, mv0, references, refIdx0, 0);
    const auto pred1 = predictOrdinaryInterBlock(node, mv1, references, refIdx1, 1);

    InterPredictedBlock out;
    out.width = node.width;
    out.height = node.height;
    out.y.resize(std::size_t(node.width) * node.height);
    out.u.resize(std::size_t(node.width / 2) * (node.height / 2));
    out.v.resize(out.u.size());

    out.bgcIndex=bgcIndex;
    const unsigned bitDepth=references.selected(0,refIdx0).y->bitDepth();
    for (std::size_t i = 0; i < out.y.size(); ++i) {
        out.y[i] = bidirectionalPredictionSample(pred0.y[i],pred1.y[i],bitDepth,bgcIndex);
    }
    for (std::size_t i = 0; i < out.u.size(); ++i) {
        out.u[i] = bidirectionalPredictionSample(pred0.u[i],pred1.u[i],bitDepth,bgcIndex);
        out.v[i] = bidirectionalPredictionSample(pred0.v[i],pred1.v[i],bitDepth,bgcIndex);
    }
    out.regions[0] = pred0.regions[0];
    out.regions[0].insert(out.regions[0].end(), pred1.regions[0].begin(), pred1.regions[0].end());
    out.regions[1] = pred0.regions[1];
    out.regions[1].insert(out.regions[1].end(), pred1.regions[1].begin(), pred1.regions[1].end());
    out.regions[2] = pred0.regions[2];
    out.regions[2].insert(out.regions[2].end(), pred1.regions[2].begin(), pred1.regions[2].end());
    return out;
}

inline InterPredictedBlock predictRcmInterBlock(const CodingNode& node, const MotionVector& mv,
                                                const MotionVector& hpmv, int precisionType,
                                                const ReferencePictureSamples& references,
                                                unsigned refIdx=0,unsigned list=0) {
    if(list>1 || (precisionType!=0 && precisionType!=1))throw std::invalid_argument("Invalid RCM prediction list/precision");
    if((list==1 && references.list1.empty()) || (list==0 && references.list0.empty() && !references.list1.empty()))
        throw std::runtime_error("RCM prediction reference list is unavailable");
    if (precisionType == 1) {
        return predictOrdinaryInterBlock(node, mv, references, refIdx,list);
    }
    const auto& reference = references.selected(list,refIdx);
    if (reference.stage != ReferenceSampleStage::Filtered) throw std::runtime_error("Inter prediction requires filtered reference samples");
    if (!reference.y || !reference.u || !reference.v) throw std::invalid_argument("Missing reference component plane");
    if (!reference.y->complete() || !reference.u->complete() || !reference.v->complete()) throw std::runtime_error("Reference picture samples are incomplete");

    InterPredictedBlock out;
    out.width = node.width; out.height = node.height;
    out.y.resize(std::size_t(node.width) * node.height);
    out.u.resize(std::size_t(node.width / 2) * (node.height / 2));
    out.v.resize(out.u.size());

    const int gmvX = int(node.x << 4) + hpmv.x;
    const int gmvY = int(node.y << 4) + hpmv.y;
    if(reference.resamplingScale) {
        for(unsigned c=0;c<3;++c) {
            auto& values=c==0?out.y:c==1?out.u:out.v;
            const auto* plane=c==0?reference.y:c==1?reference.u:reference.v;
            const unsigned w=c?node.width/2:node.width,h=c?node.height/2:node.height;
            inter_prediction_detail::predictResampledHpRegion(*plane,c?InterpolationComponent::Chroma:InterpolationComponent::Luma,gmvX,gmvY,*reference.resamplingScale,w,h,values,w,0,0,out.regions[c],hpmv,reference.privacyLevel(),true);
            out.regions[c].back().referenceIndex=refIdx;out.regions[c].back().list=list;
        }
        return out;
    }
    const int baseX = gmvX >> 4, baseY = gmvY >> 4;
    const unsigned dx = unsigned(gmvX & 15), dy = unsigned(gmvY & 15);
    out.regions[0].push_back({0, 0, node.width, node.height, baseX, baseY, dx, dy, true, hpmv});
    for (unsigned yy = 0; yy < node.height; ++yy) {
        for (unsigned xx = 0; xx < node.width; ++xx) {
            const auto sample = interpolateAffineInter(InterpolationComponent::Luma, dx, dy, reference.y->bitDepth(), [&](int ox, int oy) {
                return inter_prediction_detail::referenceSample(*reference.y, baseX + int(xx) + ox, baseY + int(yy) + oy,reference.privacyLevel());
            });
            out.y[std::size_t(yy) * node.width + xx] = sample;
        }
    }

    const int baseX_c = gmvX >> 5, baseY_c = gmvY >> 5;
    const unsigned dx_c = unsigned(gmvX & 31), dy_c = unsigned(gmvY & 31);
    const unsigned cw = node.width / 2, ch = node.height / 2;
    out.regions[1].push_back({0, 0, cw, ch, baseX_c, baseY_c, dx_c, dy_c, true, hpmv});
    out.regions[2].push_back({0, 0, cw, ch, baseX_c, baseY_c, dx_c, dy_c, true, hpmv});
    for (unsigned yy = 0; yy < ch; ++yy) {
        for (unsigned xx = 0; xx < cw; ++xx) {
            const auto sampleU = interpolateAffineInter(InterpolationComponent::Chroma, dx_c, dy_c, reference.u->bitDepth(), [&](int ox, int oy) {
                return inter_prediction_detail::referenceSample(*reference.u, baseX_c + int(xx) + ox, baseY_c + int(yy) + oy,reference.privacyLevel());
            });
            const auto sampleV = interpolateAffineInter(InterpolationComponent::Chroma, dx_c, dy_c, reference.v->bitDepth(), [&](int ox, int oy) {
                return inter_prediction_detail::referenceSample(*reference.v, baseX_c + int(xx) + ox, baseY_c + int(yy) + oy,reference.privacyLevel());
            });
            out.u[std::size_t(yy) * cw + xx] = sampleU;
            out.v[std::size_t(yy) * cw + xx] = sampleV;
        }
    }
    for (auto& regions : out.regions) for (auto& region : regions) {region.referenceIndex = refIdx;region.list=list;}
    return out;
}

inline InterPredictedBlock predictRcmBlock(const CodingNode& node,const RcmPictureParameters& parameters,
        unsigned index,bool isBSlice,int precision,const ReferencePictureSamples& references,MotionSample& motion) {
    if(index>1 || !parameters.en[index])throw std::runtime_error("Selected RCM picture slot is unavailable");
    const bool bidirectional=isBSlice && parameters.en[0] && parameters.en[1] && parameters.list[0]!=parameters.list[1];
    const unsigned first=bidirectional?0:index,last=bidirectional?1:index;
    motion=MotionSample{};
    InterPredictedBlock out;
    std::optional<unsigned> bitDepth;
    for(unsigned slot=first;slot<=last;++slot) {
        const int list=parameters.list[slot],ref=parameters.refIdx[slot];
        if(list<0 || list>1 || ref<0)throw std::runtime_error("Invalid RCM picture reference");
        const MotionVector mv{parameters.mv[slot][0],parameters.mv[slot][1]};
        const MotionVector hp{parameters.hpmv[slot][0],parameters.hpmv[slot][1]};
        auto candidate=predictRcmInterBlock(node,mv,hp,precision,references,unsigned(ref),unsigned(list));
        const auto& selected=references.selected(unsigned(list),unsigned(ref));
        if(selected.y->bitDepth()!=selected.u->bitDepth() || selected.y->bitDepth()!=selected.v->bitDepth() ||
            (bitDepth && *bitDepth!=selected.y->bitDepth()))throw std::runtime_error("RCM reference bit depths differ");
        bitDepth=selected.y->bitDepth();
        motion.refIndex[list]=ref;motion.mv[list]=mv;
        if(slot==first)out=std::move(candidate);
        else for(unsigned c=0;c<3;++c) {
            auto& destination=c==0?out.y:c==1?out.u:out.v;
            const auto& values=c==0?candidate.y:c==1?candidate.u:candidate.v;
            if(destination.size()!=values.size())throw std::runtime_error("RCM candidate geometry differs");
            for(std::size_t i=0;i<destination.size();++i)destination[i]=(destination[i]+values[i]+1)>>1;
            out.regions[c].insert(out.regions[c].end(),candidate.regions[c].begin(),candidate.regions[c].end());
        }
    }
    return out;
}

inline InterPredictedBlock predictBlockWithMotion(const CodingNode& node, const MotionSample& motion,
                                                  const ReferencePictureSamples& reference) {
    if (motion.refIndex[0] >= 0 && motion.refIndex[1] >= 0) {
        return predictBiInterBlock(node, motion.mv[0], unsigned(motion.refIndex[0]),
                                   motion.mv[1], unsigned(motion.refIndex[1]), reference,motion.bgcIndex);
    } else if (motion.refIndex[0] >= 0) {
        return predictOrdinaryInterBlock(node, motion.mv[0], reference, unsigned(motion.refIndex[0]), 0);
    } else if (motion.refIndex[1] >= 0) {
        return predictOrdinaryInterBlock(node, motion.mv[1], reference, unsigned(motion.refIndex[1]), 1);
    }
    throw std::runtime_error("predictBlockWithMotion: no valid reference index");
}

struct AwpSyntax {
    unsigned index{0};
    unsigned cand0{0};
    unsigned cand1{0};
    bool mvrFlag0{false};
    unsigned mvrIdx0{0};
    bool mvrFlag1{false};
    unsigned mvrIdx1{0};
};

template<class Adaptive, class Bypass>
inline AwpSyntax readAwpSyntax(unsigned w, unsigned h, bool isPSlice, bool awpMvrEnabled, Adaptive adaptive, Bypass bypass) {
    AwpSyntax s;
    const unsigned wLog2 = std::bit_width(w) - 1;
    const unsigned hLog2 = std::bit_width(h) - 1;
    static constexpr unsigned bawpNum[4][4] = {
        { 6, 12, 22, 22 },
        { 12, 18, 24, 24 },
        { 21, 25, 27, 27 },
        { 22, 24, 27, 28 }
    };

    bool useMode1 = false;
    if (!isPSlice && awpMvrEnabled) {
        s.mvrFlag0 = adaptive(445, "awp_mvr_cand_flag0");
        if (s.mvrFlag0) {
            unsigned step = 0;
            if (!adaptive(446, "awp_mvr_cand_step0")) {
                step = 1;
                while (step < 4 && !bypass("awp_mvr_cand_step0")) ++step;
            }
            unsigned dir = (adaptive(447, "awp_mvr_cand_dir0") ? 2 : 0) + (adaptive(448, "awp_mvr_cand_dir0") ? 1 : 0);
            s.mvrIdx0 = step * 4 + dir;
        }
        s.mvrFlag1 = adaptive(445, "awp_mvr_cand_flag1");
        if (s.mvrFlag1) {
            unsigned step = 0;
            if (!adaptive(446, "awp_mvr_cand_step1")) {
                step = 1;
                while (step < 4 && !bypass("awp_mvr_cand_step1")) ++step;
            }
            unsigned dir = (adaptive(447, "awp_mvr_cand_dir1") ? 2 : 0) + (adaptive(448, "awp_mvr_cand_dir1") ? 1 : 0);
            s.mvrIdx1 = step * 4 + dir;
        }
        if (!s.mvrFlag0 && !s.mvrFlag1) {
            useMode1 = false;
        } else if (s.mvrFlag0 && s.mvrFlag1) {
            useMode1 = (s.mvrIdx0 != s.mvrIdx1);
        } else {
            useMode1 = true;
        }
    }

    unsigned modeNum = isPSlice ? bawpNum[wLog2 - 3][hLog2 - 3] : 56;
    if (modeNum > 1) {
        unsigned thresh = std::bit_width(modeNum) - 1;
        unsigned val = 1u << thresh;
        unsigned b = modeNum - val;
        unsigned sym = 0;
        for (unsigned i = 0; i < thresh; ++i) {
            sym = (sym << 1) | (bypass("awp_index") ? 1u : 0u);
        }
        if (sym >= val - b) {
            unsigned alt = bypass("awp_index") ? 1u : 0u;
            sym = (sym << 1) + alt - (val - b);
        }
        s.index = sym;
    } else {
        s.index = 0;
    }

    if (!useMode1) {
        unsigned mergeCand0 = 0;
        if (!adaptive(441, "awp_cand_index0")) {
            unsigned val = 0;
            while (val < 3 && !bypass("awp_cand_index0")) ++val;
            mergeCand0 = val + 1;
        }

        unsigned mergeCand1 = 0;
        if (!adaptive(443, "awp_cand_index1")) {
            unsigned val = 0;
            while (val < 2 && !bypass("awp_cand_index1")) ++val;
            mergeCand1 = val + 1;
        }
        mergeCand1 += (mergeCand1 >= mergeCand0 ? 1 : 0);

        s.cand0 = mergeCand1;
        s.cand1 = mergeCand0;
    } else {
        unsigned mergeCand0 = 0;
        if (!adaptive(441, "awp_cand_index0")) {
            unsigned val = 0;
            while (val < 3 && !bypass("awp_cand_index0")) ++val;
            mergeCand0 = val + 1;
        }

        unsigned mergeCand1 = 0;
        if (!adaptive(442, "awp_cand_index1")) {
            unsigned val = 0;
            while (val < 3 && !bypass("awp_cand_index1")) ++val;
            mergeCand1 = val + 1;
        }

        s.cand0 = mergeCand1;
        s.cand1 = mergeCand0;
    }
    return s;
}

inline MotionSample applyAwpMvr(const MotionSample& base, unsigned mvrIdx) {
    MotionSample res = base;
    const int list = (res.refIndex[0] >= 0) ? 0 : 1;
    static constexpr int ref_mvd_cands[5] = { 1, 2, 4, 8, 16 };
    const unsigned step = mvrIdx / 4;
    const unsigned dir = mvrIdx % 4;
    const int mvd = (step < 5) ? ref_mvd_cands[step] : 1;
    int dx = 0, dy = 0;
    if (dir == 0) dx = mvd;
    else if (dir == 1) dx = -mvd;
    else if (dir == 2) dy = mvd;
    else if (dir == 3) dy = -mvd;
    res.mv[list].x = std::clamp(res.mv[list].x + dx, -32768, 32767);
    res.mv[list].y = std::clamp(res.mv[list].y + dy, -32768, 32767);
    return res;
}

struct AwpParameters {
    int angle_idx{0};
    int angle_area{0};
    int step_idx{0};
    int delta_pos_w{0};
    int delta_pos_h{0};
    int valid_length_w{0};
    int valid_length_h{0};
    int temp_w{0};
    int temp_h{0};
    int first_pos_pixel{0};
    int first_pos_scu{0};
};

inline AwpParameters getAwpParameters(unsigned cu_width, unsigned cu_height, unsigned awp_idx, bool is_p_slice, bool refine=false) {
    AwpParameters p;
    static constexpr uint8_t com_tbl_bawp_mode[4][4][28] = {
        { { 8, 13, 14, 15, 16, 22,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0, },
          { 4,  5,  6, 12, 13, 14, 15, 18, 20, 21, 22, 24,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0, },
          { 0,  1,  2,  4,  5,  6,  8,  9, 10, 12, 13, 14, 15, 16, 17, 18, 20, 21, 22, 24, 25, 26,  0,  0,  0,  0,  0,  0, },
          { 0,  1,  2,  4,  5,  6,  8,  9, 10, 12, 13, 14, 15, 16, 17, 18, 20, 21, 22, 24, 25, 26,  0,  0,  0,  0,  0,  0, }, },
        { { 3,  4,  6, 12, 13, 14, 15, 18, 20, 24, 26, 27,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0, },
          { 2,  3,  4,  5,  6,  8, 12, 13, 14, 15, 16, 18, 20, 21, 22, 24, 26, 27,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0, },
          { 0,  1,  2,  3,  4,  5,  6,  8,  9, 10, 12, 13, 14, 15, 16, 17, 18, 20, 21, 22, 24, 25, 26, 27,  0,  0,  0,  0, },
          { 0,  1,  2,  3,  4,  5,  6,  8,  9, 10, 12, 13, 14, 15, 16, 17, 18, 20, 21, 22, 24, 25, 26, 27,  0,  0,  0,  0, }, },
        { { 0,  2,  3,  4,  6,  7,  8, 10, 11, 12, 13, 14, 15, 16, 18, 19, 20, 22, 24, 26, 27,  0,  0,  0,  0,  0,  0,  0, },
          { 0,  1,  2,  3,  4,  6,  7,  8, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 24, 25, 26, 27,  0,  0,  0, },
          { 0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 24, 25, 26, 27,  0, },
          { 0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 24, 25, 26, 27,  0, }, },
        { { 0,  2,  3,  4,  6,  7,  8, 10, 11, 12, 13, 14, 15, 16, 18, 19, 20, 22, 23, 24, 26, 27,  0,  0,  0,  0,  0,  0, },
          { 0,  1,  2,  3,  4,  6,  7,  8, 10, 11, 12, 13, 14, 15, 16, 18, 19, 20, 22, 23, 24, 25, 26, 27,  0,  0,  0,  0, },
          { 0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 26, 27,  0, },
          { 0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, }, },
    };
    unsigned wLog2 = std::bit_width(cu_width) - 1;
    unsigned hLog2 = std::bit_width(cu_height) - 1;
    int real_idx = is_p_slice ? (com_tbl_bawp_mode[wLog2 - 3][hLog2 - 3][std::min(awp_idx, 27u)] << 1) : int(awp_idx);
    p.step_idx = (real_idx / 8) - 3;
    int mod_angle_num = real_idx % 8;
    p.angle_idx = mod_angle_num % 2;
    if (mod_angle_num == 2) p.angle_idx = 7;
    else if (mod_angle_num == 6) p.angle_idx = 8;
    p.angle_area = mod_angle_num >> 1;

    p.valid_length_w = (int(cu_width) + (int(cu_height) >> p.angle_idx)) << 1;
    p.valid_length_h = (int(cu_height) + (int(cu_width) >> p.angle_idx)) << 1;
    p.delta_pos_w = (p.valid_length_w >> 3) - 1; if (p.delta_pos_w == 0) p.delta_pos_w = 1; p.delta_pos_w *= p.step_idx;
    p.delta_pos_h = (p.valid_length_h >> 3) - 1; if (p.delta_pos_h == 0) p.delta_pos_h = 1; p.delta_pos_h *= p.step_idx;
    p.temp_w = (int(cu_height) << 1) >> p.angle_idx;
    p.temp_h = (int(cu_width) << 1) >> p.angle_idx;

    switch (p.angle_area) {
    case 0:
        p.first_pos_pixel = (p.valid_length_h >> 1) - 3 + p.delta_pos_h;
        p.first_pos_scu = (p.valid_length_h >> 1) - 2 + p.delta_pos_h;
        break;
    case 1:
        p.first_pos_pixel = (p.valid_length_h >> 1) - 1 + p.delta_pos_h;
        p.first_pos_scu = (p.valid_length_h >> 1) + p.delta_pos_h - p.temp_h;
        break;
    case 2:
        p.first_pos_pixel = (p.valid_length_w >> 1) - 1 + p.delta_pos_w;
        p.first_pos_scu = (p.valid_length_w >> 1) + p.delta_pos_w - p.temp_w;
        break;
    case 3:
    default:
        p.first_pos_pixel = (p.valid_length_w >> 1) - 3 + p.delta_pos_w;
        p.first_pos_scu = (p.valid_length_w >> 1) - 2 + p.delta_pos_w;
        break;
    }
    // B AWP without refinement has a wider blend ramp. The SCU decision
    // threshold used for publishing motion is independent of this pixel ramp.
    if(!is_p_slice && !refine)p.first_pos_pixel-=3;
    return p;
}

inline void calculateAwpWeights(unsigned cu_width, unsigned cu_height, unsigned awp_idx, bool is_p_slice,
                                std::vector<uint8_t>& w0Y, std::vector<uint8_t>& w1Y,
                                std::vector<uint8_t>& w0UV, std::vector<uint8_t>& w1UV, bool refine=false) {
    const auto p = getAwpParameters(cu_width, cu_height, awp_idx, is_p_slice,refine);

    for (unsigned y = 0; y < cu_height; ++y) {
        for (unsigned x = 0; x < cu_width; ++x) {
            int x_c = is_p_slice ? (((int(x) >> 2) << 2) + 2) : int(x);
            int y_c = is_p_slice ? (((int(y) >> 2) << 2) + 2) : int(y);
            int idx = 0;
            switch (p.angle_area) {
            case 0: idx = (y_c << 1) + ((x_c << 1) >> p.angle_idx); break;
            case 1: idx = (y_c << 1) - ((x_c << 1) >> p.angle_idx) + p.temp_h; break;
            case 2: idx = (x_c << 1) - ((y_c << 1) >> p.angle_idx) + p.temp_w; break;
            case 3: default: idx = (x_c << 1) + ((y_c << 1) >> p.angle_idx); break;
            }
            int w0 = std::clamp((idx - p.first_pos_pixel) * (is_p_slice?8:refine?4:1), 0, 8);
            w0Y[y * cu_width + x] = uint8_t(w0);
            w1Y[y * cu_width + x] = uint8_t(8 - w0);
        }
    }

    for (unsigned y = 0; y < cu_height / 2; ++y) {
        for (unsigned x = 0; x < cu_width / 2; ++x) {
            // P-picture BAWP shares one chroma weight across each 4x4
            // chroma region (8x8 luma), rather than resampling every pixel.
            const unsigned weightX=is_p_slice?(x/4)*8:x*2;
            const unsigned weightY=is_p_slice?(y/4)*8:y*2;
            uint8_t w0 = w0Y[weightY * cu_width + weightX];
            w0UV[y * (cu_width / 2) + x] = w0;
            w1UV[y * (cu_width / 2) + x] = 8 - w0;
        }
    }
}

// Weight applied to candidate 0 at one luma sample. Recomputes the normative
// weight field from the parsed AWP parameters; display-only, never used for
// prediction itself.
inline unsigned awpWeightAt(unsigned cuWidth,unsigned cuHeight,unsigned awpIndex,
                            bool isPSlice,bool refine,unsigned x,unsigned y) {
    if(!cuWidth || !cuHeight || x>=cuWidth || y>=cuHeight)return 0;
    std::vector<uint8_t> w0Y(std::size_t(cuWidth)*cuHeight),w1Y(w0Y.size());
    std::vector<uint8_t> w0UV(std::size_t(cuWidth/2)*(cuHeight/2)),w1UV(w0UV.size());
    calculateAwpWeights(cuWidth,cuHeight,awpIndex,isPSlice,w0Y,w1Y,w0UV,w1UV,refine);
    return w0Y[std::size_t(y)*cuWidth+x];
}

inline InterPredictedBlock predictAwpPBlock(const CodingNode& node, const MotionSample& m0, const MotionSample& m1,
                                            unsigned awpIndex, bool isPSlice,
                                            const ReferencePictureSamples& reference, bool refine=false) {
    auto candidate0=m0,candidate1=m1;
    candidate0.bgcIndex.reset();candidate1.bgcIndex.reset();
    const auto pred0 = predictBlockWithMotion(node, candidate0, reference);
    const auto pred1 = predictBlockWithMotion(node, candidate1, reference);

    std::vector<uint8_t> w0Y(node.width * node.height), w1Y(node.width * node.height);
    std::vector<uint8_t> w0UV((node.width / 2) * (node.height / 2)), w1UV((node.width / 2) * (node.height / 2));
    calculateAwpWeights(node.width, node.height, awpIndex, isPSlice, w0Y, w1Y, w0UV, w1UV,refine);

    InterPredictedBlock out;
    out.width = node.width;
    out.height = node.height;
    out.y.resize(pred0.y.size());
    out.u.resize(pred0.u.size());
    out.v.resize(pred0.v.size());

    for (std::size_t i = 0; i < out.y.size(); ++i) {
        out.y[i] = unsigned((int(pred0.y[i]) * w0Y[i] + int(pred1.y[i]) * w1Y[i] + 4) >> 3);
    }
    for (std::size_t i = 0; i < out.u.size(); ++i) {
        out.u[i] = unsigned((int(pred0.u[i]) * w0UV[i] + int(pred1.u[i]) * w1UV[i] + 4) >> 3);
        out.v[i] = unsigned((int(pred0.v[i]) * w0UV[i] + int(pred1.v[i]) * w1UV[i] + 4) >> 3);
    }
    out.regions = pred0.regions;
    out.awp=AwpPredictionInfo{awpIndex,isPSlice,{pred0.regions,pred1.regions},refine};
    return out;
}

inline EtmvpMotionField deriveAwpMotionField(const CodingNode& node, const MotionSample& cand0, const MotionSample& cand1,
                                            unsigned awp_idx, bool is_p_slice) {
    const auto p = getAwpParameters(node.width, node.height, awp_idx, is_p_slice);
    EtmvpMotionField field;
    field.widthInScu = node.width / 4;
    field.heightInScu = node.height / 4;
    field.samples.resize(std::size_t(field.widthInScu) * field.heightInScu);

    for (unsigned h_sch = 0; h_sch < field.heightInScu; ++h_sch) {
        for (unsigned w_sch = 0; w_sch < field.widthInScu; ++w_sch) {
            int pos_x = (int(w_sch) << 2) + 2;
            int pos_y = (int(h_sch) << 2) + 2;
            bool use_cand0 = false;
            switch (p.angle_area) {
            case 0: use_cand0 = (((pos_y << 1) + ((pos_x << 1) >> p.angle_idx)) >= p.first_pos_scu); break;
            case 1: use_cand0 = (((pos_y << 1) - ((pos_x << 1) >> p.angle_idx)) >= p.first_pos_scu); break;
            case 2: use_cand0 = (((pos_x << 1) - ((pos_y << 1) >> p.angle_idx)) >= p.first_pos_scu); break;
            case 3: default: use_cand0 = (((pos_x << 1) + ((pos_y << 1) >> p.angle_idx)) >= p.first_pos_scu); break;
            }
            field.samples[h_sch * field.widthInScu + w_sch] = use_cand0 ? cand0 : cand1;
        }
    }
    return field;
}

inline std::vector<MotionSample> deriveAwpBaseCandidates(
    const CodingNode& node, const SpatialMotionMap& spatial,
    const std::optional<MotionSample>& colocated,
    unsigned picWidth, unsigned picHeight,
    const ReferencePictureSamples* reference = nullptr,
    std::vector<unsigned>* origins = nullptr) {

    std::vector<MotionSample> candidates;
    auto sameMotion = [&](const MotionSample& a, const MotionSample& b) {
        int listA = (a.refIndex[0] >= 0) ? 0 : 1;
        int listB = (b.refIndex[0] >= 0) ? 0 : 1;
        if (reference) {
            // CModel compares reference identity including its Library flag.
            // A Library's consumer-relative motion ptr can equal a different
            // ordinary picture's POC; that scaling context is not its identity.
            const auto& first=reference->selected(unsigned(listA),unsigned(a.refIndex[listA]));
            const auto& second=reference->selected(unsigned(listB),unsigned(b.refIndex[listB]));
            if(!first.y || !second.y || first.y!=second.y)return false;
        } else {
            if (listA != listB || a.refIndex[listA] != b.refIndex[listB]) return false;
        }
        return a.mv[listA] == b.mv[listB];
    };

    auto addUnique = [&](const MotionSample& m, unsigned origin) {
        for (const auto& c : candidates) {
            if (sameMotion(c, m)) return;
        }
        candidates.push_back(m);
        if (origins) origins->push_back(origin);
    };

    if (colocated && (colocated->refIndex[0] >= 0 || colocated->refIndex[1] >= 0)) {
        int list = 0;
        if (colocated->refIndex[0] >= 0 && colocated->refIndex[1] >= 0) {
            list = 0;
        } else if (colocated->refIndex[0] >= 0) {
            list = 0;
        } else {
            list = 1;
        }
        MotionSample uniCand;
        if (list == 0) {
            uniCand.refIndex = { colocated->refIndex[0], -1 };
            uniCand.mv[0] = colocated->mv[0];
            uniCand.mv[1] = { 0, 0 };
        } else {
            uniCand.refIndex = { -1, colocated->refIndex[1] };
            uniCand.mv[0] = { 0, 0 };
            uniCand.mv[1] = colocated->mv[1];
        }
        addUnique(uniCand, 0);
    } else {
        MotionSample temporalZero;
        temporalZero.refIndex = { 0, -1 };
        temporalZero.mv[0] = { 0, 0 };
        temporalZero.mv[1] = { 0, 0 };
        addUnique(temporalZero, 0);
    }

    const std::array<std::pair<int, int>, 6> spPositions = {{
        { int(node.x) - 1, int(node.y + node.height) - 4 }, // F
        { int(node.x + node.width) - 4, int(node.y) - 1 },   // G
        { int(node.x + node.width), int(node.y) - 1 },       // C
        { int(node.x) - 1, int(node.y) },                    // A
        { int(node.x), int(node.y) - 1 },                    // B
        { int(node.x) - 1, int(node.y) - 1 }                 // D
    }};

    for (std::size_t sp = 0; sp < 6 && candidates.size() < 5; ++sp) {
        int x = spPositions[sp].first;
        int y = spPositions[sp].second;
        if (sp == 2 && unsigned(x) >= picWidth) continue;
        const auto sample = spatial.at(x, y);
        if (sample && (sample->refIndex[0] >= 0 || sample->refIndex[1] >= 0)) {
            const unsigned i = unsigned(sp + 1);
            int list = 0;
            if (sample->refIndex[0] >= 0 && sample->refIndex[1] >= 0) {
                list = int(i % 2);
            } else if (sample->refIndex[0] >= 0) {
                list = 0;
            } else {
                list = 1;
            }
            MotionSample uniCand;
            if (list == 0) {
                uniCand.refIndex = { sample->refIndex[0], -1 };
                uniCand.mv[0] = sample->mv[0];
                uniCand.mv[1] = { 0, 0 };
            } else {
                uniCand.refIndex = { -1, sample->refIndex[1] };
                uniCand.mv[0] = { 0, 0 };
                uniCand.mv[1] = sample->mv[1];
            }
            addUnique(uniCand, unsigned(sp + 1));
        }
    }

    if (candidates.empty()) {
        MotionSample zero;
        zero.refIndex[0] = 0;
        zero.refIndex[1] = -1;
        candidates.push_back(zero);
    }

    const int cand0List = (candidates[0].refIndex[0] >= 0) ? 0 : 1;
    for (int loop = 0; loop < 4 && candidates.size() < 5; ++loop) {
        MotionSample cand = candidates[0];
        int axis = (loop == 0 || loop == 2) ? 0 : 1;
        int scale_factor = (loop < 2) ? 1 : -1;
        int temp_val = std::abs(axis == 0 ? cand.mv[cand0List].x : cand.mv[cand0List].y);
        bool sign = (axis == 0 ? cand.mv[cand0List].x : cand.mv[cand0List].y) < 0;
        int result_val = temp_val < 8 ? 8 : (temp_val <= 64 ? ((temp_val * (4 + scale_factor) + 2) >> 2) : (temp_val <= 128 ? ((temp_val * (8 + scale_factor) + 4) >> 3) : ((temp_val * (32 + scale_factor) + 16) >> 5)));
        if (sign) result_val = -result_val;
        if (loop > 1 && temp_val < 8) result_val = -result_val;
        result_val = std::clamp(result_val, -32768, 32767);
        if (axis == 0) cand.mv[cand0List].x = result_val;
        else cand.mv[cand0List].y = result_val;
        candidates.push_back(cand);
        if (origins) origins->push_back(7);
    }

    return candidates;
}

inline std::vector<MotionSample> deriveUmveBaseCandidates(
    const CodingNode& node, const SpatialMotionMap& spatial,
    const std::optional<MotionSample>& colocated) {

    std::vector<MotionSample> candidates;
    auto sameMotion = [](const MotionSample& a, const MotionSample& b) {
        return a.refIndex[0] == b.refIndex[0] && a.refIndex[1] == b.refIndex[1] &&
               a.mv[0] == b.mv[0] && a.mv[1] == b.mv[1];
    };

    const std::array<std::pair<int, int>, 5> positions = {{
        { int(node.x) - 1, int(node.y + node.height) - 4 }, // F
        { int(node.x + node.width) - 4, int(node.y) - 1 },   // G
        { int(node.x + node.width), int(node.y) - 1 },       // C
        { int(node.x) - 1, int(node.y) },                    // A
        { int(node.x) - 1, int(node.y) - 1 }                 // D
    }};

    for (std::size_t i = 0; i < 5 && candidates.size() < 2; ++i) {
        const auto sample = spatial.at(positions[i].first, positions[i].second);
        if (sample && (sample->refIndex[0] >= 0 || sample->refIndex[1] >= 0)) {
            bool duplicate = false;
            for (const auto& c : candidates) {
                if (sameMotion(c, *sample)) { duplicate = true; break; }
            }
            if (!duplicate) candidates.push_back(*sample);
        }
    }

    if (candidates.size() < 2 && colocated && (colocated->refIndex[0] >= 0 || colocated->refIndex[1] >= 0)) {
        bool duplicate = false;
        for (const auto& c : candidates) {
            if (sameMotion(c, *colocated)) { duplicate = true; break; }
        }
        if (!duplicate) candidates.push_back(*colocated);
    }

    while (candidates.size() < 2) {
        MotionSample zero;
        zero.refIndex[0] = 0;
        zero.refIndex[1] = -1;
        candidates.push_back(zero);
    }

    return candidates;
}

struct HmvpTable {
    std::vector<MotionSample> table;
    unsigned capacity{8};
    void clear() { table.clear(); }
    void update(const MotionSample& m) {
        if (!capacity || !m.anyReference()) return;
        for (auto it = table.begin(); it != table.end(); ++it) {
            if (*it == m) {
                table.erase(it);
                break;
            }
        }
        while (table.size() >= capacity) {
            table.erase(table.begin());
        }
        table.push_back(m);
    }
};

struct MvapCandidateInfo {
    bool enabled{false};
    std::vector<int> validModes; // 0..4: HORIZONTAL, VERTICAL, HORIZONTAL_UP, HORIZONTAL_DOWN, VERTICAL_RIGHT
    std::vector<MotionSample> neighborMotions;
};

inline MvapCandidateInfo deriveMvapInfo(const CodingNode& node, const SpatialMotionMap& spatial, unsigned picWidth, unsigned picHeight) {
    MvapCandidateInfo info;
    if (node.width < 8 || node.height < 8 || (node.width == 8 && node.height == 8)) {
        return info;
    }

    const int cu_width_in_scu = int(node.width) / 4;
    const int cu_height_in_scu = int(node.height) / 4;
    const int x_scu = int(node.x) / 4;
    const int y_scu = int(node.y) / 4;
    const int pic_width_in_scu = int(picWidth) / 4;
    const int pic_height_in_scu = int(picHeight) / 4;

    const int total_neighbors = cu_width_in_scu * 2 + cu_height_in_scu * 2 + 1;
    info.neighborMotions.resize(total_neighbors);
    for (auto& m : info.neighborMotions) {
        m.refIndex[0] = -1;
        m.refIndex[1] = -1;
        m.mv[0] = {0, 0};
        m.mv[1] = {0, 0};
    }

    // copy_available_motions:
    // 1. Left column:
    if (x_scu > 0) {
        for (int i = 0, j = cu_width_in_scu + cu_height_in_scu - 1; i < cu_width_in_scu + cu_height_in_scu; ++i, --j) {
            if (y_scu + j < pic_height_in_scu) {
                const auto s = spatial.at((x_scu - 1) * 4, (y_scu + j) * 4);
                if (s && (s->refIndex[0] >= 0 || s->refIndex[1] >= 0)) {
                    info.neighborMotions[i] = *s;
                }
            }
        }
    }

    // 2. Top-left corner:
    if (x_scu > 0 && y_scu > 0) {
        const auto s = spatial.at((x_scu - 1) * 4, (y_scu - 1) * 4);
        if (s && (s->refIndex[0] >= 0 || s->refIndex[1] >= 0)) {
            info.neighborMotions[cu_width_in_scu + cu_height_in_scu] = *s;
        }
    }

    // 3. Top row:
    if (y_scu > 0) {
        for (int i = cu_width_in_scu + cu_height_in_scu + 1, j = 0; i < total_neighbors; ++i, ++j) {
            if (x_scu + j < pic_width_in_scu) {
                const auto s = spatial.at((x_scu + j) * 4, (y_scu - 1) * 4);
                if (s && (s->refIndex[0] >= 0 || s->refIndex[1] >= 0)) {
                    info.neighborMotions[i] = *s;
                }
            }
        }
    }

    auto sameNeighborMotion = [](const MotionSample& m1, const MotionSample& m2) {
        if ((m1.refIndex[0] < 0 && m1.refIndex[1] < 0) || (m2.refIndex[0] < 0 && m2.refIndex[1] < 0)) return true;
        if (m1.refIndex[0] != m2.refIndex[0]) return false;
        if (m1.refIndex[0] >= 0 && (m1.mv[0].x != m2.mv[0].x || m1.mv[0].y != m2.mv[0].y)) return false;
        if (m1.refIndex[1] != m2.refIndex[1]) return false;
        if (m1.refIndex[1] >= 0 && (m1.mv[1].x != m2.mv[1].x || m1.mv[1].y != m2.mv[1].y)) return false;
        return true;
    };

    int mvap_type[5] = {0};
    int prunning_stride[5] = {0};
    mvap_type[0] = mvap_type[3] = (x_scu > 0) ? 1 : 0; // HORIZONTAL, HORIZONTAL_DOWN
    mvap_type[1] = mvap_type[4] = (y_scu > 0) ? 1 : 0; // VERTICAL, VERTICAL_RIGHT
    mvap_type[2] = (x_scu > 0 && y_scu > 0) ? 1 : 0;   // HORIZONTAL_UP

    prunning_stride[1] = prunning_stride[3] = (node.width >> 3);
    prunning_stride[0] = prunning_stride[4] = (node.height >> 3);

    int diff_flag = 0;
    int stride = prunning_stride[0];
    const int left_scu_num = (cu_height_in_scu / prunning_stride[0]) + (cu_width_in_scu / prunning_stride[3]);

    if (mvap_type[0]) {
        for (int idx = (cu_width_in_scu + cu_height_in_scu - 1), i = 0; idx >= prunning_stride[3]; idx -= stride, ++i) {
            if (idx < cu_width_in_scu) {
                stride = prunning_stride[3];
            }
            if (!sameNeighborMotion(info.neighborMotions[idx], info.neighborMotions[idx - stride])) {
                diff_flag |= (1 << (left_scu_num - 2 - i));
            }
        }
    }

    stride = prunning_stride[1];
    if (mvap_type[1]) {
        for (int idx = (cu_width_in_scu + cu_height_in_scu + 1), i = 0; idx <= (2 * (cu_width_in_scu + cu_height_in_scu) - prunning_stride[4]); idx += stride, ++i) {
            if (idx > (2 * cu_width_in_scu + cu_height_in_scu)) {
                stride = prunning_stride[4];
            }
            if (!sameNeighborMotion(info.neighborMotions[idx], info.neighborMotions[idx + stride])) {
                diff_flag |= (1 << (left_scu_num + 1 + i));
            }
        }
    }

    if (mvap_type[2]) {
        if (!sameNeighborMotion(info.neighborMotions[cu_width_in_scu + cu_height_in_scu - 1], info.neighborMotions[cu_width_in_scu + cu_height_in_scu])) {
            diff_flag |= (1 << (left_scu_num - 1));
        }
        if (!sameNeighborMotion(info.neighborMotions[cu_width_in_scu + cu_height_in_scu + 1], info.neighborMotions[cu_width_in_scu + cu_height_in_scu])) {
            diff_flag |= (1 << left_scu_num);
        }
    }

    auto haveDiffMotion = [&](int list_idx) -> bool {
        int right_bit = 0, left_bit = 0;
        switch (list_idx) {
        case 0: // HORIZONTAL
            right_bit = (cu_width_in_scu / prunning_stride[3]);
            left_bit = 32 - (cu_height_in_scu / prunning_stride[0] - 1);
            break;
        case 1: // VERTICAL
            right_bit = (cu_width_in_scu / prunning_stride[3]) + (cu_height_in_scu / prunning_stride[0]) + 1;
            left_bit = 32 - (cu_width_in_scu / prunning_stride[1] - 1);
            break;
        case 2: // HORIZONTAL_UP
            right_bit = (cu_width_in_scu / prunning_stride[3]) + 1;
            left_bit = 32 - ((cu_height_in_scu / prunning_stride[0]) + (cu_width_in_scu / prunning_stride[1]) - 2);
            break;
        case 3: // HORIZONTAL_DOWN
            right_bit = 0;
            left_bit = 32 - ((cu_height_in_scu / prunning_stride[0]) + (cu_width_in_scu / prunning_stride[3]) - 2);
            break;
        case 4: // VERTICAL_RIGHT
            right_bit = (cu_width_in_scu / prunning_stride[3]) + (cu_height_in_scu / prunning_stride[0]) + 2;
            left_bit = 32 - ((cu_width_in_scu / prunning_stride[1]) + (cu_height_in_scu / prunning_stride[4]) - 2);
            break;
        }
        uint32_t temp_flag = (uint32_t(diff_flag) >> right_bit) << left_bit;
        return temp_flag != 0;
    };

    for (int idx = 0; idx < 5; ++idx) {
        if (mvap_type[idx]) {
            if (haveDiffMotion(idx)) {
                info.validModes.push_back(idx);
            }
        }
    }

    info.enabled = !info.validModes.empty();
    if (!info.enabled) {
        return info;
    }

    // fill_neighbor_motions only when valid modes exist:
    int first_available_index = -1;
    bool first_available = true;

    // 1. Left column:
    if (x_scu > 0) {
        for (int i = 0; i < cu_width_in_scu + cu_height_in_scu; ++i) {
            if (info.neighborMotions[i].refIndex[0] >= 0 || info.neighborMotions[i].refIndex[1] >= 0) {
                if (first_available) {
                    first_available_index = i;
                    first_available = false;
                }
            } else if (first_available_index != -1) {
                info.neighborMotions[i] = info.neighborMotions[i - 1];
            } else {
                info.neighborMotions[i].refIndex[0] = 0;
                info.neighborMotions[i].refIndex[1] = -1;
                info.neighborMotions[i].mv[0] = {0, 0};
                info.neighborMotions[i].mv[1] = {0, 0};
                first_available_index = i;
            }
        }
    }

    // 2. Top-left corner:
    if (x_scu > 0 && y_scu > 0) {
        const int idx = cu_width_in_scu + cu_height_in_scu;
        if (info.neighborMotions[idx].refIndex[0] >= 0 || info.neighborMotions[idx].refIndex[1] >= 0) {
            if (first_available) {
                first_available_index = idx;
                first_available = false;
            }
        } else if (first_available_index != -1) {
            info.neighborMotions[idx] = info.neighborMotions[idx - 1];
        } else {
            info.neighborMotions[idx].refIndex[0] = 0;
            info.neighborMotions[idx].refIndex[1] = -1;
            info.neighborMotions[idx].mv[0] = {0, 0};
            info.neighborMotions[idx].mv[1] = {0, 0};
            first_available_index = idx;
        }
    }

    // 3. Top row:
    if (y_scu > 0) {
        for (int i = cu_width_in_scu + cu_height_in_scu + 1; i < total_neighbors; ++i) {
            if (info.neighborMotions[i].refIndex[0] >= 0 || info.neighborMotions[i].refIndex[1] >= 0) {
                if (first_available) {
                    first_available_index = i;
                    first_available = false;
                }
            } else if (first_available_index != -1) {
                info.neighborMotions[i] = info.neighborMotions[i - 1];
            } else {
                info.neighborMotions[i].refIndex[0] = 0;
                info.neighborMotions[i].refIndex[1] = -1;
                info.neighborMotions[i].mv[0] = {0, 0};
                info.neighborMotions[i].mv[1] = {0, 0};
                first_available_index = i;
            }
        }
    }

    return info;
}

inline MotionSample getMvapSubblockMotion(int cu_width_in_scu, int cu_height_in_scu, int mvapMode, int w, int h, const std::vector<MotionSample>& neighborMotions) {
    int neighborIdx = 0;
    switch (mvapMode) {
    case 0: // HORIZONTAL
        neighborIdx = cu_width_in_scu + cu_height_in_scu - 1 - 2 * (h >> 1);
        break;
    case 1: // VERTICAL
        neighborIdx = cu_width_in_scu + cu_height_in_scu + 1 + 2 * (w >> 1);
        break;
    case 2: // HORIZONTAL_UP
        neighborIdx = cu_width_in_scu + cu_height_in_scu - 2 * (h >> 1) + 2 * (w >> 1);
        break;
    case 3: // HORIZONTAL_DOWN
        neighborIdx = cu_width_in_scu + cu_height_in_scu - 2 * (h >> 1) - 2 * (w >> 1) - 3;
        break;
    case 4: // VERTICAL_RIGHT
        neighborIdx = cu_width_in_scu + cu_height_in_scu + 2 * (h >> 1) + 2 * (w >> 1) + 3;
        break;
    }
    if (neighborIdx >= 0 && neighborIdx < int(neighborMotions.size())) {
        return neighborMotions[neighborIdx];
    }
    return MotionSample{};
}

inline MotionVector deriveInterMvp(const CodingNode& node, unsigned list, int refIdx, unsigned amvr, const SpatialMotionMap& map, const ReferencePictureSamples* references,OrdinaryMvpDerivation* derivation=nullptr);

inline std::vector<MotionSample> deriveSkipCandidates(
    const CodingNode& node, const SpatialMotionMap& spatial,
    const std::optional<MotionSample>& colocated,
    const HmvpTable& hmvpTable, unsigned numHmvp,
    const MvapCandidateInfo& mvapInfo = {},
    bool isPSlice = true,
    const ReferencePictureSamples* references = nullptr,
    bool sbtmvpEnabled = true) {

    // Traditional skip candidates: 4 slots
    // 0: TMVP (colocated)
    // 1: BI (invalid in P slice)
    // 2: L1 (invalid in P slice)
    // 3: Spatial L0
    std::vector<MotionSample> candidates(4);

    if (colocated && (colocated->valid(0) || colocated->valid(1))) {
        candidates[0] = *colocated;
    } else {
        if (isPSlice) {
            candidates[0].refIndex[0] = 0;
            candidates[0].refIndex[1] = -1;
            candidates[0].mv[0] = {0, 0};
            candidates[0].mv[1] = {0, 0};
        } else {
            // For B-slice: fallback to spatial MVP default for L0 and L1
            candidates[0].refIndex[0] = 0;
            candidates[0].refIndex[1] = 0;
            candidates[0].mv[0] = deriveInterMvp(node, 0, 0, 0, spatial, references);
            candidates[0].mv[1] = deriveInterMvp(node, 1, 0, 0, spatial, references);
        }
    }

    const std::array<std::pair<int, int>, 6> spPositions = {{
        { int(node.x) - 1, int(node.y + node.height) - 4 }, // F: left-below inside
        { int(node.x + node.width) - 4, int(node.y) - 1 },  // G: above-right inside
        { int(node.x + node.width), int(node.y) - 1 },      // C: above-right outside
        { int(node.x) - 1, int(node.y) },                   // A: left
        { int(node.x), int(node.y) - 1 },                   // B: above
        { int(node.x) - 1, int(node.y) - 1 }                // D: above-left
    }};

    if (isPSlice) {
        // Slots 1 and 2 are invalid for P slices
        candidates[1].refIndex[0] = -1;
        candidates[1].refIndex[1] = -1;
        candidates[1].mv[0] = {0, 0};
        candidates[1].mv[1] = {0, 0};

        candidates[2].refIndex[0] = -1;
        candidates[2].refIndex[1] = -1;
        candidates[2].mv[0] = {0, 0};
        candidates[2].mv[1] = {0, 0};

        // Slot 3: Spatial L0 (order F, G, C, A, B, D)
        bool foundL0 = false;
        for (std::size_t i = 0; i < 6; ++i) {
            const auto sample = spatial.at(spPositions[i].first, spPositions[i].second);
            if (sample && sample->refIndex[0] >= 0 && sample->refIndex[1] < 0) {
                candidates[3] = *sample;
                foundL0 = true;
                break;
            }
        }
        if (!foundL0) {
            candidates[3].refIndex[0] = 0;
            candidates[3].refIndex[1] = -1;
            candidates[3].mv[0] = {0, 0};
            candidates[3].mv[1] = {0, 0};
        }
    } else {
        // B-slice: derive_MHBskip_spatial_motions
        bool L0_motion_found = false, L1_motion_found = false;
        int BI_motion_found = 0;
        int last_bi_idx = -1;

        MotionSample candBI, candL1, candL0;
        candBI.refIndex[0] = 0; candBI.refIndex[1] = 0;
        candL1.refIndex[0] = -1; candL1.refIndex[1] = 0;
        candL0.refIndex[0] = 0; candL0.refIndex[1] = -1;

        for (std::size_t k = 0; k < 6; ++k) {
            const auto sample = spatial.at(spPositions[k].first, spPositions[k].second);
            if (sample && (sample->valid(0) || sample->valid(1))) {
                const bool hasL0 = sample->valid(0);
                const bool hasL1 = sample->valid(1);
                // Search first L0
                if (hasL0 && !hasL1 && !L0_motion_found) {
                    L0_motion_found = true;
                    candL0.mv[0] = sample->mv[0];
                    candL0.refIndex[0] = sample->refIndex[0];
                    candL0.refIndex[1] = -1;
                }
                // Search first L1
                if (!hasL0 && hasL1 && !L1_motion_found) {
                    L1_motion_found = true;
                    candL1.mv[1] = sample->mv[1];
                    candL1.refIndex[0] = -1;
                    candL1.refIndex[1] = sample->refIndex[1];
                }
                // Search first and last BI
                if (hasL0 && hasL1) {
                    if (!BI_motion_found) {
                        candBI.bgcIndex=sample->bgcIndex;
                        candBI.mv[0] = sample->mv[0];
                        candBI.refIndex[0] = sample->refIndex[0];
                        candBI.mv[1] = sample->mv[1];
                        candBI.refIndex[1] = sample->refIndex[1];
                    }
                    BI_motion_found++;
                    last_bi_idx = int(k);
                }
            }
        }

        // combine L0+L1 to BI
        if (L0_motion_found && L1_motion_found && !BI_motion_found) {
            candBI.mv[0] = candL0.mv[0];
            candBI.refIndex[0] = candL0.refIndex[0];
            candBI.mv[1] = candL1.mv[1];
            candBI.refIndex[1] = candL1.refIndex[1];
        }
        // Separate last BI to L0
        if (!L0_motion_found && BI_motion_found) {
            const auto sample = spatial.at(spPositions[last_bi_idx].first, spPositions[last_bi_idx].second);
            candL0.mv[0] = sample->mv[0];
            candL0.refIndex[0] = sample->refIndex[0];
            candL0.refIndex[1] = -1;
        }
        // Separate last BI to L1
        if (!L1_motion_found && BI_motion_found) {
            const auto sample = spatial.at(spPositions[last_bi_idx].first, spPositions[last_bi_idx].second);
            candL1.mv[1] = sample->mv[1];
            candL1.refIndex[0] = -1;
            candL1.refIndex[1] = sample->refIndex[1];
        }

        candidates[1] = candBI;
        candidates[2] = candL1;
        candidates[3] = candL0;
    }

    // Append MVAP candidates (each gets refIndex[0]=0, refIndex[1]=-1)
    for (size_t i = 0; i < mvapInfo.validModes.size(); ++i) {
        MotionSample m;
        m.refIndex[0] = 0;
        m.refIndex[1] = -1;
        m.mv[0] = {0, 0};
        m.mv[1] = {0, 0};
        candidates.push_back(m);
    }

    auto sameMotion = [](const MotionSample& a, const MotionSample& b) {
        return a.refIndex[0] == b.refIndex[0] && a.refIndex[1] == b.refIndex[1]
            && a.mv[0] == b.mv[0] && a.mv[1] == b.mv[1];
    };

    const unsigned numMvap = unsigned(mvapInfo.validModes.size());
    const unsigned targetCount = 4 + std::max(numHmvp, mvapInfo.enabled ? 5u : 0u);

    // UNIFIED_HMVP_2 / HLS_SBTMVP_BUGFIX: TMVP participates in
    // redundancy checks only when SPS SBTMVP is disabled.
    for (auto it = hmvpTable.table.rbegin(); it != hmvpTable.table.rend(); ++it) {
        bool duplicate = false;
        for (std::size_t j = sbtmvpEnabled?1u:0u; j < 4; ++j) {
            if (sameMotion(candidates[j], *it)) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate && candidates.size() < targetCount) {
            candidates.push_back(*it);
        }
    }

    // Fill the rest when HMVP not enough
    // CModel: use newest HMVP candidate (table.back()) if available, or spatial candidate (candidates[3])
    MotionSample fillMotion = hmvpTable.table.empty() ? candidates[3] : hmvpTable.table.back();
    while (candidates.size() < targetCount) {
        candidates.push_back(fillMotion);
    }

    return candidates;
}

template<class AdaptiveBin, class BypassBin>
inline MotionVector readInterMvd(AdaptiveBin adaptive, BypassBin bypass) {
    auto decodeAbs = [&](unsigned baseCtx, const std::string& comp) -> unsigned {
        if (!adaptive(baseCtx, "mv_diff_" + comp + "_abs_gt0")) return 0;
        if (!adaptive(baseCtx + 1, "mv_diff_" + comp + "_abs_gt1")) return 1;
        if (!adaptive(baseCtx + 2, "mv_diff_" + comp + "_abs_gt2")) return 2;
        const bool addOne = bypass("mv_diff_" + comp + "_add_one");
        unsigned golombOrder = 0;
        while (!bypass("mv_diff_" + comp + "_golomb_order")) {
            ++golombOrder;
        }
        unsigned remainder = 0;
        for (int b = int(golombOrder) - 1; b >= 0; --b) {
            remainder = (remainder << 1) | unsigned(bypass("mv_diff_" + comp + "_golomb_remainder"));
        }
        const unsigned actSym = ((1u << golombOrder) - 1) + remainder;
        return 3 + actSym * 2 + (addOne ? 1 : 0);
    };
    auto decodeComp = [&](unsigned baseCtx, const std::string& comp) -> int {
        const unsigned absVal = decodeAbs(baseCtx, comp);
        if (absVal == 0) return 0;
        const bool sign = bypass("mv_diff_" + comp + "_sign");
        return sign ? -int(absVal) : int(absVal);
    };
    return MotionVector{decodeComp(142, "x"), decodeComp(145, "y")};
}

template<class AdaptiveBin>
inline unsigned readInterAmvr(AdaptiveBin adaptive, bool amvrEnabled) {
    if (!amvrEnabled) return 0;
    unsigned mvr = 0;
    while (mvr < 4 && !adaptive(98 + mvr, "amvr_index")) {
        ++mvr;
    }
    return mvr;
}

template<class AdaptiveBin>
inline unsigned readInterRefIdx(AdaptiveBin adaptive, unsigned numRefPictures) {
    if (numRefPictures <= 1) return 0;
    unsigned refIdx = 0;
    while (refIdx + 1 < numRefPictures && refIdx < 3 && !adaptive(95 + refIdx, "pu_reference_index_l0")) {
        ++refIdx;
    }
    return refIdx;
}

inline MotionVector deriveInterMvp(const CodingNode& node, unsigned list, int refIdx, unsigned amvr, const SpatialMotionMap& map,const ReferencePictureSamples* references=nullptr,OrdinaryMvpDerivation* derivation) {
    const int x = int(node.x), y = int(node.y), w = int(node.width), h = int(node.height);
    if(derivation){*derivation={};derivation->list=list;derivation->targetIndex=refIdx;}

    auto getNeighbor = [&](int px, int py,unsigned candidate) -> std::optional<MotionVector> {
        auto* trace=derivation?&derivation->candidates[candidate]:nullptr;
        if(trace){trace->x=px;trace->y=py;}
        auto sample = map.at(px, py);
        if (!sample || !sample->valid(list)) return std::nullopt;
        if(trace){trace->initiallyAvailable=true;trace->sourceIndex=sample->refIndex[list];trace->rawMotion=sample->mv[list];}
        if(references){const auto value=references->ordinarySpatialMotion(node,px,py,sample->mv[list],sample->refIndex[list],refIdx,list,trace);if(trace)trace->value=value;return value;}
        if(sample->refIndex[list]!=refIdx)throw std::runtime_error("Spatial MVP reference scaling context unavailable");
        if(trace)trace->value=sample->mv[list];
        return sample->mv[list];
    };

    auto left = getNeighbor(x - 1, y,0);
    auto above = getNeighbor(x, y - 1,1);
    const auto rawAboveRight=map.at(x+w,y-1);
    auto aboveRight=(!rawAboveRight || !rawAboveRight->valid(list))?getNeighbor(x-1,y-1,2):getNeighbor(x+w,y-1,2);

    int validCount = (left ? 1 : 0) + (above ? 1 : 0) + (aboveRight ? 1 : 0);
    MotionVector mvp{0, 0};
    if (validCount == 0) {
        if(references && list<2 && refIdx>=0 && unsigned(refIdx)<references->rcmMvp[list].size())
            mvp=references->rcmMvp[list][unsigned(refIdx)].value_or(MotionVector{});
    } else if (left && !above && !aboveRight) {
        mvp = *left;
    } else if (!left && above && !aboveRight) {
        mvp = *above;
    } else if (!left && !above && aboveRight) {
        mvp = *aboveRight;
    } else {
        MotionVector mva = left.value_or(MotionVector{0, 0});
        MotionVector mvb = above.value_or(MotionVector{0, 0});
        MotionVector mvc = aboveRight.value_or(MotionVector{0, 0});

        auto medianComp = [](int a, int b, int c) -> int {
            if ((a < 0 && b > 0 && c > 0) || (a > 0 && b < 0 && c < 0)) return (b + c) / 2;
            if ((b < 0 && a > 0 && c > 0) || (b > 0 && a < 0 && c < 0)) return (c + a) / 2;
            if ((c < 0 && a > 0 && b > 0) || (c > 0 && a < 0 && b < 0)) return (a + b) / 2;
            int da = std::abs(a - b);
            int db = std::abs(b - c);
            int dc = std::abs(c - a);
            int dmin = std::min({da, db, dc});
            if (dmin == da) return (a + b) / 2;
            if (dmin == db) return (b + c) / 2;
            return (c + a) / 2;
        };
        mvp.x = medianComp(mva.x, mvb.x, mvc.x);
        mvp.y = medianComp(mva.y, mvb.y, mvc.y);
    }

    if (amvr > 0) {
        auto roundAmvr = [](int val, unsigned shift) -> int {
            int add = 1 << (shift - 1);
            return (val >= 0) ? (((val + add) >> shift) << shift) : -(((-val + add) >> shift) << shift);
        };
        mvp.x = roundAmvr(mvp.x, amvr);
        mvp.y = roundAmvr(mvp.y, amvr);
    }
    mvp.x = std::clamp(mvp.x, -32768, 32767);
    mvp.y = std::clamp(mvp.y, -32768, 32767);
    return mvp;
}

inline std::array<MotionVector, 2> deriveAffineInterMvp(const CodingNode& node, unsigned list, int refIdx, unsigned amvrIdx, const SpatialMotionMap& map,const ReferencePictureSamples* references=nullptr) {
    const int x = int(node.x), y = int(node.y), w = int(node.width), h = int(node.height);

    auto getNeighborMv = [&](int px, int py) -> std::optional<MotionVector> {
        auto sample = map.at(px, py);
        if (!sample || !sample->valid(list)) return std::nullopt;
        if(references)return references->spatialMotionForReference(sample->mv[list],sample->refIndex[list],refIdx,list);
        if(sample->refIndex[list]!=refIdx)throw std::runtime_error("Affine MVP reference scaling context unavailable");
        return sample->mv[list];
    };

    // LT: A (x - 1, y), B (x, y - 1), D (x - 1, y - 1)
    MotionVector mvpLt{0, 0};
    if (auto mv = getNeighborMv(x - 1, y)) {
        mvpLt = *mv;
    } else if (auto mv = getNeighborMv(x, y - 1)) {
        mvpLt = *mv;
    } else if (auto mv = getNeighborMv(x - 1, y - 1)) {
        mvpLt = *mv;
    }

    // RT: G (x + w - 1, y - 1), C (x + w, y - 1)
    MotionVector mvpRt{0, 0};
    if (auto mv = getNeighborMv(x + w - 1, y - 1)) {
        mvpRt = *mv;
    } else if (auto mv = getNeighborMv(x + w, y - 1)) {
        mvpRt = *mv;
    }

    const unsigned amvrShift = (amvrIdx == 0 ? 2 : (amvrIdx == 1 ? 4 : 0));
    auto roundAffineMvp = [amvrShift](int val) -> int {
        int val16 = val << 2;
        if (amvrShift > 0) {
            int add = 1 << (amvrShift - 1);
            val16 = (val16 >= 0) ? (((val16 + add) >> amvrShift) << amvrShift)
                                 : -(((-val16 + add) >> amvrShift) << amvrShift);
        }
        return std::clamp(val16, -131072, 131071);
    };

    return {MotionVector{roundAffineMvp(mvpLt.x), roundAffineMvp(mvpLt.y)},
            MotionVector{roundAffineMvp(mvpRt.x), roundAffineMvp(mvpRt.y)}};
}

inline InterPredictedBlock predictZeroMvBlock(const CodingNode& node,
                                              const ReferencePictureSamples& reference) {
    if(reference.resamplingScale)return predictOrdinaryInterBlock(node,{},reference);
    if(reference.stage!=ReferenceSampleStage::Filtered)throw std::runtime_error("Inter prediction requires filtered reference samples");
    if(!reference.y || !reference.u || !reference.v)throw std::invalid_argument("Missing reference component plane");
    if(!reference.y->complete() || !reference.u->complete() || !reference.v->complete())throw std::runtime_error("Reference picture samples are incomplete");

    InterPredictedBlock out;out.width=node.width;out.height=node.height;
    out.y.resize(std::size_t(node.width)*node.height);
    out.u.resize(std::size_t(node.width/2)*(node.height/2));out.v.resize(out.u.size());

    for(unsigned y=0;y<node.height;++y)
        for(unsigned x=0;x<node.width;++x)
            out.y[std::size_t(y)*node.width+x]=*reference.y->sample(int(node.x+x),int(node.y+y));

    const unsigned cw=node.width/2,ch=node.height/2,cx=node.x/2,cy=node.y/2;
    out.regions[0].push_back({0,0,node.width,node.height,int(node.x),int(node.y),0,0,false,{}});
    for(unsigned c=1;c<3;++c)out.regions[c].push_back({0,0,cw,ch,int(cx),int(cy),0,0,false,{}});
    for(unsigned y=0;y<ch;++y)
        for(unsigned x=0;x<cw;++x){
            out.u[std::size_t(y)*cw+x]=*reference.u->sample(int(cx+x),int(cy+y));
            out.v[std::size_t(y)*cw+x]=*reference.v->sample(int(cx+x),int(cy+y));
        }
    return out;
}

inline InterPredictedBlock predictAffinePBlock(const CodingNode& node,unsigned vertexCount,
                                               const std::array<MotionVector,3>& cpmvs,
                                               const ReferencePictureSamples& references,unsigned refIndex=0,unsigned list=0,unsigned subBlockSize=4) {
    const auto& reference=references.selected(list,refIndex);
    if(reference.stage!=ReferenceSampleStage::Filtered)throw std::runtime_error("Inter prediction requires filtered reference samples");
    if(!reference.y || !reference.u || !reference.v)throw std::invalid_argument("Missing reference component plane");
    if(!reference.y->complete() || !reference.u->complete() || !reference.v->complete())throw std::runtime_error("Reference picture samples are incomplete");
    if(reference.y->bitDepth()!=reference.u->bitDepth() || reference.y->bitDepth()!=reference.v->bitDepth())throw std::invalid_argument("Reference component bit depths differ");
    if(reference.y->bitDepth()!=8 && reference.y->bitDepth()!=10)throw std::invalid_argument("Unsupported inter prediction bit depth");
    if(vertexCount!=2 && vertexCount!=3)throw std::invalid_argument("Affine vertex count must be 2 or 3");
    if(!node.width || !node.height || node.width%8 || node.height%8)throw std::invalid_argument("Invalid affine CU dimensions");

    const int cuWidth=int(node.width),cuHeight=int(node.height);
    const int log2Cuw=std::countr_zero(node.width),log2Cuh=std::countr_zero(node.height);

    const std::int32_t mvScaleHor=std::int32_t(cpmvs[0].x)<<7;
    const std::int32_t mvScaleVer=std::int32_t(cpmvs[0].y)<<7;

    const std::int32_t dmvHorX=((std::int32_t(cpmvs[1].x)-std::int32_t(cpmvs[0].x))<<7)>>log2Cuw;
    const std::int32_t dmvHorY=((std::int32_t(cpmvs[1].y)-std::int32_t(cpmvs[0].y))<<7)>>log2Cuw;
    std::int32_t dmvVerX=0,dmvVerY=0;
    if(vertexCount==3){
        dmvVerX=((std::int32_t(cpmvs[2].x)-std::int32_t(cpmvs[0].x))<<7)>>log2Cuh;
        dmvVerY=((std::int32_t(cpmvs[2].y)-std::int32_t(cpmvs[0].y))<<7)>>log2Cuh;
    }else{
        dmvVerX=-dmvHorY;
        dmvVerY=dmvHorX;
    }

    const unsigned wInScu=node.width/4,hInScu=node.height/4;
    std::vector<MotionVector> subblockMvs(std::size_t(wInScu)*hInScu);

    InterPredictedBlock out;out.width=node.width;out.height=node.height;
    out.y.resize(std::size_t(node.width)*node.height);
    out.u.resize(std::size_t(node.width/2)*(node.height/2));out.v.resize(out.u.size());

    const int halfW = int(subBlockSize / 2);
    const int halfH = int(subBlockSize / 2);

    // 1. Derive subblock MVs and predict Luma
    for(int h=0;h<cuHeight;h+=int(subBlockSize)){
        for(int w=0;w<cuWidth;w+=int(subBlockSize)){
            int posX=w+halfW,posY=h+halfH;
            if(w==0 && h==0){posX=0;posY=0;}
            else if(w+int(subBlockSize)==cuWidth && h==0){posX=cuWidth;posY=0;}
            else if(w==0 && h+int(subBlockSize)==cuHeight && vertexCount==3){posX=0;posY=cuHeight;}

            std::int32_t tmpHor=mvScaleHor+dmvHorX*posX+dmvVerX*posY;
            std::int32_t tmpVer=mvScaleVer+dmvHorY*posX+dmvVerY*posY;

            constexpr int add=1<<6;
            std::int32_t roundedHor=(tmpHor>=0)?((tmpHor+add)>>7):-((-tmpHor+add)>>7);
            std::int32_t roundedVer=(tmpVer>=0)?((tmpVer+add)>>7):-((-tmpVer+add)>>7);
            roundedHor=std::clamp(roundedHor,-131072,131071);
            roundedVer=std::clamp(roundedVer,-131072,131071);

            const int scuX=w/4,scuY=h/4;
            const auto derivedMv=MotionVector{int(roundedHor),int(roundedVer)};
            for(int dy=0;dy<int(subBlockSize/4);++dy){
                for(int dx=0;dx<int(subBlockSize/4);++dx){
                    subblockMvs[(scuY+dy)*wInScu+(scuX+dx)]=derivedMv;
                }
            }

            const int gmvX=int((int(node.x)+w)<<4)+int(roundedHor);
            const int gmvY=int((int(node.y)+h)<<4)+int(roundedVer);
            if(reference.resamplingScale) {
                inter_prediction_detail::predictResampledHpRegion(*reference.y,InterpolationComponent::Luma,gmvX,gmvY,*reference.resamplingScale,subBlockSize,subBlockSize,out.y,node.width,unsigned(w),unsigned(h),out.regions[0],derivedMv,reference.privacyLevel(),true);
                out.regions[0].back().list=list;out.regions[0].back().referenceIndex=refIndex;
                continue;
            }
            const int baseX=gmvX>>4,baseY=gmvY>>4;
            const unsigned dx=unsigned(gmvX&15),dy=unsigned(gmvY&15);
            out.regions[0].push_back({unsigned(w),unsigned(h),subBlockSize,subBlockSize,baseX,baseY,dx,dy,true,derivedMv,list,refIndex});

            for(unsigned yy=0;yy<subBlockSize;++yy){
                for(unsigned xx=0;xx<subBlockSize;++xx){
                    const auto sample=interpolateAffineInter(InterpolationComponent::Luma,dx,dy,reference.y->bitDepth(),[&](int ox,int oy){
                        return inter_prediction_detail::referenceSample(*reference.y,baseX+int(xx)+ox,baseY+int(yy)+oy,reference.privacyLevel());
                    });
                    out.y[std::size_t(h+yy)*node.width+(w+xx)]=sample;
                }
            }
        }
    }

    // 2. Chroma MC in 8x8 luma regions (4x4 chroma samples)
    for(int h=0;h<cuHeight;h+=8){
        for(int w=0;w<cuWidth;w+=8){
            const int scuX=w/4,scuY=h/4;
            const auto& mv00=subblockMvs[scuY*wInScu+scuX];
            const auto& mv10=subblockMvs[scuY*wInScu+scuX+1];
            const auto& mv01=subblockMvs[(scuY+1)*wInScu+scuX];
            const auto& mv11=subblockMvs[(scuY+1)*wInScu+scuX+1];

            const int chromaMvX=(mv00.x+mv10.x+mv01.x+mv11.x+2)>>2;
            const int chromaMvY=(mv00.y+mv10.y+mv01.y+mv11.y+2)>>2;

            const int gmvX=int((int(node.x)+w)<<4)+chromaMvX;
            const int gmvY=int((int(node.y)+h)<<4)+chromaMvY;
            if(reference.resamplingScale) {
                for(unsigned c=1;c<3;++c) {
                    inter_prediction_detail::predictResampledHpRegion(c==1?*reference.u:*reference.v,InterpolationComponent::Chroma,gmvX,gmvY,*reference.resamplingScale,4,4,c==1?out.u:out.v,node.width/2,unsigned(w/2),unsigned(h/2),out.regions[c],{chromaMvX,chromaMvY},reference.privacyLevel(),true);
                    out.regions[c].back().list=list;out.regions[c].back().referenceIndex=refIndex;
                }
                continue;
            }
            const int baseX=gmvX>>5,baseY=gmvY>>5;
            const unsigned dx=unsigned(gmvX&31),dy=unsigned(gmvY&31);

            const unsigned chromaDstW=node.width/2;
            const unsigned dstX=unsigned(w/2),dstY=unsigned(h/2);
            for(unsigned c=1;c<3;++c)out.regions[c].push_back({dstX,dstY,4,4,baseX,baseY,dx,dy,true,{chromaMvX,chromaMvY},list,refIndex});

            for(unsigned yy=0;yy<4;++yy){
                for(unsigned xx=0;xx<4;++xx){
                    const auto sampleU=interpolateAffineInter(InterpolationComponent::Chroma,dx,dy,reference.u->bitDepth(),[&](int ox,int oy){
                        return inter_prediction_detail::referenceSample(*reference.u,baseX+int(xx)+ox,baseY+int(yy)+oy,reference.privacyLevel());
                    });
                    const auto sampleV=interpolateAffineInter(InterpolationComponent::Chroma,dx,dy,reference.v->bitDepth(),[&](int ox,int oy){
                        return inter_prediction_detail::referenceSample(*reference.v,baseX+int(xx)+ox,baseY+int(yy)+oy,reference.privacyLevel());
                    });
                    out.u[std::size_t(dstY+yy)*chromaDstW+(dstX+xx)]=sampleU;
                    out.v[std::size_t(dstY+yy)*chromaDstW+(dstX+xx)]=sampleV;
                }
            }
        }
    }

    return out;
}

inline InterPredictedBlock predictBiAffineBlock(const CodingNode& node,unsigned vertexCount,
                                               const std::array<MotionVector,3>& cpmvs0,unsigned refIdx0,
                                               const std::array<MotionVector,3>& cpmvs1,unsigned refIdx1,
                                               const ReferencePictureSamples& references,unsigned subBlockSize=8,std::optional<unsigned> bgcIndex={}) {
    const auto pred0 = predictAffinePBlock(node, vertexCount, cpmvs0, references, refIdx0, 0, subBlockSize);
    const auto pred1 = predictAffinePBlock(node, vertexCount, cpmvs1, references, refIdx1, 1, subBlockSize);

    InterPredictedBlock out;
    out.width = node.width;
    out.height = node.height;
    out.y.resize(std::size_t(node.width) * node.height);
    out.u.resize(std::size_t(node.width / 2) * (node.height / 2));
    out.v.resize(out.u.size());

    out.bgcIndex=bgcIndex;
    const unsigned bitDepth=references.selected(0,refIdx0).y->bitDepth();
    for (std::size_t i = 0; i < out.y.size(); ++i) {
        out.y[i] = bidirectionalPredictionSample(pred0.y[i],pred1.y[i],bitDepth,bgcIndex);
    }
    for (std::size_t i = 0; i < out.u.size(); ++i) {
        out.u[i] = bidirectionalPredictionSample(pred0.u[i],pred1.u[i],bitDepth,bgcIndex);
        out.v[i] = bidirectionalPredictionSample(pred0.v[i],pred1.v[i],bitDepth,bgcIndex);
    }
    out.regions[0] = pred0.regions[0];
    out.regions[0].insert(out.regions[0].end(), pred1.regions[0].begin(), pred1.regions[0].end());
    out.regions[1] = pred0.regions[1];
    out.regions[1].insert(out.regions[1].end(), pred1.regions[1].begin(), pred1.regions[1].end());
    out.regions[2] = pred0.regions[2];
    out.regions[2].insert(out.regions[2].end(), pred1.regions[2].begin(), pred1.regions[2].end());
    return out;
}

struct InterPredictionFilterSample {
    unsigned index{},before{},after{};
    int filterIndex{},sourceTop{},sourceLeft{};
    int coefficientTop{},coefficientLeft{},coefficientCurrent{};
    int predVertical{},predHorizontal{},predCombined{};
    std::vector<int> above,left;
    bool available{};
};
struct InterPredictionCorrectionSample {
    unsigned index{},before{},after{};
    unsigned filterIndex{};
    int a{},b{},shift{};
    std::vector<int> above,left;
    bool available{};
};
inline void applyInterPredictionFilter(std::vector<unsigned>&,const SamplePlane*,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,InterPredictionFilterSample*,unsigned,unsigned);
inline void applyInterPredictionCorrection(std::vector<unsigned>&,const SamplePlane*,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,int,InterPredictionCorrectionSample*,unsigned,unsigned);
struct InterSampleContribution {
    InterPredictionRegion region;
    int anchorX{},anchorY{};
    InterpolationCalculation calculation;
    std::vector<bool> extended;
};
struct InterSampleAnalysis {
    struct Bgc {unsigned index{},first{},second{},roundedAverage{};int correction{};unsigned output{};};
    std::optional<Bgc> bgc;
    struct Awp {
        unsigned candidate0{},candidate1{};
        unsigned weight0{},weight1{};
        int candidate1AnchorX{},candidate1AnchorY{};
        MotionVector candidate1Motion{};
        unsigned candidate1ReferenceIndex{};
        unsigned candidate1List{};
        InterpolationCalculation candidate1Calculation;
        std::vector<InterSampleContribution> candidate1Contributions;
        bool matchesDecodedPrediction{};
        bool available{};
        const char* unavailableReason{};
    };
    std::optional<InterPredictionFilterSample> ipf;
    std::optional<InterPredictionCorrectionSample> ipc;
    bool postFilterStagesAvailable{};
    bool usesPostFilter{};
    unsigned finalCalculatedPrediction{};
    InterPredictionRegion region;
    int anchorX{},anchorY{};
    InterpolationCalculation calculation;
    std::vector<InterSampleContribution> contributions;
    std::optional<Awp> awp;
    std::vector<bool> extended;
    unsigned decodedPrediction{};
    std::optional<unsigned> decodedPreFilterPrediction;
    bool preFilterMatchesDecodedPrediction{};
    bool matchesDecodedPrediction{};
};
inline const InterPredictionRegion& interPredictionRegion(const InterPredictedBlock& block,unsigned component,unsigned x,unsigned y) {
    if(component>=3)throw std::invalid_argument("Invalid prediction component");
    for(const auto& r:block.regions[component])if(x>=r.x && y>=r.y && x-r.x<r.width && y-r.y<r.height)return r;
    throw std::runtime_error("Motion compensation region was not recorded");
}
struct InterSampleSourcePosition {int x{},y{};unsigned dx{},dy{};};
inline InterSampleSourcePosition interSampleSourcePosition(const InterPredictionRegion& region,unsigned component,unsigned x,unsigned y) {
    if(!region.resamplingScale)return {region.sourceX+int(x-region.x),region.sourceY+int(y-region.y),region.dx,region.dy};
    const int denominator=component?32:16;
    const int step=1<<(3+(component!=0)+*region.resamplingScale);
    const int px=region.resamplingGmvX+int(x-region.x)*step,py=region.resamplingGmvY+int(y-region.y)*step;
    return {inter_prediction_detail::floorDiv(px,denominator),inter_prediction_detail::floorDiv(py,denominator),inter_prediction_detail::phase(px,denominator),inter_prediction_detail::phase(py,denominator)};
}
inline InterPredictionBoundary captureInterPredictionBoundary(const SamplePlane* plane,unsigned x,unsigned y,unsigned w,unsigned h,unsigned bitDepth) {
    InterPredictionBoundary out;out.width=w;out.height=h;out.bitDepth=bitDepth;
    out.above.resize(w+1);out.left.resize(h+1);
    if(!plane)return out;
    out.planeAvailable=true;
    out.aboveAvailable=y>0&&plane->sample(int(x),int(y)-1).has_value();
    out.leftAvailable=x>0&&plane->sample(int(x)-1,int(y)).has_value();
    if(y>0)for(unsigned i=0;i<=w;++i)out.above[i]=plane->sample(int(x+i),int(y)-1);
    if(x>0)for(unsigned i=0;i<=h;++i)out.left[i]=plane->sample(int(x)-1,int(y+i));
    return out;
}
inline SamplePlane interPredictionBoundaryPlane(const InterPredictionBoundary& boundary) {
    SamplePlane out(boundary.width+2,boundary.height+2,boundary.bitDepth);
    if(boundary.aboveAvailable)for(unsigned i=0;i<boundary.above.size();++i)if(boundary.above[i])out.setSample(i+1,0,*boundary.above[i]);
    if(boundary.leftAvailable)for(unsigned i=0;i<boundary.left.size();++i)if(boundary.left[i])out.setSample(0,i+1,*boundary.left[i]);
    return out;
}
// Uses the recorded production MC anchor and the retained, filtered reference.
// Full tap context is fetched only for the clicked sample, not for every pixel.
inline InterSampleAnalysis analyzeInterSample(const InterPredictedBlock& block,unsigned component,unsigned x,unsigned y,
    const ReferencePictureSamples& reference) {
    if(component>=3)throw std::invalid_argument("Invalid prediction component");
    if(block.lumaOnly&&component!=0)throw std::runtime_error("Chroma prediction belongs to a separate chroma tree; this luma-only CU has no decoded chroma prediction");
    auto selectReference=[&](const InterPredictionRegion& region)->const ReferencePictureSamples& {
        if(region.list>1)throw std::runtime_error("Invalid prediction reference list");
        const auto& active=region.list?reference.list1:reference.list0;
        if(active.empty() && (region.list || !reference.list1.empty()))
            throw std::runtime_error("Prediction reference list is unavailable");
        return reference.selected(region.list,region.referenceIndex);
    };
    const auto kind=component?InterpolationComponent::Chroma:InterpolationComponent::Luma;
    auto analyzeContributions=[&](const std::vector<InterPredictionRegion>& regions) {
        std::vector<InterSampleContribution> values;
        std::array<bool,2> found{};
        for(const auto& region:regions) {
            if(x<region.x || y<region.y || x-region.x>=region.width || y-region.y>=region.height)continue;
            if(region.list>1 || found[region.list])throw std::runtime_error("Ambiguous prediction regions for sample/list");
            found[region.list]=true;
            const auto& selected=selectReference(region);
            const auto* plane=component==0?selected.y:component==1?selected.u:selected.v;
            if(selected.stage!=ReferenceSampleStage::Filtered || !plane || !plane->complete())
                throw std::runtime_error("Prediction filtered reference component unavailable");
            InterSampleContribution value;value.region=region;
            const auto position=interSampleSourcePosition(region,component,x,y);
            value.anchorX=position.x;value.anchorY=position.y;value.region.dx=position.dx;value.region.dy=position.dy;
            auto fetch=[&](int dx,int dy){return inter_prediction_detail::referenceSample(*plane,value.anchorX+dx,value.anchorY+dy,block.privacyReadLevel);};
            if(region.affine || region.resamplingScale)interpolateAffineInter(kind,position.dx,position.dy,plane->bitDepth(),fetch,&value.calculation);
            else interpolateOrdinaryInter(kind,position.dx,position.dy,plane->bitDepth(),fetch,&value.calculation);
            auto& c=value.calculation;value.extended.resize(c.taps*c.taps);
            for(unsigned row=0;row<c.taps;++row)for(unsigned col=0;col<c.taps;++col) {
                const int dx=int(col)-int(c.origin),dy=int(row)-int(c.origin);const auto i=row*c.taps+col;
                c.inputs[i]=fetch(dx,dy);
                value.extended[i]=value.anchorX+dx<0 || value.anchorY+dy<0 || value.anchorX+dx>=int(plane->width()) || value.anchorY+dy>=int(plane->height());
            }
            if(!values.empty() && values.front().calculation.bitDepth!=c.bitDepth)
                throw std::runtime_error("Prediction reference component bit depths differ");
            values.push_back(std::move(value));
        }
        if(values.empty())throw std::runtime_error("Motion compensation region was not recorded");
        return values;
    };
    auto combine=[&](const std::vector<InterSampleContribution>& values) {
        if(block.bgcIndex && (values.size()!=2 || block.awp))throw std::runtime_error("BGC requires two ordinary/affine reference contributions");
        if(values.size()!=2)return values[0].calculation.output;
        const auto& first=values[0].region.list==0?values[0]:values[1];
        const auto& second=values[0].region.list==1?values[0]:values[1];
        return bidirectionalPredictionSample(first.calculation.output,second.calculation.output,first.calculation.bitDepth,block.bgcIndex);
    };
    InterSampleAnalysis out;out.contributions=analyzeContributions(block.awp && !block.awp->candidateRegions[0][component].empty()?block.awp->candidateRegions[0][component]:block.regions[component]);
    if(block.bgcIndex) {
        if(out.contributions.size()!=2 || block.awp)throw std::runtime_error("BGC analysis requires both reference lists");
        const auto& a=out.contributions[0].region.list==0?out.contributions[0]:out.contributions[1];
        const auto& b=out.contributions[0].region.list==1?out.contributions[0]:out.contributions[1];
        const int difference=*block.bgcIndex?int(a.calculation.output)-int(b.calculation.output):int(b.calculation.output)-int(a.calculation.output);
        out.bgc=InterSampleAnalysis::Bgc{*block.bgcIndex,a.calculation.output,b.calculation.output,
            (a.calculation.output+b.calculation.output+1)>>1,inter_prediction_detail::floorDiv(difference,8),combine(out.contributions)};
    }
    const auto& first=out.contributions.front();out.region=first.region;out.anchorX=first.anchorX;out.anchorY=first.anchorY;
    out.calculation=first.calculation;out.extended=first.extended;
    const auto& selected=selectReference(out.region);
    if(selected.stage!=ReferenceSampleStage::Filtered)throw std::runtime_error("Analysis requires the filtered prediction reference");
    const auto* plane=component==0?selected.y:component==1?selected.u:selected.v;
    if(!plane || !plane->complete())throw std::runtime_error("Prediction reference component unavailable");
    const auto& expected=component==0?block.y:component==1?block.u:block.v;
    const auto stride=component?block.width/2:block.width;
    if(y>=(component?block.height/2:block.height) || x>=stride || std::size_t(y)*stride+x>=expected.size())
        throw std::runtime_error("Interpolation analysis sample is outside the decoded prediction block");
    if(block.awp) {
        InterSampleAnalysis::Awp awp;
        if(block.awp->candidateRegions[0][component].empty() || block.awp->candidateRegions[1][component].empty()) {
            awp.unavailableReason="AWP candidate motion-compensation regions were not retained";
        } else {
            auto findRegion=[&](unsigned candidate)->const InterPredictionRegion* {
                for(const auto& r:block.awp->candidateRegions[candidate][component])
                    if(x>=r.x && y>=r.y && x-r.x<r.width && y-r.y<r.height)return &r;
                return nullptr;
            };
            const auto* r0=findRegion(0);const auto* r1=findRegion(1);
            if(!r0 || !r1)awp.unavailableReason="AWP candidate region does not cover the selected sample";
            else {
                awp.candidate1Contributions=analyzeContributions(block.awp->candidateRegions[1][component]);
                const auto& second=awp.candidate1Contributions.front();
                if(second.calculation.bitDepth!=plane->bitDepth())throw std::runtime_error("AWP reference component bit depths differ");
                awp.candidate1AnchorX=second.anchorX;awp.candidate1AnchorY=second.anchorY;
                awp.candidate1Motion=second.region.motion;
                awp.candidate1ReferenceIndex=second.region.referenceIndex;awp.candidate1List=second.region.list;
                awp.candidate1Calculation=second.calculation;
                const auto& params=getAwpParameters(block.width,block.height,block.awp->index,block.awp->isPSlice,block.awp->refine);
                unsigned lx=x,ly=y;
                if(component && block.awp->isPSlice){lx=(x/4)*8;ly=(y/4)*8;}
                else if(component){lx=x*2;ly=y*2;}
                const int xc=block.awp->isPSlice?((int(lx)>>2)<<2)+2:int(lx);
                const int yc=block.awp->isPSlice?((int(ly)>>2)<<2)+2:int(ly);
                int weightIndex=0;
                switch(params.angle_area){
                case 0:weightIndex=(yc<<1)+((xc<<1)>>params.angle_idx);break;
                case 1:weightIndex=(yc<<1)-((xc<<1)>>params.angle_idx)+params.temp_h;break;
                case 2:weightIndex=(xc<<1)-((yc<<1)>>params.angle_idx)+params.temp_w;break;
                default:weightIndex=(xc<<1)+((yc<<1)>>params.angle_idx);break;
                }
                awp.weight0=unsigned(std::clamp((weightIndex-params.first_pos_pixel)*(block.awp->isPSlice?8:block.awp->refine?4:1),0,8));
                awp.weight1=8-awp.weight0;
                awp.candidate0=combine(out.contributions);awp.candidate1=combine(awp.candidate1Contributions);
                const unsigned blended=(awp.candidate0*awp.weight0+awp.candidate1*awp.weight1+4)>>3;
                awp.available=true;
                const auto& pre=block.preFilterSamples[component];
                const auto target=std::size_t(y)*stride+x;
                awp.matchesDecodedPrediction=target<(pre.empty()?expected.size():pre.size()) && blended==(pre.empty()?expected[target]:pre[target]);
            }
        }
        out.awp=std::move(awp);
    }
    out.decodedPrediction=expected[std::size_t(y)*stride+x];
    const bool hasPostFilter=block.interPredictionFilter||block.interPredictionCorrection;
    out.usesPostFilter=hasPostFilter;
    const auto basePrediction=out.awp&&out.awp->available
        ?((out.awp->candidate0*out.awp->weight0+out.awp->candidate1*out.awp->weight1+4)>>3):combine(out.contributions);
    const auto target=std::size_t(y)*stride+x;
    const auto& retainedBase=block.preFilterSamples[component];
    if(hasPostFilter){if(retainedBase.size()==expected.size())out.decodedPreFilterPrediction=retainedBase[target];}
    else out.decodedPreFilterPrediction=out.decodedPrediction;
    out.preFilterMatchesDecodedPrediction=(!out.awp || (out.awp->available && out.awp->matchesDecodedPrediction)) &&
        (hasPostFilter?(retainedBase.size()==expected.size() && basePrediction==retainedBase[target]):basePrediction==out.decodedPrediction);
    if(hasPostFilter && block.preFilterSamples[component].size()==expected.size()) {
        const auto& boundary=block.postFilterBoundary[component];
        if(boundary.width==stride && boundary.height==(component?block.height/2:block.height) && boundary.bitDepth==plane->bitDepth()) {
            auto staged=block.preFilterSamples[component];
            auto boundaryPlane=interPredictionBoundaryPlane(boundary);
            const auto* stagePlane=boundary.planeAvailable?&boundaryPlane:nullptr;
            if(block.interPredictionFilter) {
                InterPredictionFilterSample detail;detail.index=unsigned(std::size_t(y)*stride+x);
                applyInterPredictionFilter(staged,stagePlane,1,1,stride,boundary.height,boundary.bitDepth,block.interPredictionFilter,&detail,x,y);
                out.ipf=std::move(detail);
            }
            if(block.interPredictionCorrection) {
                InterPredictionCorrectionSample detail;detail.index=unsigned(std::size_t(y)*stride+x);
                applyInterPredictionCorrection(staged,stagePlane,1,1,stride,boundary.height,boundary.bitDepth,
                    block.interPredictionCorrection,component,static_cast<int>(block.interPredictionCorrectionSize),&detail,x,y);
                out.ipc=std::move(detail);
            }
            out.finalCalculatedPrediction=staged[std::size_t(y)*stride+x];
            out.postFilterStagesAvailable=true;
            out.matchesDecodedPrediction=out.preFilterMatchesDecodedPrediction && out.finalCalculatedPrediction==out.decodedPrediction;
        }
    } else if(!hasPostFilter) {
        out.finalCalculatedPrediction=basePrediction;
        out.matchesDecodedPrediction=out.preFilterMatchesDecodedPrediction && out.finalCalculatedPrediction==out.decodedPrediction;
        out.postFilterStagesAvailable=true;
    }
    return out;
}
// Shared data status for Details and non-GUI verification. A missing stage
// cannot be called a mismatch; a proven mismatch cannot be called unsupported.
enum class InterSampleMatchStatus { BaseUnavailable, BaseMismatch, PostUnavailable, FinalMismatch, Matched };
inline InterSampleMatchStatus interSampleMatchStatus(const InterSampleAnalysis& analysis){
    if(!analysis.decodedPreFilterPrediction || (analysis.awp && !analysis.awp->available))return InterSampleMatchStatus::BaseUnavailable;
    if(!analysis.preFilterMatchesDecodedPrediction)return InterSampleMatchStatus::BaseMismatch;
    if(!analysis.postFilterStagesAvailable)return InterSampleMatchStatus::PostUnavailable;
    return analysis.matchesDecodedPrediction?InterSampleMatchStatus::Matched:InterSampleMatchStatus::FinalMismatch;
}
inline void applyInterPredictionFilter(std::vector<unsigned>& dst,const SamplePlane* plane,
                                      unsigned x,unsigned y,unsigned w,unsigned h,
                                      unsigned bitDepth,unsigned pfIdx,InterPredictionFilterSample* trace=nullptr,
                                      unsigned traceX=0,unsigned traceY=0) {
    // A not-yet-published reconstruction plane has no available neighbours.
    // com_get_nbr still supplies the bit-depth midpoint in that case; IPF
    // must run even for the first decoded CU of a picture/patch.
    if(pfIdx==0 || dst.empty() || !w || !h)return;
    auto getLog2=[](unsigned n)->unsigned{unsigned v=0;while(n>1){n>>=1;++v;}return v;};
    const unsigned log2_w=getLog2(w),log2_h=getLog2(h);
    const int defaultVal=1<<(bitDepth-1);
    std::vector<int> src_up(w+1,defaultVal);
    if(plane && y>0 && plane->sample(int(x),int(y)-1).has_value()) {
        for(unsigned c=0;c<w;++c){auto s=plane->sample(int(x+c),int(y)-1);src_up[c]=s?int(*s):src_up[c>0?c-1:0];}
        auto s_corner=plane->sample(int(x+w),int(y)-1);src_up[w]=s_corner?int(*s_corner):src_up[w-1];
    }
    std::vector<int> src_le(h+1,defaultVal);
    if(plane && x>0 && plane->sample(int(x)-1,int(y)).has_value()) {
        for(unsigned r=0;r<h;++r){auto s=plane->sample(int(x)-1,int(y+r));src_le[r]=s?int(*s):src_le[r>0?r-1:0];}
        auto s_corner=plane->sample(int(x)-1,int(y+h));src_le[h]=s_corner?int(*s_corner):src_le[h-1];
    }
    const int maxVal=(1<<bitDepth)-1;
    if(trace){trace->filterIndex=int(pfIdx);trace->above=src_up;trace->left=src_le;}
    if(pfIdx==2) {
        constexpr int g_ipf_pred_param[5][10]={
            {24, 6, 2, 0, 0, 0, 0, 0, 0, 0},
            {44,25,14, 8, 4, 2, 1, 1, 0, 0},
            {40,27,19,13, 9, 6, 4, 3, 2, 1},
            {36,27,21,16,12, 9, 7, 5, 4, 3},
            {52,44,37,31,26,22,18,15,13,11},
        };
        int filter_idx_hor=int(log2_w)-2,filter_idx_ver=int(log2_h)-2;
        int ver_filter_range=10,hor_filter_range=10;
        if(filter_idx_hor<0){filter_idx_hor=0;hor_filter_range=0;}
        else if(filter_idx_hor>4){filter_idx_hor=4;hor_filter_range=0;}
        if(filter_idx_ver<0){filter_idx_ver=0;ver_filter_range=0;}
        else if(filter_idx_ver>4){filter_idx_ver=4;ver_filter_range=0;}
        const int* filter_hori_param=g_ipf_pred_param[filter_idx_hor];
        const int* filter_vert_param=g_ipf_pred_param[filter_idx_ver];
        for(unsigned row=0;row<h;++row) {
            const int coeff_top=(row<unsigned(ver_filter_range))?filter_vert_param[row]:0;
            for(unsigned col=0;col<w;++col) {
                const int coeff_left=(col<unsigned(hor_filter_range))?filter_hori_param[col]:0;
                const int coeff_cur=64-coeff_left-coeff_top;
                const auto index=row*w+col;const unsigned before=dst[index];
                const int sample_val=(coeff_left*src_le[row]+coeff_top*src_up[col]+coeff_cur*int(before)+32)>>6;
                dst[index]=unsigned(std::clamp(sample_val,0,maxVal));
                if(trace&&col==traceX&&row==traceY){trace->before=before;trace->sourceTop=src_up[col];trace->sourceLeft=src_le[row];trace->coefficientTop=coeff_top;trace->coefficientLeft=coeff_left;trace->coefficientCurrent=coeff_cur;trace->after=dst[index];trace->available=true;}
            }
        }
    } else {
        const int wintra=3,winter=5;
        for(unsigned row=0;row<h;++row) {
            for(unsigned col=0;col<w;++col) {
                const int predV=((int(h)-1-int(row))*src_up[col]+(int(row)+1)*src_le[h]+(int(h)>>1))>>log2_h;
                const int predH=((int(w)-1-int(col))*src_le[row]+(int(col)+1)*src_up[w]+(int(w)>>1))>>log2_w;
                const int predP1=(predV+predH+1)>>1;
                const auto index=row*w+col;const unsigned before=dst[index];
                const int sample_val=(int(before)*winter+predP1*wintra+4)>>3;
                dst[index]=unsigned(std::clamp(sample_val,0,maxVal));
                if(trace&&col==traceX&&row==traceY){trace->before=before;trace->sourceTop=src_up[col];trace->sourceLeft=src_le[row];trace->predVertical=predV;trace->predHorizontal=predH;trace->predCombined=predP1;trace->after=dst[index];trace->available=true;}
            }
        }
    }
}

inline void get_ipc_linear(const unsigned* dst, const int* src_up, const int* src_le, int* a, int* b, int* shift, bool is_above, bool is_left, int width, int height, int bit_depth, int lm_idx, int ch_type, int ipc_size = 16) {
    const int* p_cur = nullptr;
    const int* p_cur_left = src_le;
    const int* p_cur_above = src_up;
    const int blk_size = (ipc_size == 8) ? ((ch_type == 0) ? 8 : 4) : ((ch_type == 0) ? 16 : 8);
    const int subw = std::min(width, blk_size);
    const int subh = std::min(height, blk_size);
    const int min_dim = (is_left && is_above) ? std::min(subh, subw) : (is_left ? subh : subw);
    const int num_steps = min_dim;
    int y_max = 0;
    int x_max = -1000000000;
    int y_min = 0;
    int x_min = 1000000000;

    int ref_pixel_luma1[4] = { -1, -1, -1, -1 };
    int ref_pixel_luma2[4] = { -1, -1, -1, -1 };

    switch (lm_idx) {
    case 1:
        if (is_above) {
            p_cur = p_cur_above;
            ref_pixel_luma1[0] = int(dst[1]);
            ref_pixel_luma2[0] = p_cur[1];
            int idx = ((num_steps - 1) * subw) / min_dim;
            ref_pixel_luma1[1] = int(dst[std::min(idx + 1, subw - 1)]);
            ref_pixel_luma2[1] = p_cur[std::min(idx + 1, subw - 1)];
            if (!is_left && width >= 4) {
                int step = subw >> 2;
                for (int i = 0; i < 4; i++) {
                    ref_pixel_luma1[i] = int(dst[i * step]);
                    ref_pixel_luma2[i] = p_cur[i * step];
                }
            }
        }
        if (is_left) {
            p_cur = p_cur_left;
            ref_pixel_luma1[2] = int(dst[width]);
            ref_pixel_luma2[2] = p_cur[1];
            int idx = ((num_steps - 1) * subh) / min_dim;
            ref_pixel_luma1[3] = int(dst[std::min((idx + 1) * width, width * (subh - 1))]);
            ref_pixel_luma2[3] = p_cur[std::min(idx + 1, subh - 1)];
            if (!is_above && height >= 4) {
                int step = subh >> 2;
                for (int i = 0; i < 4; i++) {
                    ref_pixel_luma1[i] = int(dst[i * step * width]);
                    ref_pixel_luma2[i] = p_cur[i * step];
                }
            }
        }
        break;
    case 2:
        if (is_above) {
            p_cur = p_cur_above;
            if (width >= 4) {
                int step = subw >> 2;
                for (int i = 0; i < 4; i++) {
                    ref_pixel_luma1[i] = int(dst[i * step]);
                    ref_pixel_luma2[i] = p_cur[i * step];
                }
            }
        } else {
            is_left = false;
        }
        break;
    case 3:
        if (is_left) {
            p_cur = p_cur_left;
            if (height >= 4) {
                int step = subh >> 2;
                for (int i = 0; i < 4; i++) {
                    ref_pixel_luma1[i] = int(dst[i * step * width]);
                    ref_pixel_luma2[i] = p_cur[i * step];
                }
            }
        } else {
            is_above = false;
        }
        break;
    default:
        break;
    }

    if ((is_above && is_left) || (is_above && !is_left && width >= 4) || (is_left && !is_above && height >= 4)) {
        int min_grp_idx[2] = { 0, 2 };
        int max_grp_idx[2] = { 1, 3 };
        int *tmp_min_grp = min_grp_idx;
        int *tmp_max_grp = max_grp_idx;
        if (ref_pixel_luma1[tmp_min_grp[0]] > ref_pixel_luma1[tmp_min_grp[1]]) std::swap(tmp_min_grp[0], tmp_min_grp[1]);
        if (ref_pixel_luma1[tmp_max_grp[0]] > ref_pixel_luma1[tmp_max_grp[1]]) std::swap(tmp_max_grp[0], tmp_max_grp[1]);
        if (ref_pixel_luma1[tmp_min_grp[0]] > ref_pixel_luma1[tmp_max_grp[1]]) std::swap(tmp_min_grp, tmp_max_grp);
        if (ref_pixel_luma1[tmp_min_grp[1]] > ref_pixel_luma1[tmp_max_grp[0]]) std::swap(tmp_min_grp[1], tmp_max_grp[0]);

        x_min = (ref_pixel_luma1[tmp_min_grp[0]] + ref_pixel_luma1[tmp_min_grp[1]] + 1) >> 1;
        y_min = (ref_pixel_luma2[tmp_min_grp[0]] + ref_pixel_luma2[tmp_min_grp[1]] + 1) >> 1;
        x_max = (ref_pixel_luma1[tmp_max_grp[0]] + ref_pixel_luma1[tmp_max_grp[1]] + 1) >> 1;
        y_max = (ref_pixel_luma2[tmp_max_grp[0]] + ref_pixel_luma2[tmp_max_grp[1]] + 1) >> 1;
    } else if (is_above) {
        for (int k = 0; k < 2; k++) {
            if (ref_pixel_luma1[k] > x_max) { x_max = ref_pixel_luma1[k]; y_max = ref_pixel_luma2[k]; }
            if (ref_pixel_luma1[k] < x_min) { x_min = ref_pixel_luma1[k]; y_min = ref_pixel_luma2[k]; }
        }
    } else if (is_left) {
        for (int k = 2; k < 4; k++) {
            if (ref_pixel_luma1[k] > x_max) { x_max = ref_pixel_luma1[k]; y_max = ref_pixel_luma2[k]; }
            if (ref_pixel_luma1[k] < x_min) { x_min = ref_pixel_luma1[k]; y_min = ref_pixel_luma2[k]; }
        }
    }

    static constexpr int g_aiTscpmDivTable64[64] = {
        65536, 32768, 21845, 16384, 13107, 10922, 9362, 8192, 7281, 6553, 5957, 5461, 5041, 4681, 4369, 4096, 3855, 3640,
        3449,  3276,  3120,  2978,  2849,  2730,  2621, 2520, 2427, 2340, 2259, 2184, 2114, 2048, 1985, 1927, 1872, 1820,
        1771,  1724,  1680,  1638,  1598,  1560,  1524, 1489, 1456, 1424, 1394, 1365, 1337, 1310, 1285, 1260, 1236, 1213,
        1191,  1170,  1149,  1129,  1110,  1092,  1074, 1057, 1040, 1024,
    };

    if (is_left || is_above) {
        *a = 0;
        *shift = 16;
        int diff = x_max - x_min;
        int add = 0;
        int shift_div = 0;
        if (diff > 64) {
            shift_div = (bit_depth > 8) ? bit_depth - 6 : 2;
            add = shift_div ? 1 << (shift_div - 1) : 0;
            diff = (diff + add) >> shift_div;
        }
        if (ch_type != 0) {
            if (std::abs(diff) <= (1 << (bit_depth - 8)) || std::abs(y_max - y_min) <= (1 << (bit_depth - 8))) {
                *a = 0;
                *b = (y_max + y_min) / 2;
                return;
            }
        }
        if (diff > 0 && diff <= 64) {
            *a = ((y_max - y_min) * g_aiTscpmDivTable64[diff - 1] + add) >> shift_div;
        }
        *b = y_min - int(((std::int64_t(*a) * x_min) >> (*shift)));
    }

    if (!is_left && !is_above) {
        *a = 0;
        *b = 1 << (bit_depth - 1);
        *shift = 0;
    }
}

inline void applyInterPredictionCorrection(std::vector<unsigned>& dst, const SamplePlane* plane,
                                          unsigned x, unsigned y, unsigned w, unsigned h,
                                          unsigned bitDepth, unsigned ipcFlag, unsigned chType, int ipc_size = 16,
                                          InterPredictionCorrectionSample* trace=nullptr,unsigned traceX=0,unsigned traceY=0) {
    if (ipcFlag == 0 || dst.empty() || !w || !h) return;
    const int defaultVal = 1 << (bitDepth - 1);
    const bool is_above = plane && (y > 0) && plane->sample(int(x), int(y) - 1).has_value();
    const bool is_left = plane && (x > 0) && plane->sample(int(x) - 1, int(y)).has_value();

    std::vector<int> src_up(w, defaultVal);
    if (is_above) {
        for (unsigned c = 0; c < w; ++c) {
            auto s = plane->sample(int(x + c), int(y) - 1);
            src_up[c] = s ? int(*s) : defaultVal;
        }
    }
    std::vector<int> src_le(h, defaultVal);
    if (is_left) {
        for (unsigned r = 0; r < h; ++r) {
            auto s = plane->sample(int(x) - 1, int(y + r));
            src_le[r] = s ? int(*s) : defaultVal;
        }
    }

    int a = 0, b = 0, shift = 16;
    get_ipc_linear(dst.data(), src_up.data(), src_le.data(), &a, &b, &shift, is_above, is_left, int(w), int(h), int(bitDepth), int(ipcFlag), int(chType), ipc_size);
    const auto traceIndex=std::size_t(traceY)*w+traceX;
    if(trace&&traceX<w&&traceY<h&&traceIndex<dst.size()){
        trace->before=dst[traceIndex];trace->a=a;trace->b=b;trace->shift=shift;trace->filterIndex=ipcFlag;trace->above=src_up;trace->left=src_le;
    }

    const int max_val = (1 << bitDepth) - 1;
    if (chType == 0) {
        for (std::size_t i = 0; i < dst.size(); ++i) {
            int temp_val = int(((std::int64_t(a) * dst[i]) >> (shift >= 0 ? shift : 0)) + b);
            dst[i] = unsigned(std::clamp(temp_val, 0, max_val));
        }
    } else if (a == 0) {
        unsigned p = unsigned(std::clamp(b, 0, max_val));
        std::fill(dst.begin(), dst.end(), p);
    }
    if(trace&&traceX<w&&traceY<h&&traceIndex<dst.size()){trace->after=dst[traceIndex];trace->available=true;}
}
}
