#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <optional>
#include <vector>

namespace sqa {
enum class InterpolationComponent { Luma, Chroma };
struct InterpolationCalculation {
    unsigned taps{},origin{},phases{},dx{},dy{},bitDepth{};
    std::vector<int> horizontalCoefficients,verticalCoefficients;
    // Nominal tap footprint; used distinguishes contributing taps from context.
    std::vector<std::optional<unsigned>> inputs;
    std::vector<bool> used;
    std::vector<std::optional<std::int64_t>> horizontalSums,horizontalIntermediates;
    unsigned horizontalShift{},finalShift{};
    std::int64_t sum{},rounding{},beforeClip{};
    unsigned output{};
};
namespace interpolation_detail {
inline constexpr std::array<std::array<int,8>,4> luma{{
    {{0,0,0,64,0,0,0,0}}, {{-1,4,-10,57,19,-7,3,-1}},
    {{-1,4,-11,40,40,-11,4,-1}}, {{-1,3,-7,19,57,-10,4,-1}}
}};
inline constexpr std::array<std::array<int,4>,8> chroma{{
    {{0,64,0,0}}, {{-4,62,6,0}}, {{-6,56,15,-1}}, {{-5,47,25,-3}},
    {{-4,36,36,-4}}, {{-3,25,47,-5}}, {{-1,15,56,-6}}, {{0,6,62,-4}}
}};
inline constexpr std::array<std::array<int,8>,16> lumaHp{{
    {{  0, 0,   0, 64,  0,   0,  0,  0 }},
    {{  0, 1,  -3, 63,  4,  -2,  1,  0 }},
    {{ -1, 2,  -5, 62,  8,  -3,  1,  0 }},
    {{ -1, 3,  -8, 60, 13,  -4,  1,  0 }},
    {{ -1, 4, -10, 58, 17,  -5,  1,  0 }},
    {{ -1, 4, -11, 52, 26,  -8,  3, -1 }},
    {{ -1, 3,  -9, 47, 31, -10,  4, -1 }},
    {{ -1, 4, -11, 45, 34, -10,  4, -1 }},
    {{ -1, 4, -11, 40, 40, -11,  4, -1 }},
    {{ -1, 4, -10, 34, 45, -11,  4, -1 }},
    {{ -1, 4, -10, 31, 47,  -9,  3, -1 }},
    {{ -1, 3,  -8, 26, 52, -11,  4, -1 }},
    {{  0, 1,  -5, 17, 58, -10,  4, -1 }},
    {{  0, 1,  -4, 13, 60,  -8,  3, -1 }},
    {{  0, 1,  -3,  8, 62,  -5,  2, -1 }},
    {{  0, 1,  -2,  4, 63,  -3,  1,  0 }}
}};
inline constexpr std::array<std::array<int,4>,32> chromaHp{{
    {{  0, 64,  0,  0 }},
    {{ -1, 63,  2,  0 }},
    {{ -2, 62,  4,  0 }},
    {{ -2, 60,  7, -1 }},
    {{ -2, 58, 10, -2 }},
    {{ -3, 57, 12, -2 }},
    {{ -4, 56, 14, -2 }},
    {{ -4, 55, 15, -2 }},
    {{ -4, 54, 16, -2 }},
    {{ -5, 53, 18, -2 }},
    {{ -6, 52, 20, -2 }},
    {{ -6, 49, 24, -3 }},
    {{ -6, 46, 28, -4 }},
    {{ -5, 44, 29, -4 }},
    {{ -4, 42, 30, -4 }},
    {{ -4, 39, 33, -4 }},
    {{ -4, 36, 36, -4 }},
    {{ -4, 33, 39, -4 }},
    {{ -4, 30, 42, -4 }},
    {{ -4, 29, 44, -5 }},
    {{ -4, 28, 46, -6 }},
    {{ -3, 24, 49, -6 }},
    {{ -2, 20, 52, -6 }},
    {{ -2, 18, 53, -5 }},
    {{ -2, 16, 54, -4 }},
    {{ -2, 15, 55, -4 }},
    {{ -2, 14, 56, -4 }},
    {{ -2, 12, 57, -3 }},
    {{ -2, 10, 58, -2 }},
    {{ -1,  7, 60, -2 }},
    {{  0,  4, 62, -2 }},
    {{  0,  2, 63, -1 }}
}};
template<std::size_t Phases,std::size_t Taps,class Fetch>
unsigned filter(const std::array<std::array<int,Taps>,Phases>& coefficients,
                int origin, unsigned dx,unsigned dy,unsigned depth,Fetch&& fetch,InterpolationCalculation* calculation=nullptr) {
    if((depth!=8 && depth!=10) || dx>=Phases || dy>=Phases)
        throw std::invalid_argument("Invalid ordinary inter interpolation parameters");
    const auto maximum=(std::int64_t{1}<<depth)-1;
    if(calculation){
        *calculation={};auto& c=*calculation;c.taps=Taps;c.origin=unsigned(origin);c.phases=Phases;c.dx=dx;c.dy=dy;c.bitDepth=depth;
        c.horizontalCoefficients.assign(coefficients[dx].begin(),coefficients[dx].end());
        c.verticalCoefficients.assign(coefficients[dy].begin(),coefficients[dy].end());
        c.inputs.resize(Taps*Taps);c.used.resize(Taps*Taps);
        c.horizontalSums.resize(Taps);c.horizontalIntermediates.resize(Taps);
    }
    auto sample=[&](int x,int y)->std::int64_t {
        const auto value=std::int64_t(fetch(x,y));
        if(value<0 || value>maximum)throw std::invalid_argument("Reference sample outside bit depth");
        if(calculation){const auto i=std::size_t(y+origin)*Taps+unsigned(x+origin);calculation->inputs.at(i)=unsigned(value);calculation->used.at(i)=true;}
        return value;
    };
    auto finish=[&](std::int64_t sum,std::int64_t rounding,unsigned shift){
        const auto value=(sum+rounding)>>shift;const auto output=unsigned(std::clamp(value,std::int64_t{0},maximum));
        if(calculation){calculation->sum=sum;calculation->rounding=rounding;calculation->finalShift=shift;calculation->beforeClip=value;calculation->output=output;}
        return output;
    };
    if(!dx && !dy)return finish(sample(0,0),0,0);
    std::int64_t sum=0;
    if(!dx || !dy){
        const auto& c=coefficients[dx?dx:dy];
        for(std::size_t k=0;k<Taps;++k)if(c[k])
            sum+=c[k]*sample(dx?int(k)-origin:0,dy?int(k)-origin:0);
        return finish(sum,32,6);
    }
    for(std::size_t row=0;row<Taps;++row)if(coefficients[dy][row]){
        std::int64_t horizontal=0;
        for(std::size_t col=0;col<Taps;++col)if(coefficients[dx][col])
            horizontal+=coefficients[dx][col]*sample(int(col)-origin,int(row)-origin);
        // The horizontal intermediate is signed and unrounded/unclipped.
        if(calculation){calculation->horizontalShift=depth-8;calculation->horizontalSums[row]=horizontal;calculation->horizontalIntermediates[row]=horizontal>>(depth-8);}
        sum+=coefficients[dy][row]*(horizontal>>(depth-8));
    }
    return finish(sum,std::int64_t{1}<<(19-depth),20-depth);
}
}
// SVAC5.4.9.2.6.2 and5.4.9.2.7.2. dx/dy are quarter-luma or
// eighth-chroma phases. fetch receives integer offsets relative to the source
// anchor; the caller supplies available, boundary-extended, permission-masked
// reference samples. Reference selection, MV scaling and filtering readiness
// belong to the decoding pipeline, not this sample interpolation primitive.
template<class Fetch>
unsigned interpolateOrdinaryInter(InterpolationComponent component,unsigned dx,
                                  unsigned dy,unsigned bitDepth,Fetch&& fetch,InterpolationCalculation* calculation=nullptr) {
    if(component==InterpolationComponent::Luma)
        return interpolation_detail::filter(interpolation_detail::luma,3,dx,dy,bitDepth,fetch,calculation);
    if(component==InterpolationComponent::Chroma)
        return interpolation_detail::filter(interpolation_detail::chroma,1,dx,dy,bitDepth,fetch,calculation);
    throw std::invalid_argument("Unknown interpolation component");
}

template<class Fetch>
unsigned interpolateAffineInter(InterpolationComponent component,unsigned dx,
                                unsigned dy,unsigned bitDepth,Fetch&& fetch,InterpolationCalculation* calculation=nullptr) {
    if(component==InterpolationComponent::Luma)
        return interpolation_detail::filter(interpolation_detail::lumaHp,3,dx,dy,bitDepth,fetch,calculation);
    if(component==InterpolationComponent::Chroma)
        return interpolation_detail::filter(interpolation_detail::chromaHp,1,dx,dy,bitDepth,fetch,calculation);
    throw std::invalid_argument("Unknown interpolation component");
}
}
