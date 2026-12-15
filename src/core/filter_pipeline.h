#pragma once
#include "lcu.h"
#include "deblocking.h"
#include "esao.h"
#include "alf.h"
#include "regional_filters.h"

namespace sqa {
// 5.4.11.4: no-residual inter boundaries may bypass filtering only when
// their reference pictures and quarter-sample motion differ by < one pixel.
inline EdgeMap derivePictureEdges(const FirstLcuPrefix& frame,unsigned width,unsigned height) {
    EdgeMap edges(width,height);
    auto hor=[&](unsigned x,unsigned y,unsigned w,EdgeFilterType type){
        if(y && y%8==0)for(unsigned i=0;i<w/4 && x/4+i<edges.widthInScu && y/4<edges.heightInScu;++i){if(edges.hor(x/4+i,y/4)!=EdgeFilterType::None)break;edges.setHor(x/4+i,y/4,type);}
    };
    auto ver=[&](unsigned x,unsigned y,unsigned h,EdgeFilterType type){
        if(x && x%8==0)for(unsigned i=0;i<h/4 && x/4<edges.widthInScu && y/4+i<edges.heightInScu;++i){if(edges.ver(x/4,y/4+i)!=EdgeFilterType::None)break;edges.setVer(x/4,y/4+i,type);}
    };
    auto leaf=[&](const CodingNode& n,const std::optional<IntraToolPrefix>& tools){
        if(tools && tools->dtReached && tools->dt.split)for(unsigned i=1;i<4;++i){
            if(tools->dt.horizontal)hor(n.x,n.y+n.height/4*i,n.width,EdgeFilterType::LumaOnly);
            else ver(n.x+n.width/4*i,n.y,n.height,EdgeFilterType::LumaOnly);
        }
        hor(n.x,n.y,n.width,EdgeFilterType::All);ver(n.x,n.y,n.height,EdgeFilterType::All);
    };
    if(!frame.firstLeafPath.empty())leaf(frame.firstLeafPath.back().geometry,frame.intraTools);
    for(const auto& l:frame.followingLeaves)if(l.reconstructed && !l.path.empty())leaf(l.path.back().geometry,l.tools);
    for(const auto& l:frame.interLeaves)if(!l.pbtTransforms.empty()) {
        hor(l.geometry.x,l.geometry.y+l.geometry.height/2,l.geometry.width,EdgeFilterType::LumaOnly);
        ver(l.geometry.x+l.geometry.width/2,l.geometry.y,l.geometry.height,EdgeFilterType::LumaOnly);
    }
    auto interAt=[&](int x,int y)->const DecodedInterLeaf*{for(const auto& l:frame.interLeaves){const auto& g=l.geometry;if(x>=int(g.x) && y>=int(g.y) && x<int(g.x+g.width) && y<int(g.y+g.height))return &l;}return nullptr;};
    auto zeroResidual=[](const DecodedInterLeaf& l){for(const auto& q:l.quantized)if(q && std::any_of(q->matrix.begin(),q->matrix.end(),[](auto v){return v!=0;}))return false;return true;};
    auto bypass=[&](int px,int py,int qx,int qy){
        const auto* p=interAt(px,py);const auto* q=interAt(qx,qy);
        if(!p || !q || !zeroResidual(*p) || !zeroResidual(*q) || !frame.spatialMotion)return false;
        const auto pm=frame.spatialMotion->at(px,py),qm=frame.spatialMotion->at(qx,qy);
        if(!pm || !qm)return false;
        if((!pm->valid(0) && !pm->valid(1)) || (!qm->valid(0) && !qm->valid(1)))return false;
        const bool identitiesAvailable=!frame.filterReferenceIdentities[0].empty() || !frame.filterReferenceIdentities[1].empty();
        auto matches=[&](bool swapped){
            for(unsigned list=0;list<2;++list){
                const unsigned other=swapped?1-list:list;
                if(pm->valid(list)!=qm->valid(other))return false;
                if(!pm->valid(list))continue;
                if(identitiesAvailable){
                    const auto& a=frame.filterReferenceIdentities[list];
                    const auto& b=frame.filterReferenceIdentities[other];
                    if(unsigned(pm->refIndex[list])>=a.size() || unsigned(qm->refIndex[other])>=b.size())throw std::runtime_error("Deblocking reference outside retained active list");
                    if(a[pm->refIndex[list]]!=b[qm->refIndex[other]])return false;
                }else if(swapped || pm->refIndex[list]!=qm->refIndex[other])return false;
                if(std::abs(pm->mv[list].x-qm->mv[other].x)>=4 || std::abs(pm->mv[list].y-qm->mv[other].y)>=4)return false;
            }
            return true;
        };
        return matches(false) || (identitiesAvailable && matches(true));
    };
    for(unsigned y=0;y<edges.heightInScu;++y)for(unsigned x=0;x<edges.widthInScu;++x){
        const auto at=std::size_t(y)*edges.widthInScu+x;
        if(x && bypass(int(x*4)-1,y*4,x*4,y*4)) {
            edges.skipVer[at]=1;
        }
        if(y && bypass(x*4,int(y*4)-1,x*4,y*4)) {
            edges.skipHor[at]=1;
        }
    }
    return edges;
}
struct FilteredPicture {
    std::array<SamplePlane,3> deblocked,sao,esao,ccsao,filtered;
    DeblockParams deblocking;
    EdgeMap edges{0,0};
    std::vector<DeblockLineDecision> deblockingDecisions;
    std::vector<AlfRegionData> alfRegions;
    std::array<bool,3> alfEnabled{};
    std::vector<SaoLcuParameters> saoParameters;
    std::vector<LcuFilterControls> lcuFilterControls;
    unsigned lcuSize{},lcuColumns{},lcuRows{};
    std::array<EsaoComponent,3> esaoParameters;
    std::array<CcsaoComponent,2> ccsaoParameters;
};
inline FilteredPicture filterDecodedPicture(const FirstLcuPrefix& decoded,const PicturePrefix& picture,const PictureParameters& parameters,const Sequence& sequence) {
    if(!decoded.issues.empty() || !decoded.decodedLuma || !decoded.decodedU || !decoded.decodedV || !decoded.decodedLuma->complete() || !decoded.decodedU->complete() || !decoded.decodedV->complete())throw std::runtime_error("Complete decoded planes required before filtering");
    FilteredPicture out{{*decoded.decodedLuma,*decoded.decodedU,*decoded.decodedV},{*decoded.decodedLuma,*decoded.decodedU,*decoded.decodedV},{*decoded.decodedLuma,*decoded.decodedU,*decoded.decodedV},{*decoded.decodedLuma,*decoded.decodedU,*decoded.decodedV},{*decoded.decodedLuma,*decoded.decodedU,*decoded.decodedV}};
    out.alfEnabled=picture.alf.enabled;
    DeblockParams deblocking;deblocking.qp=decoded.decodedQp.value_or(picture.qp);deblocking.dfType=parameters.deblockingType;
    deblocking.alphaCOffset=picture.alphaOffset;deblocking.betaOffset=picture.betaOffset;
    deblocking.chromaQpDeltaCb=picture.chromaDeltaCb;deblocking.chromaQpDeltaCr=picture.chromaDeltaCr;
    deblocking.lcuSize=1u<<sequence.lcuLog2;deblocking.lcuQps=decoded.lcuQps;
    deblocking.scuQps=decoded.scuQps;
    deblocking.disabled=parameters.deblockingDisabled;out.deblocking=deblocking;
    deblocking.dbr=picture.dbrDirections;for(const auto& direction:deblocking.dbr)validateDbrDirection(direction);
    out.deblocking=deblocking;
    out.edges=derivePictureEdges(decoded,picture.width,picture.height);
    if(!decoded.scuQps.empty()){
        const unsigned columns=(picture.width+3)/4;
        for(std::size_t cell=0;cell<decoded.scuQps.size();++cell)if(decoded.scuQps[cell]<0){
            const unsigned x=unsigned(cell%columns)*4,y=unsigned(cell/columns)*4;
            if(decoded.privacyPermission || sequence.privacyMode!=3 || !decoded.privacyMap || !decoded.privacyMap->level(x,y))
                throw std::runtime_error("Spatial CU QP missing outside withheld privacy region");
        }
    }
    if(decoded.privacyMap)for(unsigned y=0;y<out.edges.heightInScu;++y)for(unsigned x=0;x<out.edges.widthInScu;++x){
        const auto level=decoded.privacyMap->level(x*4,y*4);
        if(x && decoded.privacyMap->level(x*4-1,y*4)!=level)out.edges.setVer(x,y,EdgeFilterType::None);
        if(y && decoded.privacyMap->level(x*4,y*4-1)!=level)out.edges.setHor(x,y,EdgeFilterType::None);
        // Mode3 concealed owners contain uniform zero samples and no decoded
        // private QP. Do not invent a QP/decision for their internal edges.
        if(!decoded.privacyPermission && sequence.privacyMode==3 && level){
            if(x)out.edges.setVer(x,y,EdgeFilterType::None);
            if(y)out.edges.setHor(x,y,EdgeFilterType::None);
        }
    }
    if(!decoded.crossPatchLoopFilter)for(unsigned y=0;y<out.edges.heightInScu;++y)for(unsigned x=0;x<out.edges.widthInScu;++x){
        const auto available=[&](int nx,int ny){return patchFilterAvailable(decoded.lcuPatchIndices,false,picture.width,picture.height,deblocking.lcuSize,x*4,y*4,nx,ny);};
        if(x && !available(int(x*4)-1,y*4))out.edges.setVer(x,y,EdgeFilterType::None);
        if(y && !available(x*4,int(y*4)-1))out.edges.setHor(x,y,EdgeFilterType::None);
    }
    if(!deblocking.disabled)deblockPicture(out.deblocked[0],out.deblocked[1],out.deblocked[2],out.edges,deblocking,&out.deblockingDecisions);
    const unsigned ctu=1u<<sequence.lcuLog2;
    const auto expected=((picture.width+ctu-1)/ctu)*((picture.height+ctu-1)/ctu);
    if(decoded.lcuFilters.size()!=expected)throw std::runtime_error("Incomplete CTU filter controls");
    if(decoded.saoLcus.size()!=expected)throw std::runtime_error("Incomplete CTU SAO parameters");
    out.sao=out.deblocked;
    const unsigned cols=(picture.width+ctu-1)/ctu;
    out.saoParameters=decoded.saoLcus;
    out.lcuFilterControls=decoded.lcuFilters;
    out.lcuSize=ctu;out.lcuColumns=cols;out.lcuRows=(picture.height+ctu-1)/ctu;
    out.esaoParameters=picture.esao;out.ccsaoParameters=picture.ccsao;
    for(unsigned c=0;c<3;++c)applySaoPlane(out.sao[c],out.deblocked[c],decoded.saoLcus,c,ctu,cols,decoded.lcuPatchIndices,decoded.crossPatchLoopFilter);
    out.esao=out.sao;
    applyRegionalEsao(out.esao,decoded,picture,ctu);
    out.ccsao=out.esao;
    // CModel snapshots all CCSAO classifier planes immediately after DBK,
    // before either SAO or ESAO; offsets are added to the ESAO output.
    applyRegionalCcsao(out.ccsao,out.deblocked,decoded,picture,ctu);
    out.filtered=out.ccsao;
    applyRegionalAlf(out.filtered,decoded,picture,ctu,&out.alfRegions);
    return out;
}
}
