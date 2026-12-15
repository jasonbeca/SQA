#pragma once
#include "lcu.h"
#include "esao.h"
#include "alf.h"

namespace sqa {
struct AlfRegionData {
    unsigned component{},x{},y{},width{},height{};
    unsigned controlX{},controlY{};
    bool enabled{},enhanced{};
    std::optional<unsigned> classification,filterIndex;
    unsigned shift{};
    std::vector<std::int32_t> coefficients;
    std::vector<std::int32_t> effectiveCoefficients;
};
// All classifications read the immutable input to their stage. CTU controls
// select parameter sets; they never change already-produced neighboring samples.
inline void applyRegionalEsao(std::array<SamplePlane,3>& dst,const FirstLcuPrefix& decoded,
                              const PicturePrefix& picture,unsigned ctu) {
    const auto src=dst;
    const unsigned cols=(picture.width+ctu-1)/ctu;
    for(unsigned c=0;c<3;++c){
        const auto& config=picture.esao[c];if(!config.enabled)continue;
        const unsigned scale=c?2:1,w=dst[c].width(),h=dst[c].height(),depth=dst[c].bitDepth();
        auto input=src[c].samples();auto output=dst[c].mutableSamples();
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            const auto& control=decoded.lcuFilters.at((y*scale/ctu)*cols+x*scale/ctu);
            if(!control.esao[c])continue;
            const auto& set=config.sets.at(control.esaoSet[c]);
            const unsigned value=input[y*w+x];unsigned index=0;
            if(c==0){
                if(!x || !y || x+1==w || y+1==h)continue;
                bool neighborsAvailable=true;
                for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx)
                    if(!patchFilterAvailable(decoded.lcuPatchIndices,decoded.crossPatchLoopFilter,picture.width,picture.height,ctu,x,y,int(x)+dx,int(y)+dy) ||
                       (decoded.privacyMap && decoded.privacyMap->level(unsigned(int(x)+dx),unsigned(int(y)+dy))>decoded.privacyMap->level(x,y)))neighborsAvailable=false;
                if(!neighborsAvailable)continue;
                int count=set.lumaType?0:8;
                for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){
                    if(!dx && !dy)continue;
                    int neighbor=input[(int(y)+dy)*w+int(x)+dx];
                    count+=set.lumaType?(neighbor>int(value)):((neighbor>int(value))-(neighbor<int(value)));
                }
                index=((value*set.adaptive)>>depth)*(set.lumaType?9:17)+count;
            }else{
                if(set.adaptive>=96)throw std::runtime_error("Invalid ESAO band table index");
                const auto& t=esao_detail::tabEsaoChromaClassBit[set.adaptive];
                index=(value*t[1])>>(int(t[2])+int(depth)-10);
            }
            output[y*w+x]=std::uint16_t(std::clamp(int(value)+set.coefficients.at(index),0,(1<<depth)-1));
        }
    }
}

inline void applyRegionalCcsao(std::array<SamplePlane,3>& dst,const std::array<SamplePlane,3>& source,
                               const FirstLcuPrefix& decoded,const PicturePrefix& picture,unsigned ctu){
    const unsigned cols=(picture.width+ctu-1)/ctu;
    constexpr int dx[9]={-1,0,1,-1,0,1,-1,0,1};
    constexpr int dy[3][4]={{-1,0,2,4},{0,0,2,4},{1,1,2,4}};
    constexpr int edgeX[4][2]={{-1,1},{0,0},{-1,1},{1,-1}};
    auto luma=source[0].samples();const unsigned lw=source[0].width();
    for(unsigned c=1;c<3;++c){
        const auto& config=picture.ccsao[c-1];if(!config.enabled)continue;
        unsigned w=dst[c].width(),h=dst[c].height(),depth=dst[c].bitDepth();
        auto input=source[c].samples();auto output=dst[c].mutableSamples();
        for(unsigned y=1;y<h;++y)for(unsigned x=1;x<w;++x){
            const auto& control=decoded.lcuFilters.at((y*2/ctu)*cols+x*2/ctu);
            if(!control.ccsao[c-1])continue;
            const auto& set=config.sets.at(control.ccsaoSet[c-1]);
            const unsigned cx=(x*2/ctu)*ctu,cy=(y*2/ctu)*ctu;
            const auto available=[&](int nx,int ny){return patchFilterAvailable(decoded.lcuPatchIndices,decoded.crossPatchLoopFilter,picture.width,picture.height,ctu,cx,cy,nx,ny);};
            if((x*2==cx && !available(int(cx)-1,cy)) || (y*2==cy && !available(cx,int(cy)-1)))continue;
            const unsigned end=std::min((y*2/ctu+1)*ctu/2,h);
            const unsigned line=end<h && available(cx,end*2) && end-y<=4?end-y-1:0;
            bool privacyAvailable=true;
            auto get=[&](int ox,int oy){
                const unsigned nx=unsigned(int(x*2)+ox),ny=unsigned(int(y*2)+oy);
                if(decoded.privacyMap && decoded.privacyMap->level(nx,ny)>decoded.privacyMap->level(x*2,y*2))privacyAvailable=false;
                return int(luma[ny*lw+nx]);
            };
            unsigned index;
            if(!set.edgeMode){
                index=((get(dx[set.candidate],dy[set.candidate/3][line])*set.lumaBands)>>depth)*set.chromaBands;
                index+=(input[y*w+x]*set.chromaBands)>>depth;
            }else{
                const int center=get(0,dy[1][line]);
                auto classify=[&](int value){const int d=center-value,t=int(set.edgeThreshold);return d< -t?0:d<0?1:d<t?2:3;};
                int a=get(edgeX[set.edgeType][0],dy[set.edgeType?0:1][line]);
                int b=get(edgeX[set.edgeType][1],dy[set.edgeType?2:1][line]);
                unsigned band=set.edgeBandIndex<2?(center*(set.edgeBandIndex+1))>>depth:(input[y*w+x]*(set.edgeBandIndex-1))>>depth;
                index=band*16+classify(a)*4+classify(b);
            }
            if(privacyAvailable)output[y*w+x]=std::uint16_t(std::clamp(int(output[y*w+x])+set.offsets.at(index),0,(1<<depth)-1));
        }
    }
}

inline unsigned enhancedAlfRegion(unsigned x,unsigned y,unsigned w,unsigned h,unsigned ctu,unsigned order){
    constexpr unsigned regions[4][64]={
        {63,60,59,58,5,4,3,0,62,61,56,57,6,7,2,1,49,50,55,54,9,8,13,14,48,51,52,53,10,11,12,15,47,46,33,32,31,30,17,16,44,45,34,35,28,29,18,19,43,40,39,36,27,24,23,20,42,41,38,37,26,25,22,21},
        {42,43,44,47,48,49,62,63,41,40,45,46,51,50,61,60,38,39,34,33,52,55,56,59,37,36,35,32,53,54,57,58,26,27,28,31,10,9,6,5,25,24,29,30,11,8,7,4,22,23,18,17,12,13,2,3,21,20,19,16,15,14,1,0},
        {21,22,25,26,37,38,41,42,20,23,24,27,36,39,40,43,19,18,29,28,35,34,45,44,16,17,30,31,32,33,46,47,15,12,11,10,53,52,51,48,14,13,8,9,54,55,50,49,1,2,7,6,57,56,61,62,0,3,4,5,58,59,60,63},
        {0,1,14,15,16,19,20,21,3,2,13,12,17,18,23,22,4,7,8,11,30,29,24,25,5,6,9,10,31,28,27,26,58,57,54,53,32,35,36,37,59,56,55,52,33,34,39,38,60,61,50,51,46,45,40,41,63,62,49,48,47,44,43,42}};
    auto axis=[&](unsigned p,unsigned size,bool shifted){
        unsigned interval=(((size+ctu-1)/ctu+4)/8)*ctu;
        if(!shifted)return interval?std::min(7u,p/interval):7u;
        if(!interval)return 0u;
        unsigned count=std::min(8u,(size+interval-1)/interval);
        unsigned start=((size-interval*(count-1)+ctu/2)/ctu)*ctu;
        return p<start?0u:std::min(6u,(p-start)/interval)+1;
    };
    if(order>=4)throw std::runtime_error("Invalid ALF region order");
    return regions[order][axis(y,h,order>=2)*8+axis(x,w,order==1 || order==2)];
}

inline unsigned ordinaryAlfRegion(unsigned x,unsigned y,unsigned w,unsigned h,unsigned ctu){
    constexpr unsigned regions[16]={0,1,4,5,15,2,3,6,14,11,10,7,13,12,9,8};
    const unsigned xInterval=(((w+ctu-1)/ctu+1)/4)*ctu;
    const unsigned yInterval=(((h+ctu-1)/ctu+1)/4)*ctu;
    const unsigned xIndex=xInterval?std::min(3u,x/xInterval):3u;
    const unsigned yIndex=yInterval?std::min(3u,y/yInterval):3u;
    return regions[yIndex*4+xIndex];
}

inline void applyRegionalAlf(std::array<SamplePlane,3>& dst,const FirstLcuPrefix& decoded,
                              const PicturePrefix& picture,unsigned ctu,
                              std::vector<AlfRegionData>* appliedRegions=nullptr){
    const auto source=dst;const unsigned cols=(picture.width+ctu-1)/ctu;
    constexpr int enhancedDx[14]={0,2,1,0,-1,-2,2,1,0,-1,-2,3,2,1};
    constexpr int enhancedDy[14]={3,2,2,2,2,2,1,1,1,1,1,0,0,0};
    constexpr int ordinaryDx[8]={0,0,1,0,-1,3,2,1};
    constexpr int ordinaryDy[8]={3,2,1,1,1,0,0,0};
    for(unsigned c=0;c<3;++c){
        if(!picture.alf.enabled[c])continue;
        const unsigned w=dst[c].width(),h=dst[c].height(),size=ctu/(c?2:1),depth=dst[c].bitDepth();
        auto src=source[c].samples();auto out=dst[c].mutableSamples();
        for(unsigned by=0;by<h;by+=size)for(unsigned bx=0;bx<w;bx+=size){
            const auto& control=decoded.lcuFilters.at((by/size)*cols+bx/size);
            const bool enabled=control.alf[c];
            const unsigned regionIndex=!c?(picture.alf.enhanced
                    ?enhancedAlfRegion(bx,by,w,h,ctu,picture.alf.regionOrder)
                    :ordinaryAlfRegion(bx,by,w,h,ctu)):0;
            unsigned group=0;
            if(!c)while(group+1<picture.alf.regionStarts.size() && picture.alf.regionStarts[group+1]<=regionIndex)++group;
            const unsigned scale=c?2:1;
            const auto available=[&](int nx,int ny){return patchFilterAvailable(decoded.lcuPatchIndices,decoded.crossPatchLoopFilter,picture.width,picture.height,ctu,bx*scale,by*scale,nx,ny);};
            const bool above=available(bx*scale,int(by*scale)-1),left=available(int(bx*scale)-1,by*scale),rightAvailable=available((bx+size)*scale,by*scale);
            // CModel derive_boundary_avail leaves below availability on the picture grid.
            const int top=above?int(by)-4:int(by),bottom=std::min(by+size,h)<h?int(by+size)-4:int(h),right=std::min(bx+size,w);
            AlfRegionData record;record.component=c;record.x=bx;record.y=unsigned(top);record.width=std::min(size,w-bx);record.height=unsigned(bottom-top);
            record.controlX=bx;record.controlY=by;
            record.enabled=enabled;record.enhanced=picture.alf.enhanced;
            if(!c)record.classification=regionIndex;
            if(enabled){
                record.filterIndex=group;
                const auto& selected=c?picture.alf.chroma[c-1]:picture.alf.luma.at(group);
                record.shift=selected.shift;record.coefficients=selected.coefficients;
            }
            if(!enabled){if(appliedRegions)appliedRegions->push_back(std::move(record));continue;}
            const auto& filter=c?picture.alf.chroma[c-1]:picture.alf.luma.at(group);
            const unsigned symmetricCount=picture.alf.enhanced?14u:8u;
            if(filter.coefficients.size()!=symmetricCount+1)
                throw std::runtime_error("ALF coefficient count does not match selected kernel");
            int coeff[15],sum=0;
            for(unsigned k=0;k<symmetricCount;++k){coeff[k]=filter.coefficients[k];sum+=coeff[k]*2;}
            const unsigned center=symmetricCount;
            coeff[center]=(1<<filter.shift)-sum+filter.coefficients[center];
            record.effectiveCoefficients.assign(coeff,coeff+symmetricCount+1);
            if(appliedRegions)appliedRegions->push_back(std::move(record));
            const auto* dx=picture.alf.enhanced?enhancedDx:ordinaryDx;
            const auto* dy=picture.alf.enhanced?enhancedDy:ordinaryDy;
            auto sample=[&](int x,int y){
                // CTU line buffering repeats the edge row, including corners.
                if(y<top || y>=bottom)x=std::clamp(x,int(bx),right-1);
                if(!left)x=std::max(x,int(bx));
                if(!rightAvailable)x=std::min(x,right-1);
                return int(src[std::clamp(y,top,bottom-1)*w+std::clamp(x,0,int(w)-1)]);
            };
            for(int y=top;y<bottom;++y)for(int x=bx;x<right;++x){
                if(decoded.privacyMap && !decoded.privacyMap->level(unsigned(x)*scale,unsigned(y)*scale)){
                    bool skip=false;
                    const int xl=left?int(bx)-3:int(bx),xr=rightAvailable?right+3:right;
                    for(int yy=std::max(top,y-3);yy<std::min(bottom,y+4) && !skip;++yy)
                        for(int xx=std::max({0,xl,x-3});xx<std::min({int(w),xr,x+4});++xx)
                            if(decoded.privacyMap->level(unsigned(xx)*scale,unsigned(yy)*scale)){skip=true;break;}
                    if(skip)continue;
                }
                int value=coeff[center]*sample(x,y);
                for(unsigned k=0;k<symmetricCount;++k)value+=coeff[k]*(sample(x+dx[k],y+dy[k])+sample(x-dx[k],y-dy[k]));
                out[y*w+x]=std::uint16_t(std::clamp((value+(1<<(filter.shift-1)))>>filter.shift,0,(1<<depth)-1));
            }
        }
    }
}
}
