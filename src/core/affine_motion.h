#pragma once
#include "motion.h"
#include "privacy_map.h"
#include <bit>

namespace sqa {
// Spatial motion is stored at quarter-sample precision; affine control points
// use 1/16 samples. Never mix this map with temporally scaled reference motion.
inline int roundMotion(std::int64_t value,unsigned shift) {
    if(!shift)return int(value);
    const auto magnitude=(std::abs(value)+(std::int64_t(1)<<(shift-1)))>>shift;
    return int(value<0?-magnitude:magnitude);
}
struct AffineMotion {
    unsigned vertices=2;
    int referenceIndex=0;
    int referenceIndex1=-1;
    std::array<MotionVector,3> controls{};
    std::array<MotionVector,3> controls1{};
    // Merge-candidate provenance: 0 inherited F/G/C/A/D, 1 constructed
    // model 0..5, 2 normative zero padding. Not part of motion arithmetic.
    unsigned candidateSourceKind{2};
    int candidateSourceIndex{-1};
    std::optional<unsigned> bgcIndex;

    int refIndex(unsigned list=0) const { return list==0 ? referenceIndex : referenceIndex1; }
    void setRefIndex(unsigned list, int ref) {
        if(list==0) referenceIndex=ref;
        else referenceIndex1=ref;
    }
    const std::array<MotionVector,3>& getControls(unsigned list=0) const {
        return list==0 ? controls : controls1;
    }
    std::array<MotionVector,3>& getControls(unsigned list=0) {
        return list==0 ? controls : controls1;
    }
};
inline std::pair<unsigned,unsigned> affineSubblockPosition(const CodingNode& node,const AffineMotion& affine,unsigned x,unsigned y,unsigned subBlockSize=4) {
    if(x==0 && y==0)return {0,0};
    if(x+subBlockSize==node.width && y==0)return {node.width,0};
    if(x==0 && y+subBlockSize==node.height && affine.vertices==3)return {0,node.height};
    return {x+subBlockSize/2,y+subBlockSize/2};
}
inline MotionVector affineSubblockMotion(const CodingNode& node,const AffineMotion& affine,unsigned x,unsigned y,unsigned list=0,unsigned subBlockSize=4) {
    const auto& cp=(list==0?affine.controls:affine.controls1);
    const auto hx=(std::int64_t(cp[1].x)-cp[0].x)*128/int(node.width);
    const auto hy=(std::int64_t(cp[1].y)-cp[0].y)*128/int(node.width);
    const auto vx=affine.vertices==3?(std::int64_t(cp[2].x)-cp[0].x)*128/int(node.height):-hy;
    const auto vy=affine.vertices==3?(std::int64_t(cp[2].y)-cp[0].y)*128/int(node.height):hx;
    const auto [px,py]=affineSubblockPosition(node,affine,x,y,subBlockSize);
    return {std::clamp(roundMotion(std::int64_t(cp[0].x)*128+hx*px+vx*py,7),-131072,131071),
            std::clamp(roundMotion(std::int64_t(cp[0].y)*128+hy*px+vy*py,7),-131072,131071)};
}
// Normative sub-block motion field for one affine CU, at 1/16 sample precision.
// This mirrors predictAffinePBlock exactly (same positions, same arithmetic
// shifts, same sign-magnitude rounding) so the motion map published for later
// CUs always agrees with the samples actually used for prediction.
inline std::vector<MotionVector> affineSubblockField(const CodingNode& node,const AffineMotion& affine,unsigned list=0,unsigned subBlockSize=4) {
    const auto& cp=affine.getControls(list);
    const int cuWidth=int(node.width),cuHeight=int(node.height);
    const int log2Cuw=std::countr_zero(node.width),log2Cuh=std::countr_zero(node.height);
    const std::int32_t mvScaleHor=std::int32_t(cp[0].x)<<7;
    const std::int32_t mvScaleVer=std::int32_t(cp[0].y)<<7;
    const std::int32_t dmvHorX=((std::int32_t(cp[1].x)-std::int32_t(cp[0].x))<<7)>>log2Cuw;
    const std::int32_t dmvHorY=((std::int32_t(cp[1].y)-std::int32_t(cp[0].y))<<7)>>log2Cuw;
    std::int32_t dmvVerX=0,dmvVerY=0;
    if(affine.vertices==3){
        dmvVerX=((std::int32_t(cp[2].x)-std::int32_t(cp[0].x))<<7)>>log2Cuh;
        dmvVerY=((std::int32_t(cp[2].y)-std::int32_t(cp[0].y))<<7)>>log2Cuh;
    }else{
        dmvVerX=-dmvHorY;
        dmvVerY=dmvHorX;
    }
    const unsigned wInScu=node.width/4,hInScu=node.height/4;
    std::vector<MotionVector> out(std::size_t(wInScu)*hInScu);
    const int sub=int(subBlockSize);
    for(int h=0;h<cuHeight;h+=sub)for(int w=0;w<cuWidth;w+=sub){
        int posX=w+sub/2,posY=h+sub/2;
        if(w==0 && h==0){posX=0;posY=0;}
        else if(w+sub==cuWidth && h==0){posX=cuWidth;posY=0;}
        else if(w==0 && h+sub==cuHeight && affine.vertices==3){posX=0;posY=cuHeight;}
        const std::int32_t tmpHor=mvScaleHor+dmvHorX*posX+dmvVerX*posY;
        const std::int32_t tmpVer=mvScaleVer+dmvHorY*posX+dmvVerY*posY;
        constexpr int add=1<<6;
        std::int32_t roundedHor=(tmpHor>=0)?((tmpHor+add)>>7):-((-tmpHor+add)>>7);
        std::int32_t roundedVer=(tmpVer>=0)?((tmpVer+add)>>7):-((-tmpVer+add)>>7);
        roundedHor=std::clamp(roundedHor,-131072,131071);
        roundedVer=std::clamp(roundedVer,-131072,131071);
        for(int dy=0;dy<sub/4;++dy)for(int dx=0;dx<sub/4;++dx)
            out[std::size_t(h/4+dy)*wInScu+(w/4+dx)]=MotionVector{int(roundedHor),int(roundedVer)};
    }
    return out;
}
struct SpatialMotionBlock {
    CodingNode geometry;
    std::optional<AffineMotion> affine;
    std::vector<MotionSample> samples;
};
class SpatialMotionMap {
    unsigned width_,height_,stride_;
    std::vector<unsigned> cells_;
    std::vector<SpatialMotionBlock> blocks_;
    std::shared_ptr<PrivacyMap> privacy_;
public:
    SpatialMotionMap(unsigned width,unsigned height,std::shared_ptr<PrivacyMap> privacy={}):width_(width),height_(height),stride_((width+3)/4),cells_(stride_*((height+3)/4)),privacy_(std::move(privacy)){}
    const std::vector<SpatialMotionBlock>& blocks()const{return blocks_;}
    const SpatialMotionBlock* block(int x,int y)const {
        if(x<0 || y<0 || unsigned(x)>=width_ || unsigned(y)>=height_)return nullptr;
        if(privacy_ && !privacy_->allows(unsigned(x),unsigned(y)))return nullptr;
        const auto index=cells_[(unsigned(y)/4)*stride_+unsigned(x)/4];
        return index?&blocks_[index-1]:nullptr;
    }
    std::optional<MotionSample> at(int x,int y)const {
        const auto* owner=block(x,y);if(!owner)return std::nullopt;
        const auto& g=owner->geometry;
        return owner->samples.at((unsigned(y)-g.y)/4*(g.width/4)+(unsigned(x)-g.x)/4);
    }
    void publish(SpatialMotionBlock block) {
        const auto g=block.geometry;
        if(g.x%4 || g.y%4 || !g.width || !g.height || g.width%4 || g.height%4 || g.x+g.width>width_ || g.y+g.height>height_ || block.samples.size()!=std::size_t(g.width/4)*(g.height/4))throw std::invalid_argument("Invalid spatial motion block");
        for(unsigned y=g.y;y<g.y+g.height;y+=4)for(unsigned x=g.x;x<g.x+g.width;x+=4)if(cells_[(y/4)*stride_+x/4])throw std::logic_error("Spatial motion overlap");
        blocks_.push_back(std::move(block));
        for(unsigned y=g.y;y<g.y+g.height;y+=4)for(unsigned x=g.x;x<g.x+g.width;x+=4)cells_[(y/4)*stride_+x/4]=unsigned(blocks_.size());
    }
};
// 5.4.6.7.8.7.2–4. P/List0/List1 candidate construction, including inherited
// affine owners, six spatial/temporal combinations and normative zero padding.
inline AffineMotion deriveAffineCandidate(const CodingNode& node,unsigned ctuSize,unsigned index,const SpatialMotionMap& map,const std::optional<MotionSample>& temporal,std::vector<AffineMotion>* retained=nullptr) {
    if(index>4 || node.width<16 || node.height<16)throw std::invalid_argument("Invalid affine candidate request");
    const int x=int(node.x),y=int(node.y),w=int(node.width),h=int(node.height);
    const std::array<std::pair<int,int>,7> positions{{{x-1,y},{x,y-1},{x+w,y-1},{x-1,y-1},{x-1,y+h},{x-1,y+h-1},{x+w-1,y-1}}};
    std::vector<AffineMotion> candidates;
    std::vector<const SpatialMotionBlock*> inherited;
    unsigned sourceIndex=0;
    for(unsigned p:{5u,6u,2u,0u,3u}) {
        const unsigned inheritedSource=sourceIndex++;
        const auto* owner=map.block(positions[p].first,positions[p].second);
        if(!owner || !owner->affine || std::find(inherited.begin(),inherited.end(),owner)!=inherited.end())continue;
        inherited.push_back(owner);
        const auto& g=owner->geometry;
        const bool boundary=node.y%ctuSize==0 && g.y+g.height==node.y;
        const auto vertices=boundary?2u:owner->affine->vertices;
        AffineMotion out;out.vertices=vertices;
        if(owner->affine->referenceIndex>=0 && owner->affine->referenceIndex1>=0)
            out.bgcIndex=owner->affine->bgcIndex;
        out.candidateSourceKind=0;out.candidateSourceIndex=int(inheritedSource);
        for(unsigned list=0;list<2;++list){
            const int ref=owner->affine->refIndex(list);
            if(ref<0){
                out.setRefIndex(list, -1);
                continue;
            }
            out.setRefIndex(list, ref);
            const auto a=map.at(g.x,boundary?g.y+g.height-1:g.y)->mv[list];
            const auto b=map.at(g.x+g.width-1,boundary?g.y+g.height-1:g.y)->mv[list];
            const auto c=map.at(g.x,g.y+g.height-1)->mv[list];
            const auto hx=(std::int64_t(b.x)-a.x)*128/int(g.width),hy=(std::int64_t(b.y)-a.y)*128/int(g.width);
            const auto vx=vertices==3?(std::int64_t(c.x)-a.x)*128/int(g.height):-hy;
            const auto vy=vertices==3?(std::int64_t(c.y)-a.y)*128/int(g.height):hx;
            auto& ctrl=out.getControls(list);
            for(unsigned i=0;i<vertices;++i){
                const int dx=x-int(g.x)+(i==1?w:0),dy=(boundary?0:y-int(g.y))+(i==2?h:0);
                ctrl[i]={std::clamp(roundMotion(std::int64_t(a.x)*128+hx*dx+vx*dy,7)*4,-131072,131071),std::clamp(roundMotion(std::int64_t(a.y)*128+hy*dx+vy*dy,7)*4,-131072,131071)};
            }
        }
        candidates.push_back(out);if(candidates.size()==2)break;
    }
    auto first=[&](std::initializer_list<unsigned> locations)->std::optional<MotionSample>{for(auto p:locations){auto m=map.at(positions[p].first,positions[p].second);if(m && (m->valid(0) || m->valid(1)))return m;}return std::nullopt;};
    const std::array<std::optional<MotionSample>,4> cp{{first({0,1,3}),first({6,2}),first({5}),temporal}};
    const std::array<std::array<unsigned,3>,6> combinations{{{0,1,2},{0,1,3},{0,2,3},{1,2,3},{0,1,0},{0,2,0}}};
    for(unsigned model=0;model<6 && candidates.size()<5;++model){
        const auto ids=combinations[model];const unsigned count=model<4?3:2;
        bool allCpValid=true;
        for(unsigned i=0;i<count;++i)if(!cp[ids[i]]){allCpValid=false;break;}
        if(!allCpValid)continue;
        bool validModel[2]={false,false};int modelRef[2]={-1,-1};
        for(unsigned list=0;list<2;++list){
            bool ok=true;int ref=-1;
            for(unsigned i=0;i<count;++i){
                const auto& m=cp[ids[i]];
                if(!m->valid(list)){ok=false;break;}
                if(i==0)ref=m->refIndex[list];
                else if(ref!=m->refIndex[list]){ok=false;break;}
            }
            if(ok && ref>=0){validModel[list]=true;modelRef[list]=ref;}
        }
        if(!validModel[0] && !validModel[1])continue;
        AffineMotion out;out.vertices=count;
        if(validModel[0] && validModel[1])out.bgcIndex=cp[model==3?1:0]->bgcIndex;
        out.candidateSourceKind=1;out.candidateSourceIndex=int(model);
        for(unsigned list=0;list<2;++list){
            if(validModel[list]){
                out.setRefIndex(list,modelRef[list]);
                // The model formulas below address the four canonical corner
                // identities, not positions inside the three-entry ids list.
                // In particular mv(3) is the temporal corner (not ids[3]).
                auto mv=[&](unsigned i){return cp.at(i)->mv[list];};
                auto combine=[](MotionVector a,MotionVector b,MotionVector c){return MotionVector{a.x+b.x-c.x,a.y+b.y-c.y};};
                auto& ctrl=out.getControls(list);
                if(model==0)ctrl={mv(0),mv(1),mv(2)};
                else if(model==1)ctrl={mv(0),mv(1),combine(mv(0),mv(3),mv(1))};
                else if(model==2)ctrl={mv(0),combine(mv(0),mv(3),mv(2)),mv(2)};
                else if(model==3)ctrl={combine(mv(1),mv(2),mv(3)),mv(1),mv(2)};
                else if(model==4)ctrl={mv(0),mv(1),{}};
                else if(model==5){const auto a=mv(0),b=mv(2);ctrl={a,MotionVector{roundMotion((std::int64_t(b.y)-a.y)*128*w/h+std::int64_t(a.x)*128,7),roundMotion(-(std::int64_t(b.x)-a.x)*128*w/h+std::int64_t(a.y)*128,7)},{}};}
                for(auto& m:ctrl){m.x=std::clamp(m.x*4,-131072,131071);m.y=std::clamp(m.y*4,-131072,131071);}
            }else{
                out.setRefIndex(list,-1);
                out.getControls(list)={};
            }
        }
        candidates.push_back(out);
    }
    if(retained){*retained=candidates;retained->resize(5);}
    return index<candidates.size()?candidates[index]:AffineMotion{};
}
template<class Adaptive,class Bypass>
AffineMotion readAffineMotion(const CodingNode& node,unsigned ctuSize,bool umve,const SpatialMotionMap& map,const std::optional<MotionSample>& temporal,Adaptive adaptive,Bypass bypass,unsigned* selectedIndex=nullptr,std::vector<AffineMotion>* retained=nullptr) {
    unsigned index=0;while(index<4 && !adaptive(431+index,"cu_affine_cand_index"))++index;
    if(selectedIndex)*selectedIndex=index;
    auto out=deriveAffineCandidate(node,ctuSize,index,map,temporal,retained);
    if(umve)for(unsigned cp=0;cp<2;++cp){
        const auto suffix=std::to_string(cp);unsigned step=0;
        if(!adaptive(66,"affine_umve_step_index"+suffix)){step=1;while(step<4 && !bypass("affine_umve_step_index"+suffix))++step;}
        const unsigned dir=unsigned(adaptive(67,"affine_umve_dir_index"+suffix))*2+unsigned(adaptive(68,"affine_umve_dir_index"+suffix));
        const int delta=((dir%2)?-1:1)*(1<<step);
        if(out.referenceIndex>=0){
            auto& value=dir<2?out.controls[cp].x:out.controls[cp].y;
            value=std::clamp(value+delta,-131072,131071);
        }
        if(out.referenceIndex1>=0){
            auto& value=dir<2?out.controls1[cp].x:out.controls1[cp].y;
            value=std::clamp(value+delta,-131072,131071);
        }
    }
    return out;
}
}
