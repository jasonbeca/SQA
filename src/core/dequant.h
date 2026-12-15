#pragma once
#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>
namespace sqa {
inline unsigned chromaQp(unsigned lumaQp,int delta,unsigned bitDepth,bool pmcCr=false) {
    if(bitDepth<8 || bitDepth>10 || lumaQp>63+8*(bitDepth-8) || delta<-16 || delta>16)throw std::invalid_argument("Invalid chroma QP inputs");
    constexpr int mapped[21]={42,43,43,44,44,45,45,46,46,47,47,48,48,48,49,49,49,50,50,50,51};
    const int offset=8*int(bitDepth-8),index=std::clamp(int(lumaQp)-offset+delta+int(pmcCr),-16,63);
    return unsigned(std::clamp((index<43?index:mapped[index-43])+offset,0,63+offset));
}
// Table117; indices64..79 repeat0..15 at eight fewer shift bits.
inline constexpr unsigned dequantScale[64]={32768,36061,38968,42495,46341,50535,55437,60424,32932,35734,38968,42495,46177,50535,55109,59933,65535,35734,38968,42577,46341,50617,55027,60097,32809,35734,38968,42454,46382,50576,55109,60056,65535,35734,38968,42495,46320,50515,55109,60076,65535,35744,38968,42495,46341,50535,55099,60087,65535,35734,38973,42500,46341,50535,55109,60097,32771,35734,38965,42497,46341,50535,55109,60099};
inline constexpr unsigned dequantShift[64]={14,14,14,14,14,14,14,14,13,13,13,13,13,13,13,13,13,12,12,12,12,12,12,12,11,11,11,11,11,11,11,11,11,10,10,10,10,10,10,10,10,9,9,9,9,9,9,9,9,8,8,8,8,8,8,8,7,7,7,7,7,7,7,7};
// Caller supplies the derived weighting matrix, or no weights for uniform64.
// C++20 signed right shifts implement the normative arithmetic rounding.
inline std::vector<std::int32_t> inverseQuantize(std::span<const std::int32_t> quantized,unsigned width,unsigned height,unsigned qp,unsigned bitDepth,std::span<const unsigned> weights={}) {
    if(width<2 || height<2 || width>128 || height>128 || (width&(width-1)) || (height&(height-1)) || qp>79 || bitDepth<8 || bitDepth>16 || quantized.size()!=width*height || (!weights.empty() && weights.size()!=quantized.size()))throw std::invalid_argument("Invalid inverse quantization inputs");
    unsigned logArea=0;for(unsigned area=width*height;area>1;area>>=1)++logArea;
    const int shift=int(dequantShift[qp%64])-int(qp>=64?8:0)+int(logArea/2)+int(bitDepth)-14;
    const bool rectangular=width==2*height || height==2*width || width==8*height || height==8*width;
    std::vector<std::int32_t> out;out.reserve(quantized.size());
    for(std::size_t i=0;i<quantized.size();++i) {
        if(quantized[i]<-32768 || quantized[i]>32767)throw std::runtime_error("Quantized coefficient outside normative signed16 range");
        const unsigned weight=(i%width>=32 || i/width>=32)?0:weights.empty()?64:weights[i];
        if(weight>255)throw std::invalid_argument("Invalid quantization weight");
        auto value=((std::int64_t(quantized[i])*weight)>>2)*dequantScale[qp%64]>>4;
        if(shift>0)value=(value+(std::int64_t(1)<<(shift-1)))>>shift;
        else value*=std::int64_t(1)<<(-shift);
        value=std::clamp(value,std::int64_t(-32768),std::int64_t(32767));
        if(rectangular)value=(value*181+128)>>8;
        out.push_back(std::int32_t(value));
    }
    return out;
}
}
