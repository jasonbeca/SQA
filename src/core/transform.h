#pragma once
#include "transform_tables.h"
#include "transform32_tables.h"
#include "transform64_tables.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>
#include <optional>
namespace sqa {
enum class TrType { DCT2, DCT8, DST7 };
struct TransformCalculation {
    bool primaryKnown{},d4{},secondaryKnown{},secondaryHorizontal{},secondaryVertical{};
    TrType horizontal=TrType::DCT2,vertical=TrType::DCT2;
    unsigned bitDepth{};
    std::optional<bool> codedBlockFlag;
    bool transformSkip{},enhancedTransformSkip{};
};
inline TransformCalculation* transformCalculationForCbf(TransformCalculation& value,std::optional<bool> coded) {
    value.codedBlockFlag=coded;return &value;
}
inline TransformCalculation* transformCalculationAt(std::vector<TransformCalculation>& values,std::size_t index,std::optional<bool> coded=std::nullopt){
    if(values.size()<=index)values.resize(index+1);
    return transformCalculationForCbf(values[index],coded);
}
// Only a retained parsed CBF proves this path. Zero/empty coefficients do not.
inline bool parsedUncodedTransform(std::span<const std::int32_t> coefficients,unsigned w,unsigned h,TransformCalculation* calculation) {
    if(!calculation || !calculation->codedBlockFlag || *calculation->codedBlockFlag)return false;
    if(!w || !h || w>128 || h>128 || (w&(w-1)) || (h&(h-1)) || (!coefficients.empty() && coefficients.size()!=std::size_t(w)*h) ||
       std::any_of(coefficients.begin(),coefficients.end(),[](auto v){return v!=0;}))throw std::invalid_argument("Parsed CBF0 transform has invalid geometry or nonzero input");
    *calculation=TransformCalculation{};calculation->codedBlockFlag=false;
    return true;
}
// Original com_itrans TS path: rounded scaling of actual dequantized levels.
// Enhanced TS reverses the matrix except the two center anti-diagonal samples.
inline std::vector<std::int32_t> inverseTransformSkip(std::span<const std::int32_t> coefficients,unsigned w,unsigned h,unsigned bitDepth,bool enhanced=false,TransformCalculation* calculation=nullptr) {
    if(bitDepth>=8 && bitDepth<=10 && parsedUncodedTransform(coefficients,w,h,calculation))return std::vector<std::int32_t>(std::size_t(w)*h);
    if((bitDepth!=8 && bitDepth!=10) || w<4 || h<4 || w>32 || h>32 || (w&(w-1)) || (h&(h-1)) || coefficients.size()!=std::size_t(w)*h)
        throw std::invalid_argument("Invalid transform-skip dimensions or precision");
    const unsigned log2w=std::bit_width(w)-1,log2h=std::bit_width(h)-1;
    const int shift=15-int(bitDepth)-int((log2w+log2h)/2);
    if(shift<0)throw std::invalid_argument("Invalid transform-skip scaling shift");
    const std::int64_t rounding=shift?(std::int64_t(1)<<(shift-1)):0;
    std::vector<std::int32_t> out(coefficients.size());
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        const bool fixed=(y==h/2 && x==w/2-1) || (y==h/2-1 && x==w/2);
        const auto index=enhanced && !fixed?std::size_t(h-1-y)*w+(w-1-x):std::size_t(y)*w+x;
        out[std::size_t(y)*w+x]=std::int32_t(std::clamp((std::int64_t(coefficients[index])+rounding)>>shift,-(std::int64_t(1)<<bitDepth),(std::int64_t(1)<<bitDepth)-1));
    }
    if(calculation){calculation->transformSkip=true;calculation->enhancedTransformSkip=enhanced;calculation->bitDepth=bitDepth;}
    return out;
}
// Section 5.4.7.3.2: horizontal C*S4, then vertical S4^T*C.
// Each pass rounds and clips independently; only the top-left 4x4 changes.
inline std::vector<std::int32_t> inverseSecondary4(std::span<const std::int32_t> coefficients,unsigned width,unsigned height,bool horizontal,bool vertical,TransformCalculation* calculation=nullptr) {
    if(parsedUncodedTransform(coefficients,width,height,calculation))return {};
    if(width<4 || height<4 || coefficients.size()!=std::size_t(width)*height)throw std::invalid_argument("Invalid secondary transform geometry");
    for(auto v:coefficients)if(v<-32768 || v>32767)throw std::invalid_argument("Secondary transform input outside signed16 range");
    if(calculation){calculation->secondaryKnown=true;calculation->secondaryHorizontal=horizontal;calculation->secondaryVertical=vertical;}
    constexpr int s[4][4]={{123,-35,-8,-3},{-32,-120,30,10},{14,25,123,-22},{8,13,19,126}};
    std::vector<std::int32_t> out(coefficients.begin(),coefficients.end());
    for(unsigned pass=0;pass<2;++pass) {
        if((pass==0 && !horizontal) || (pass==1 && !vertical))continue;
        std::int32_t block[16]{};
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x) {
            std::int64_t sum=0;
            for(unsigned k=0;k<4;++k)sum+=pass==0?std::int64_t(out[y*width+k])*s[k][x]:std::int64_t(s[k][y])*out[k*width+x];
            block[y*4+x]=std::int32_t(std::clamp((sum+64)>>7,std::int64_t(-32768),std::int64_t(32767)));
        }
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)out[y*width+x]=block[y*4+x];
    }
    return out;
}
inline std::vector<std::int32_t> inverseTransform2D(std::span<const std::int32_t> coefficients,unsigned width,unsigned height,unsigned bitDepth,TrType hor,TrType ver,TransformCalculation* calculation=nullptr) {
    if(bitDepth>=8 && bitDepth<=16 && parsedUncodedTransform(coefficients,width,height,calculation))return std::vector<std::int32_t>(std::size_t(width)*height);
    if((width!=4 && width!=8 && width!=16 && width!=32 && width!=64) || (height!=4 && height!=8 && height!=16 && height!=32 && height!=64) || coefficients.size()!=width*height || bitDepth<8 || bitDepth>16)
        throw std::invalid_argument("Invalid inverse transform geometry: w=" + std::to_string(width) + " h=" + std::to_string(height) + " size=" + std::to_string(coefficients.size()));
    if(calculation){calculation->primaryKnown=true;calculation->d4=false;calculation->horizontal=hor;calculation->vertical=ver;calculation->bitDepth=bitDepth;}
    constexpr int d4[4][4]={{32,32,32,32},{42,17,-17,-42},{32,-32,-32,32},{17,-42,42,-17}};
    constexpr int d8[8][8]={{32,32,32,32,32,32,32,32},{44,38,25,9,-9,-25,-38,-44},{42,17,-17,-42,-42,-17,17,42},{38,-9,-44,-25,25,44,9,-38},{32,-32,-32,32,32,-32,-32,32},{25,-44,9,38,-38,-9,44,-25},{17,-42,42,-17,-17,42,-42,17},{9,-25,38,-44,44,-38,25,-9}};
    for(auto value:coefficients)if(value<-32768 || value>32767)throw std::invalid_argument("Transform input outside signed16 range");
    constexpr int s4[4][4]={{15,27,37,42},{37,37,0,-37},{42,-15,-37,27},{27,-42,37,-15}};
    constexpr int s8[8][8]={{8,16,23,30,35,39,42,44},{23,39,44,35,16,-8,-30,-42},{35,42,16,-23,-44,-30,8,39},{42,23,-30,-39,8,44,16,-35},{44,-8,-42,16,39,-23,-35,30},{39,-35,-8,42,-30,-16,44,-23},{30,-44,35,-8,-23,42,-39,16},{16,-30,39,-44,42,-35,23,-8}};
    auto element=[&](unsigned size,unsigned k,unsigned p,TrType type){
        if (type == TrType::DCT2) {
            return size==4?d4[k][p]:size==8?d8[k][p]:size==16?dct16[k][p]:size==32?dct32[k][p]:dct64[k][p];
        } else if (type == TrType::DST7) {
            return size==4?s4[k][p]:size==8?s8[k][p]:size==16?dst16[k][p]:dst32[k][p];
        } else {
            int v = size==4?s4[k][size-1-p]:size==8?s8[k][size-1-p]:size==16?dst16[k][size-1-p]:dst32[k][size-1-p];
            return (k % 2) ? -v : v;
        }
    };
    std::vector<std::int32_t> intermediate(width*height),out(width*height);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){
        std::int64_t sum=0;for(unsigned k=0;k<height;++k)sum+=std::int64_t(element(height,k,y,ver))*coefficients[k*width+x];
        intermediate[y*width+x]=std::int32_t(std::clamp((sum+16)>>5,std::int64_t(-32768),std::int64_t(32767)));
    }
    const unsigned shift=20-bitDepth;const auto maximum=(std::int64_t(1)<<bitDepth)-1;
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){
        std::int64_t sum=0;for(unsigned k=0;k<width;++k)sum+=std::int64_t(intermediate[y*width+k])*element(width,k,x,hor);
        out[y*width+x]=std::int32_t(std::clamp((sum+(std::int64_t(1)<<(shift-1)))>>shift,-maximum-1,maximum));
    }
    return out;
}
inline std::vector<std::int32_t> inverseSmallTransform(std::span<const std::int32_t> coefficients,unsigned width,unsigned height,unsigned bitDepth,bool dst7,TransformCalculation* calculation=nullptr) {
    return inverseTransform2D(coefficients,width,height,bitDepth,dst7?TrType::DST7:TrType::DCT2,dst7?TrType::DST7:TrType::DCT2,calculation);
}
inline std::vector<std::int32_t> inverseDctSmall(std::span<const std::int32_t> c,unsigned w,unsigned h,unsigned depth,TransformCalculation* calculation=nullptr){return inverseSmallTransform(c,w,h,depth,false,calculation);}
inline std::vector<std::int32_t> inverseDst7Small(std::span<const std::int32_t> c,unsigned w,unsigned h,unsigned depth,TransformCalculation* calculation=nullptr){return inverseSmallTransform(c,w,h,depth,true,calculation);}
// Traditional 4x4 transform, section5.4.7.3.2. DT intra selects D4 when ST
// is enabled; other transform tools require their own routing.
inline std::vector<std::int32_t> inverseTransform4(std::span<const std::int32_t> coefficients,unsigned bitDepth,bool d4,TransformCalculation* calculation=nullptr) {
    if(bitDepth>=8 && bitDepth<=16 && parsedUncodedTransform(coefficients,4,4,calculation))return std::vector<std::int32_t>(16);
    if(coefficients.size()!=16 || bitDepth<8 || bitDepth>16)throw std::invalid_argument("Invalid4x4 inverse transform inputs");
    if(calculation){calculation->primaryKnown=true;calculation->d4=d4;calculation->horizontal=TrType::DCT2;calculation->vertical=TrType::DCT2;calculation->bitDepth=bitDepth;}
    constexpr int dct[4][4]={{32,32,32,32},{42,17,-17,-42},{32,-32,-32,32},{17,-42,42,-17}};
    constexpr int secondary[4][4]={{34,58,72,81},{77,69,-7,-75},{79,-33,-75,58},{55,-84,73,-28}};
    const auto& matrix=d4?secondary:dct;
    for(auto value:coefficients)if(value<-32768 || value>32767)throw std::invalid_argument("Transform input outside signed16 range");
    std::int32_t intermediate[16]{};std::vector<std::int32_t> result(16);
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x) {
        std::int64_t sum=0;for(unsigned k=0;k<4;++k)sum+=std::int64_t(matrix[k][y])*coefficients[k*4+x];
        intermediate[y*4+x]=std::int32_t(std::clamp((sum+16)>>5,std::int64_t(-32768),std::int64_t(32767)));
    }
    const unsigned shift=(d4?22:20)-bitDepth;const auto maximum=(std::int64_t(1)<<bitDepth)-1;
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x) {
        std::int64_t sum=0;for(unsigned k=0;k<4;++k)sum+=std::int64_t(intermediate[y*4+k])*matrix[k][x];
        result[y*4+x]=std::int32_t(std::clamp((sum+(std::int64_t(1)<<(shift-1)))>>shift,-maximum-1,maximum));
    }
    return result;
}
}
