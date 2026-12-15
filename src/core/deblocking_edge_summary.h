#pragma once
#include "deblocking.h"
#include <map>
#include <optional>
#include <tuple>

namespace sqa {
// Native component coordinates. A complete edge has four luma lines or two
// chroma lines. Missing/duplicate/invalid decisions must never imply fs=0.
using DeblockEdgeKey = std::tuple<unsigned,bool,unsigned,unsigned>;
using DeblockEdgeStrengths = std::map<DeblockEdgeKey,std::optional<int>>;
inline DeblockEdgeStrengths summarizeDeblockingEdges(std::span<const DeblockLineDecision> decisions) {
    struct Group { unsigned mask{}; int maximum{}; bool invalid{}; };
    std::map<DeblockEdgeKey,Group> groups;
    for(const auto& line:decisions) {
        if(line.component>2)continue;
        const unsigned length=line.component?2:4;
        const unsigned position=line.vertical?line.boundaryY:line.boundaryX;
        const unsigned x=line.vertical?line.boundaryX:line.boundaryX-position%length;
        const unsigned y=line.vertical?line.boundaryY-position%length:line.boundaryY;
        auto& group=groups[{line.component,line.vertical,x,y}];
        const unsigned bit=1u<<(position%length);
        const unsigned boundary=line.vertical?x:y;
        const int expected=line.component?std::max(0,line.strength-1):line.strength;
        if((group.mask&bit) || boundary==0 || boundary%8 || line.strength<0 || line.strength>4 ||
           line.effectiveStrength!=expected)group.invalid=true;
        group.mask|=bit;
        group.maximum=std::max(group.maximum,line.effectiveStrength);
    }
    DeblockEdgeStrengths result;
    for(const auto& [key,group]:groups) {
        const unsigned length=std::get<0>(key)?2:4;
        result[key]=!group.invalid && group.mask==((1u<<length)-1)
            ?std::optional<int>(group.maximum):std::nullopt;
    }
    return result;
}
}
