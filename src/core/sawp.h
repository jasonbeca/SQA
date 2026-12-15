#pragma once
#include <array>
#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>
namespace sqa {
inline std::vector<unsigned> sawpWeights(unsigned w,unsigned h,unsigned partition,bool refine) {
    if(w<8 || h<8 || w>32 || h>32 || (w&(w-1)) || (h&(h-1)) || partition>=56)throw std::invalid_argument("Invalid SAWP weight geometry");
    const int step=int(partition>>3)-3,angle=partition%8,shift=angle==2?7:angle==6?8:angle%2,area=angle>>1;
    const int length=2*(area<2?int(h)+(int(w)>>shift):int(w)+(int(h)>>shift));
    const int fp=length/2-((area==0 || area==3)?(refine?3:6):(refine?1:4))+step*(length/8-1)-(area==1?int(2*w)>>shift:area==2?int(2*h)>>shift:0);
    std::vector<unsigned> out(w*h);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){const int xx=int(x)*2,yy=int(y)*2;const int tp=area==0?yy+(xx>>shift):area==1?yy-(xx>>shift):area==2?xx-(yy>>shift):xx+(yy>>shift);out[y*w+x]=unsigned(std::clamp((tp-fp)*(refine?4:1),0,8));}
    return out;
}
struct SawpModes {unsigned partition{},index0{},index1{};std::array<unsigned,2> predictors{},modes{};};
inline std::array<unsigned,2> sawpPredictors(unsigned partition,int left,int top) {
    if(partition>=56 || left<-1 || left>65 || top<-1 || top>65)throw std::invalid_argument("Invalid SAWP neighbors");
    constexpr int candidates[8][2]={{30,6},{27,24},{24,12},{21,24},{18,24},{15,12},{12,24},{9,12}};
    const auto& fallback=candidates[partition%8];
    auto normalize=[&](int m){if(m<=4 || (m>=31 && m<=34) || m==65)return fallback[0];if(m>34)return m-(m<44?30:m<58?33:34);return m;};
    left=normalize(left);top=normalize(top);if(left==top)left=left!=fallback[0]?fallback[0]:fallback[1];
    return {unsigned(std::min(left,top)),unsigned(std::max(left,top))};
}
template<class Adaptive,class Bypass>
SawpModes readSawpModes(int left,int top,Adaptive adaptive,Bypass bypass) {
    SawpModes out;
    for(unsigned i=0;i<5;++i)out.partition=(out.partition<<1)|unsigned(bypass("sawp_index"));
    if(out.partition>=8)out.partition=(out.partition<<1)+unsigned(bypass("sawp_index"))-8;
    auto readIndex=[&](bool reduced,const std::string& name){
        if(adaptive(72,name))return reduced?0u:unsigned(bypass(name));
        const bool shortCode=bypass(name);unsigned group=0;for(unsigned i=0;i<3;++i)group=(group<<1)|unsigned(bypass(name));
        return (reduced?1u:2u)+3*group+(shortCode?2u:unsigned(bypass(name)));
    };
    out.index0=readIndex(false,"sawp_pred_mode0_index");out.index1=readIndex(out.index0<2,"sawp_pred_mode1_index");
    out.predictors=sawpPredictors(out.partition,left,top);
    auto resolve=[&](unsigned i){if(i<2)return out.predictors[i];i+=3;return i+unsigned(i>=out.predictors[0])+unsigned(i+1>=out.predictors[1]);};
    out.modes[0]=resolve(out.index0);unsigned second=out.index1;if(out.index0<2 && second>=out.index0)++second;out.modes[1]=resolve(second);
    return out;
}
}
