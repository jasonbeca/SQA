#pragma once
#include "arithmetic.h"
#include <algorithm>
#include <array>
namespace sqa {
struct ProbabilityContext {
    bool maec{},mps{};
    unsigned cycle{},fast{1023},slow{1023},threshold1{},threshold2{};
    explicit ProbabilityContext(bool useMaec=false,unsigned pictureType=1):maec(useMaec) {
        if(pictureType<1 || pictureType>3)throw std::invalid_argument("Invalid picture type for context initialization");
        threshold1=pictureType==1?0:3;threshold2=pictureType==1?8:16;
    }
    unsigned estimate() const{return maec?(fast+slow+1)>>1:fast;}
    void update(bool bin) {
        constexpr std::array<unsigned,10> increments{427,427,427,197,95,46,23,12,6,3};
        const bool lps=bin!=mps;
        const unsigned window=maec?(cycle<threshold1?3:4):(cycle<=1?3:cycle==2?4:5);
        const bool longUpdate=maec && cycle>=threshold2;
        if(lps)cycle=maec?std::min(cycle+1,threshold2):(cycle<2?cycle+1:3);
        else if(cycle==0)cycle=1;
        if(!lps) {
            fast-= (fast>>window)+(fast>>(window+2));
            if(maec)slow=longUpdate?slow-(slow>>6)-(slow>>8):fast;
        }else {
            fast+=increments[window];
            if(maec)slow=longUpdate?slow+increments[6]:fast;
            // Draft update_ctx omits the MPS flip. Read-only oracle review
            // confirms flip when either MAEC estimate crosses the midpoint.
            const bool flip=fast>1023 || (maec && slow>1023);
            if(fast>1023)fast=2047-fast;
            if(maec && slow>1023)slow=2047-slow;
            if(flip)mps=!mps;
        }
    }
};
// Probability fusion follows 5.3.3.3.3.2. Contexts update only after a
// successful interval operation, so truncation leaves all state unchanged.
inline bool decodeContext(ArithmeticDecoder& engine,ProbabilityContext& context) {
    const bool bin=engine.decodeProbability(context.estimate()>>2,context.mps);
    context.update(bin);return bin;
}
inline bool decodeWeightedContext(ArithmeticDecoder& engine,ProbabilityContext& first,ProbabilityContext& second) {
    if(&first==&second)throw std::invalid_argument("Weighted contexts must be distinct");
    if(first.maec!=second.maec)throw std::invalid_argument("Weighted contexts must use the same model");
    const auto a=first.estimate(),b=second.estimate();
    bool mps;unsigned probability;
    if(first.mps==second.mps){mps=first.mps;probability=(a+b)>>1;}
    else if(a<b){mps=first.mps;probability=1023-((b-a)>>1);}
    else {mps=second.mps;probability=1023-((a-b)>>1);}
    const bool bin=engine.decodeProbability(probability>>2,mps);
    first.update(bin);second.update(bin);return bin;
}
}
