#pragma once
#include "patch_filter.h"
#include "sample_plane.h"
#include <array>
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace sqa {
// Per-component SAO parameters for one LCU. Types follow SVAC/CModel:
// EO-0, EO-90, EO-135, EO-45, BO. `offsets` is indexed by EO class or BO band.
struct SaoComponentParameters {
    bool enabled{};
    unsigned type{};
    std::array<int,32> offsets{};
};
struct SaoLcuParameters {
    std::array<SaoComponentParameters,3> component{};
    bool mergedLeft{},mergedUp{};
};

template<class ContextBin,class BypassBin>
SaoLcuParameters readSaoLcuParameters(const std::array<bool,3>& enabled,unsigned x,unsigned y,
                                      unsigned widthInLcu,const std::vector<SaoLcuParameters>& previous,
                                      ContextBin contextBin,BypassBin bypassBin) {
    SaoLcuParameters out;
    for(unsigned c=0;c<3;++c)out.component[c].enabled=enabled[c];
    if(std::none_of(enabled.begin(),enabled.end(),[](bool v){return v;}))return out;
    const bool left=x>0,up=y>0;
    unsigned merge=0;
    if(left && up) {
        unsigned symbol=contextBin(461,"sao_merge_flag[1]");
        if(!symbol)symbol+=unsigned(contextBin(462,"sao_merge_flag[2]"))<<1;
        if(symbol)merge=3-symbol;
    } else if(left || up) {
        const bool use=contextBin(460,"sao_merge_flag[0]");
        if(use)merge=left?2:1;
    }
    const auto index=y*widthInLcu+x;
    if(merge) {
        const auto source=merge==2?index-1:index-widthInLcu;
        if(source>=previous.size())throw std::runtime_error("SAO merge references unavailable LCU parameters");
        out=previous[source];
        out.mergedLeft=merge==2;
        out.mergedUp=merge==1;
        return out;
    }
    auto truncatedUnary=[&](unsigned maximum,const std::string& name) {
        unsigned value=0;
        while(value+1<maximum && !bypassBin(name))++value;
        return value;
    };
    static constexpr int eoMap[8]={1,0,2,-1,3,4,5,6};
    for(unsigned c=0;c<3;++c) {
        if(!enabled[c])continue;
        auto& p=out.component[c];
        const unsigned modeBin=contextBin(463,"sao_mode");
        const unsigned mode=modeBin?0u:(1u+unsigned(!bypassBin("sao_mode_suffix")));
        if(mode==0){p.enabled=false;continue;}
        if(mode==1) {
            p.type=4;
            for(unsigned i=0;i<4;++i) {
                const bool present=!contextBin(464,"sao_offset");
                int magnitude=0;
                if(present) {
                    magnitude=1+int(truncatedUnary(7,"sao_interval_offset_abs"));
                    if(bypassBin("sao_interval_offset_sign"))magnitude=-magnitude;
                }
                // Temporarily keep the four signed offsets; band positions follow.
                p.offsets[i]=magnitude;
            }
            unsigned first=0;for(unsigned i=0;i<5;++i)first|=unsigned(bypassBin("sao_interval_start_pos"))<<i;
            const unsigned order=1+truncatedUnary(4,"sao_interval_delta_pos_minus2_prefix");
            unsigned delta=(1u<<order)-2;unsigned remaining=order%4;
            while(remaining--)if(bypassBin("sao_interval_delta_pos_minus2"))delta+=1u<<remaining;
            const unsigned second=(first+2+delta)%32;
            std::array<int,32> band{};band[first]=p.offsets[0];band[(first+1)%32]=p.offsets[1];band[second]=p.offsets[2];band[(second+1)%32]=p.offsets[3];p.offsets=band;
        } else {
            for(unsigned i=0;i<4;++i) {
                const unsigned valueClass=i>=2?i+1:i;
                const unsigned maxValue=valueClass==0||valueClass==4?7:1;
                const unsigned count=truncatedUnary(maxValue+1,"sao_edge_offset");
                int value;
                if(valueClass==0)value=eoMap[count];
                else if(valueClass==4)value=-eoMap[count];
                else if(valueClass==3)value=-int(count);
                else value=int(count);
                p.offsets[i<2?i:i+1]=value;
            }
            p.type=unsigned(bypassBin("sao_edge_type"))|(unsigned(bypassBin("sao_edge_type"))<<1);
        }
    }
    return out;
}

inline unsigned saoClip(int value,unsigned bitDepth) {
    return unsigned(std::clamp(value,0,int((1u<<bitDepth)-1)));
}
inline void applySaoPlane(SamplePlane& destination,const SamplePlane& source,
                          const std::vector<SaoLcuParameters>& lcus,unsigned component,
                          unsigned lcuSizeLuma,unsigned widthInLcu,
                          const std::vector<unsigned>& patchIds={},bool crossPatch=true) {
    if(component>2 || !widthInLcu || !lcuSizeLuma)throw std::invalid_argument("Invalid SAO geometry");
    const unsigned scale=component?2:1, block=lcuSizeLuma/scale;
    if(!block)throw std::invalid_argument("Invalid chroma SAO block size");
    for(unsigned y=0;y<source.height();++y)for(unsigned x=0;x<source.width();++x) {
        const auto value=source.sample(int(x),int(y));if(!value)continue;
        const auto lcu=(y/block)*widthInLcu+x/block;
        if(lcu>=lcus.size())throw std::runtime_error("SAO LCU parameter map is incomplete");
        const auto& p=lcus[lcu].component[component];if(!p.enabled)continue;
        int offset=0;
        if(p.type==4)offset=p.offsets[*value>>(source.bitDepth()-5)];
        else {
            static constexpr int dx0[4]={1,0,1,-1},dy0[4]={0,1,1,1};
            const int dx=dx0[p.type],dy=dy0[p.type];
            if(!patchFilterAvailable(patchIds,crossPatch,source.width()*scale,source.height()*scale,lcuSizeLuma,
                    x*scale,y*scale,(int(x)-dx)*int(scale),(int(y)-dy)*int(scale)) ||
               !patchFilterAvailable(patchIds,crossPatch,source.width()*scale,source.height()*scale,lcuSizeLuma,
                    x*scale,y*scale,(int(x)+dx)*int(scale),(int(y)+dy)*int(scale)))continue;
            const auto a=source.sample(int(x)-dx,int(y)-dy),b=source.sample(int(x)+dx,int(y)+dy);
            if(!a||!b)continue;
            if(const auto& privacy=source.privacyMap();privacy){
                const auto level=privacy->level(x*scale,y*scale);
                if(privacy->level(unsigned(int(x)-dx)*scale,unsigned(int(y)-dy)*scale)>level || privacy->level(unsigned(int(x)+dx)*scale,unsigned(int(y)+dy)*scale)>level)continue;
            }
            const auto sign=[](int v){return (v>0)-(v<0);};
            const int category=sign(int(*value)-int(*a))+sign(int(*value)-int(*b));
            offset=p.offsets[unsigned(category+2)];
        }
        destination.mutableSamples()[std::size_t(y)*source.width()+x]=std::uint16_t(saoClip(int(*value)+offset,source.bitDepth()));
    }
}
}
