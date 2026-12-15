#pragma once
#include "partition.h"
#include "privacy_map.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace sqa {
struct MotionVector {
    int x{},y{};
    bool operator==(const MotionVector&) const = default;
};
inline MotionVector scaleMotionDistance(MotionVector mv,std::int64_t targetDistance,std::int64_t sourceDistance) {
    if(!sourceDistance || std::abs(sourceDistance)>=256 || std::abs(targetDistance)>=256)
        throw std::invalid_argument("Invalid temporal picture distance");
    auto scale=[&](int component){
        const auto product=std::int64_t(component)*targetDistance*(16384/sourceDistance);
        const auto magnitude=(std::abs(product)+8192)>>14;
        return int(std::clamp(product<0?-magnitude:magnitude,std::int64_t(-32768),std::int64_t(32767)));
    };
    return {scale(mv.x),scale(mv.y)};
}
struct MotionSample {
    std::array<MotionVector,2> mv{};
    std::array<int,2> refIndex{{-1,-1}};
    // BGC travels with spatial/HMVP candidates; motion duplicate tests still
    // compare only references and vectors, as in the reference decoder.
    std::optional<unsigned> bgcIndex;
    bool valid(unsigned list) const {return list<2 && refIndex[list]>=0;}
    bool anyReference() const {return valid(0) || valid(1);}
    bool operator==(const MotionSample& other) const {
        for(unsigned list=0;list<2;++list) {
            if(refIndex[list]!=other.refIndex[list])return false;
            if(refIndex[list]>=0 && mv[list]!=other.mv[list])return false;
        }
        return true;
    }
};

// Motion from a reference picture after temporal scaling into the current
// picture's reference-list domain. Empty cells represent intra/unavailable
// colocated motion. Raw reference-picture motion must not be inserted here
// before the caller has applied the normative temporal scaling step.
class ScaledTemporalMotionPlane {
    unsigned widthInScu_{},heightInScu_{};
    std::vector<std::optional<MotionSample>> samples_;
    std::vector<std::optional<MotionSample>> etmvpSamples_;
    std::vector<std::optional<MotionSample>> extendedSamples_;
    std::shared_ptr<PrivacyMap> sourcePrivacy_,consumerPrivacy_;
    bool privacyAllows(unsigned x,unsigned y)const{
        return !sourcePrivacy_ || !consumerPrivacy_ || consumerPrivacy_->readLevel()>=sourcePrivacy_->level(x*4,y*4);
    }
public:
    void bindPrivacySource(std::shared_ptr<PrivacyMap> map){sourcePrivacy_=std::move(map);}
    void bindPrivacyConsumer(std::shared_ptr<PrivacyMap> map){consumerPrivacy_=std::move(map);}
    ScaledTemporalMotionPlane()=default;
    ScaledTemporalMotionPlane(unsigned pictureWidth,unsigned pictureHeight)
        :widthInScu_((pictureWidth+3)/4),heightInScu_((pictureHeight+3)/4),samples_(std::size_t(widthInScu_)*heightInScu_) {
        if(!pictureWidth || !pictureHeight)throw std::invalid_argument("Invalid temporal motion dimensions");
    }
    unsigned widthInScu() const{return widthInScu_;}
    unsigned heightInScu() const{return heightInScu_;}
    std::optional<MotionSample> at(unsigned x,unsigned y) const {
        if(x>=widthInScu_ || y>=heightInScu_)return std::nullopt;
        if(!privacyAllows(x,y))return std::nullopt;
        return samples_[std::size_t(y)*widthInScu_+x];
    }
    void set(unsigned x,unsigned y,const MotionSample& value) {
        if(x>=widthInScu_ || y>=heightInScu_)throw std::out_of_range("Temporal motion cell outside picture");
        samples_[std::size_t(y)*widthInScu_+x]=value;
    }
    std::optional<MotionSample> atEtmvp(unsigned x,unsigned y) const {
        if(etmvpSamples_.empty())return at(x,y);
        if(x>=widthInScu_ || y>=heightInScu_)return std::nullopt;
        if(!privacyAllows(x,y))return std::nullopt;
        return etmvpSamples_[std::size_t(y)*widthInScu_+x];
    }
    void setEtmvp(unsigned x,unsigned y,const MotionSample& value) {
        if(x>=widthInScu_ || y>=heightInScu_)throw std::out_of_range("ETMVP temporal cell outside picture");
        if(etmvpSamples_.empty())etmvpSamples_.resize(samples_.size());
        etmvpSamples_[std::size_t(y)*widthInScu_+x]=value;
    }
    std::optional<MotionSample> atExtended(unsigned x,unsigned y) const {
        if(extendedSamples_.empty())return at(x,y);
        if(x>=widthInScu_ || y>=heightInScu_)return std::nullopt;
        if(!privacyAllows(x,y))return std::nullopt;
        return extendedSamples_[std::size_t(y)*widthInScu_+x];
    }
    void setExtended(unsigned x,unsigned y,const MotionSample& value) {
        if(x>=widthInScu_ || y>=heightInScu_)throw std::out_of_range("Extended temporal cell outside picture");
        if(extendedSamples_.empty())extendedSamples_.resize(samples_.size());
        extendedSamples_[std::size_t(y)*widthInScu_+x]=value;
    }
};

struct EtmvpMotionField {
    unsigned widthInScu{},heightInScu{};
    unsigned referenceX{},referenceY{};
    unsigned selectedOffset{};
    unsigned candidateIndex{};
    std::array<unsigned,5> candidateOffsets{};
    MotionSample firstStage;
    bool subTmvpDerivationRetained{};
    std::array<std::pair<unsigned,unsigned>,4> subTmvpPositions{};
    std::array<bool,4> subTmvpTemporalAvailable{};
    std::array<MotionSample,4> subTmvpCorners{};
    std::vector<MotionSample> samples;
    const MotionSample& at(unsigned x,unsigned y) const {
        if(x>=widthInScu || y>=heightInScu)throw std::out_of_range("ETMVP field cell outside CU");
        return samples.at(std::size_t(y)*widthInScu+x);
    }
};

inline MotionSample deriveEtmvpFirstStageFromScaledLeft(unsigned pictureType,const std::optional<MotionSample>& leftBottom) {
    if(pictureType!=2 && pictureType!=3)throw std::invalid_argument("ETMVP first stage requires P/B picture");
    MotionSample out=leftBottom.value_or(MotionSample{});
    // Reference indices above zero require DOI-based scaling before this helper.
    // Reject them instead of silently treating an unscaled neighbor as ref0.
    for(auto ref:out.refIndex)if(ref>0)throw std::invalid_argument("ETMVP left motion must be scaled to active ref0 domain");
    if(pictureType==2 && !out.valid(0)) {
        out.mv[0]={0,0};out.refIndex[0]=0;
        out.mv[1]={0,0};out.refIndex[1]=-1;
    } else if(pictureType==3 && !out.anyReference()) {
        out.mv[0]={0,0};out.mv[1]={0,0};out.refIndex[0]=0;out.refIndex[1]=0;
    }
    return out;
}

inline std::pair<unsigned,unsigned> etmvpColocatedScu(unsigned xScu,unsigned yScu,unsigned widthInScu,unsigned heightInScu) {
    if(!widthInScu || !heightInScu || xScu>=widthInScu || yScu>=heightInScu)
        throw std::invalid_argument("Invalid colocated SCU position");
    const unsigned xBase=xScu&~3u,yBase=yScu&~3u;
    unsigned x=xBase+2,y=yBase+2;
    if(x>=widthInScu)x=(xBase+widthInScu)>>1;
    if(y>=heightInScu)y=(yBase+heightInScu)>>1;
    return {x,y};
}

inline EtmvpMotionField deriveSubTmvpPField(const CodingNode& node,const ScaledTemporalMotionPlane& temporal,const MotionSample& fallback) {
    if(node.width<16 || node.height<16 || node.width%8 || node.height%8)
        throw std::invalid_argument("Invalid SBTMVP geometry");
    std::array<MotionSample,4> corners;
    EtmvpMotionField field;field.firstStage=fallback;field.subTmvpDerivationRetained=true;
    for(unsigned k=0;k<4;++k){
        const auto [x,y]=etmvpColocatedScu(node.x/4+(k%2)*(node.width/4-1),node.y/4+(k/2)*(node.height/4-1),temporal.widthInScu(),temporal.heightInScu());
        const auto candidate=temporal.atExtended(x,y);
        corners[k]=candidate && (candidate->valid(0) || candidate->valid(1))?*candidate:fallback;
        field.subTmvpPositions[k]={x,y};
        field.subTmvpTemporalAvailable[k]=candidate && (candidate->valid(0) || candidate->valid(1));
    }
    field.subTmvpCorners=corners;field.widthInScu=node.width/4;field.heightInScu=node.height/4;
    for(unsigned y=0;y<field.heightInScu;++y)for(unsigned x=0;x<field.widthInScu;++x)
        field.samples.push_back(corners[(y>=field.heightInScu/2)*2+(x>=field.widthInScu/2)]);
    return field;
}

inline std::pair<unsigned,unsigned> awpColocatedScu(unsigned xScu, unsigned yScu, unsigned cuWScu, unsigned cuHScu,
                                                   unsigned picWidthInScu, unsigned picHeightInScu, unsigned maxCuwhScu) {
    int bx = int(xScu) + int(cuWScu);
    int by = int(yScu) + int(cuHScu);
    int tempX = int(xScu);
    int tempY = int(yScu);
    if ((tempX / int(maxCuwhScu)) != (bx / int(maxCuwhScu)) || bx >= int(picWidthInScu)) {
        bx = bx - 1;
    }
    if ((tempY / int(maxCuwhScu)) != (by / int(maxCuwhScu)) || by >= int(picHeightInScu)) {
        by = by - 1;
    }
    int xpos = (bx & ~3) + 2;
    int ypos = (by & ~3) + 2;
    if (ypos >= int(picHeightInScu)) {
        ypos = ((by & ~3) + int(picHeightInScu)) >> 1;
    }
    if (xpos >= int(picWidthInScu)) {
        xpos = ((bx & ~3) + int(picWidthInScu)) >> 1;
    }
    return { unsigned(xpos), unsigned(ypos) };
}

inline std::pair<unsigned,unsigned> etmvpReferenceBlockPosition(const CodingNode& node,unsigned pictureWidth,unsigned pictureHeight,unsigned ctuSize) {
    if(!node.width || !node.height || !pictureWidth || !pictureHeight || !ctuSize || node.width>ctuSize || node.height>ctuSize || node.width>pictureWidth || node.height>pictureHeight)
        throw std::invalid_argument("Invalid ETMVP block geometry");
    const unsigned ctuX=(node.x/ctuSize)*ctuSize,ctuY=(node.y/ctuSize)*ctuSize;
    const unsigned maxX=std::min(ctuX+ctuSize-node.width,pictureWidth-node.width);
    const unsigned maxY=std::min(ctuY+ctuSize-node.height,pictureHeight-node.height);
    if(maxX<ctuX || maxY<ctuY)throw std::invalid_argument("ETMVP CU does not fit CTU/picture");
    const unsigned alignedX=((node.x+4)>>3)<<3,alignedY=((node.y+4)>>3)<<3;
    return {std::clamp(alignedX,ctuX,maxX),std::clamp(alignedY,ctuY,maxY)};
}

inline EtmvpMotionField deriveEtmvpMotionField(unsigned pictureType,const CodingNode& node,unsigned pictureWidth,unsigned pictureHeight,
                                               unsigned ctuSize,unsigned candidateIndex,const MotionSample& firstStage,
                                               const ScaledTemporalMotionPlane& temporal) {
    if((pictureType!=2 && pictureType!=3) || candidateIndex>=5 || node.width<8 || node.height<8 || node.width%4 || node.height%4)
        throw std::invalid_argument("Invalid ETMVP derivation parameters");
    if(temporal.widthInScu()!=(pictureWidth+3)/4 || temporal.heightInScu()!=(pictureHeight+3)/4)
        throw std::invalid_argument("Temporal motion plane dimensions do not match picture");
    const unsigned ctuX=(node.x/ctuSize)*ctuSize,ctuY=(node.y/ctuSize)*ctuSize;
    const unsigned maxPelX=std::min(ctuX+ctuSize-1,pictureWidth-1),maxPelY=std::min(ctuY+ctuSize-1,pictureHeight-1);
    auto [baseX,baseY]=etmvpReferenceBlockPosition(node,pictureWidth,pictureHeight,ctuSize);
    auto temporalAtPel=[&](int x,int y){
        const auto px=unsigned(std::clamp(x,int(ctuX),int(maxPelX))),py=unsigned(std::clamp(y,int(ctuY),int(maxPelY)));
        auto [cx,cy]=etmvpColocatedScu(px>>2,py>>2,temporal.widthInScu(),temporal.heightInScu());
        return temporal.atEtmvp(cx,cy).value_or(MotionSample{});
    };
    std::array<unsigned,5> valid{};unsigned count=1,last=0;
    auto different=[&](int x0,int y0,int x1,int y1){return temporalAtPel(x0,y0)!=temporalAtPel(x1,y1);};
    if(baseY+node.height+8<=ctuY+ctuSize && baseY+node.height+8<=pictureHeight) {
        if(different(int(baseX),int(baseY),int(baseX),int(baseY+node.height)) ||
           different(int(baseX+node.width-1),int(baseY),int(baseX+node.width-1),int(baseY+node.height)))valid[count++]=last=3;
    }
    if(baseX+node.width+8<=ctuX+ctuSize && baseX+node.width+8<=pictureWidth) {
        if(different(int(baseX),int(baseY),int(baseX+node.width),int(baseY)) ||
           different(int(baseX),int(baseY+node.height-1),int(baseX+node.width),int(baseY+node.height-1)))valid[count++]=last=1;
    }
    if(baseY>=ctuY+8) {
        if(different(int(baseX),int(baseY)-1,int(baseX),int(baseY+node.height-1)) ||
           different(int(baseX+node.width-1),int(baseY)-1,int(baseX+node.width-1),int(baseY+node.height-1)))valid[count++]=last=4;
    }
    if(baseX>=ctuX+8) {
        if(different(int(baseX)-1,int(baseY),int(baseX+node.width-1),int(baseY)) ||
           different(int(baseX)-1,int(baseY+node.height-1),int(baseX+node.width-1),int(baseY+node.height-1)))valid[count++]=last=2;
    }
    while(count<valid.size())valid[count++]=last;
    constexpr std::array<int,5> offsetX{{0,8,-8,0,0}},offsetY{{0,0,0,8,-8}};
    const unsigned selected=valid[candidateIndex];
    const int referenceX=int(baseX)+offsetX[selected],referenceY=int(baseY)+offsetY[selected];
    EtmvpMotionField out;out.widthInScu=node.width/4;out.heightInScu=node.height/4;out.referenceX=unsigned(referenceX);out.referenceY=unsigned(referenceY);out.selectedOffset=selected;out.candidateOffsets=valid;out.firstStage=firstStage;
    out.samples.reserve(std::size_t(out.widthInScu)*out.heightInScu);
    out.candidateIndex=candidateIndex;
    for(unsigned y=0;y<out.heightInScu;++y)for(unsigned x=0;x<out.widthInScu;++x) {
        const auto px=unsigned(std::clamp(referenceX+int(x*4),int(ctuX),int(maxPelX))),py=unsigned(std::clamp(referenceY+int(y*4),int(ctuY),int(maxPelY)));
        auto [cx,cy]=etmvpColocatedScu(px>>2,py>>2,temporal.widthInScu(),temporal.heightInScu());
        auto motion=temporal.atEtmvp(cx,cy);
        out.samples.push_back(motion && motion->anyReference()?*motion:firstStage);
    }
    return out;
}
}
