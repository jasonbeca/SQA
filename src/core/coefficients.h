#pragma once
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <vector>
#include <cstdint>
#include <limits>
#include <optional>
namespace sqa {
// Section5.3.3.4.20 and appendixL. Prefix bins are adaptive; suffix is bypass.
template<class Adaptive,class Bypass>
unsigned readScanRegionAxis(unsigned dimension,bool chroma,bool vertical,Adaptive adaptive,Bypass bypass) {
    if(dimension<2 || dimension>128 || (dimension&(dimension-1)))throw std::invalid_argument("Invalid scan-region dimension");
    constexpr std::array<unsigned,8> offsets{0,0,0,3,6,10,15,21};
    constexpr std::array<unsigned,10> minimum{0,1,2,3,4,6,8,12,16,24};
    unsigned log=0;for(auto n=dimension;n>1;n>>=1)++log;
    const auto limit=std::min(dimension,32u)-1;
    unsigned maximum=0;while(maximum+1<minimum.size() && minimum[maximum+1]<=limit)++maximum;
    const auto offset=chroma?25:offsets[log],shift=chroma?std::min(2u,dimension>>3):((log+1)>>2);
    const std::string name=vertical?"scan_region_y":"scan_region_x";
    unsigned group=0;
    while(group<maximum && adaptive((vertical?206:178)+offset+(group>>shift),name))++group;
    if(group<=3)return group;
    unsigned suffix=0;for(unsigned i=0;i<((group-2)>>1);++i)suffix=(suffix<<1)|unsigned(bypass(name));
    return minimum[group]+suffix;
}
struct ScanRegion {unsigned x{},y{};};
inline std::vector<unsigned> coefficientScan(ScanRegion region,unsigned stride) {
    if(region.x>31 || region.y>31 || stride<=region.x || stride>128)throw std::invalid_argument("Invalid coefficient scan region");
    std::vector<unsigned> scan;
    for(int diagonal=0;diagonal<=int(region.x+region.y);++diagonal) {
        if(diagonal%2) {
            int x=std::min(diagonal,int(region.x)),y=diagonal-x;
            for(;x>=0 && y<=int(region.y);--x,++y)scan.push_back(unsigned(y)*stride+unsigned(x));
        }else {
            int y=std::min(diagonal,int(region.y)),x=diagonal-y;
            for(;y>=0 && x<=int(region.x);++x,--y)scan.push_back(unsigned(y)*stride+unsigned(x));
        }
    }
    return scan;
}
struct SignificanceState {std::array<bool,5> previous{};bool rightSeen{},bottomSeen{};};
struct CoefficientSignificance {unsigned x{},y{};bool significant{},inferred{};};
struct MagnitudeState {std::array<unsigned,5> previous{};bool seenNonzero{};};
struct QuantizedCoefficient {unsigned x{},y{};std::int32_t value{};};
inline unsigned magnitudeContext(ScanRegion r,unsigned x,unsigned y,bool chroma,bool intra,unsigned threshold,const MagnitudeState& state) {
    unsigned increment=chroma?17:0;
    if(state.seenNonzero) {
        if(!chroma && (x || y)) {
            if(intra) {
                auto zone=[](unsigned p,unsigned end){return p<=end/2?(p<=end/4?0u:1u):(p<=end*3/4?2u:3u);};
                const auto sum=zone(x,r.x)+zone(y,r.y);increment+=sum<=1?4:sum>2?8:12;
            }else increment+=(x<=r.x/2 && y<=r.y/2)?4:8;
        }
        increment+=std::min(3u,unsigned(std::count_if(state.previous.begin(),state.previous.end(),[&](unsigned v){return v>threshold;})))+1;
    }
    return 294+increment;
}
template<class Adaptive,class Bypass>
std::vector<QuantizedCoefficient> readCoefficientLevels(ScanRegion region,const std::vector<CoefficientSignificance>& significance,bool chroma,bool intra,bool transformSkipEnabled,MagnitudeState& state,Adaptive adaptive,Bypass bypass) {
    std::vector<QuantizedCoefficient> coefficients;
    auto fixed=[&](unsigned count){unsigned value=0;while(count--)value=(value<<1)|unsigned(bypass("coeff_abs_level_remaining"));return value;};
    const unsigned escapeBase=transformSkipEnabled?9:3;
    for(const auto& c:significance)if(c.significant) {
        auto greater=[&](unsigned k){return adaptive(magnitudeContext(region,c.x,c.y,chroma,intra,k,state),"coeff_abs_level_greater"+std::to_string(k)+"_flag");};
        unsigned value=1;
        if(greater(1)) {
            value=2;
            if(greater(2)) {
                value=3;
                if(transformSkipEnabled) {
                    if(greater(4))value=greater(8)?9:5+fixed(2);
                    else value=3+fixed(1);
                }
            }
        }
        // History contains the threshold-stage value, before deferred escapes.
        for(unsigned i=4;i>0;--i)state.previous[i]=state.previous[i-1];state.previous[0]=value;state.seenNonzero=true;
        coefficients.push_back({c.x,c.y,std::int32_t(value)});
    }
    for(auto& c:coefficients)if(unsigned(c.value)==escapeBase) {
        unsigned zeros=0;
        while(!bypass("coeff_abs_level_remaining"))if(++zeros>30)throw std::runtime_error("Coefficient escape exceeds supported signed range");
        const auto remainder=((1u<<zeros)-1)+fixed(zeros);
        if(remainder>unsigned(std::numeric_limits<std::int32_t>::max())-escapeBase)throw std::runtime_error("Coefficient magnitude overflow");
        c.value+=std::int32_t(remainder);
    }
    for(auto& c:coefficients)if(bypass("coeff_sign"))c.value=-c.value;
    return coefficients;
}
inline unsigned significanceContext(ScanRegion r,unsigned x,unsigned y,bool chroma,bool intra,const SignificanceState& state) {
    const auto area=(r.x+1)*(r.y+1);
    unsigned increment=chroma?51:area<=4?0:area<=16?17:34;
    if(x!=r.x || y!=r.y) {
        if(x || y) {
            if(chroma)increment+=4;
            else if(intra) {
                auto zone=[](unsigned p,unsigned end){return p<=end/2?(p<=end/4?0u:1u):(p<=end*3/4?2u:3u);};
                const auto sum=zone(x,r.x)+zone(y,r.y);increment+=sum<=1?4:sum>2?8:12;
            }else increment+=(x<=r.x/2 && y<=r.y/2)?4:8;
        }
        increment+=std::min(3u,unsigned(std::count(state.previous.begin(),state.previous.end(),true)))+1;
    }
    return 234+increment;
}
// One reverse-scan coefficient group. Magnitudes/signs interleave between
// groups, so the caller must retain state and consume those before proceeding.
template<class Adaptive>
std::vector<CoefficientSignificance> readSignificanceGroup(ScanRegion r,unsigned stride,unsigned group,bool chroma,bool intra,SignificanceState& state,Adaptive adaptive) {
    const auto scan=coefficientScan(r,stride);
    if(group>=(scan.size()+15)/16)throw std::invalid_argument("Invalid coefficient group");
    const unsigned begin=group*16,end=std::min(unsigned(scan.size()),begin+16);
    std::vector<CoefficientSignificance> values;
    for(unsigned pos=end;pos>begin;) {
        const auto offset=scan[--pos],x=offset%stride,y=offset/stride;
        const bool inferred=(x==0 && y==r.y && !state.bottomSeen) || (y==0 && x==r.x && !state.rightSeen);
        const bool significant=inferred || adaptive(significanceContext(r,x,y,chroma,intra,state),"significant_flag");
        if(significant){state.rightSeen|=x==r.x;state.bottomSeen|=y==r.y;}
        for(unsigned i=4;i>0;--i)state.previous[i]=state.previous[i-1];state.previous[0]=significant;
        values.push_back({x,y,significant,inferred});
    }
    return values;
}
struct QuantizedBlock {
    unsigned width{},height{};
    std::optional<bool> codedBlockFlag;
    std::optional<ScanRegion> region;
    std::vector<std::int32_t> matrix; // row-major, including inferred zeros
    std::vector<CoefficientSignificance> firstGroup;
    std::vector<QuantizedCoefficient> firstLevels;
};
struct IntraTransformSelection {unsigned ist{};bool est{};};
// Internal context identities, separate from the SRCC and mode contexts.
// Run/level each use 12 luma and 12 chroma contexts; last uses 6+6 and 12+10.
inline constexpr unsigned runContextBase=500,levelContextBase=524,last1ContextBase=548,last2ContextBase=560;
template<class Adaptive,class Bypass,class Weighted>
QuantizedBlock readRunLevelBlock(unsigned width,unsigned height,bool coded,bool chroma,Adaptive adaptive,Bypass bypass,Weighted weighted) {
    if(width<2 || height<2 || width>128 || height>128 || (width&(width-1)) || (height&(height-1)))throw std::invalid_argument("Invalid run-level dimensions");
    QuantizedBlock out;out.width=width;out.height=height;out.codedBlockFlag=coded;out.matrix.resize(width*height);
    if(!coded)return out;
    std::vector<unsigned> scan;scan.reserve(width*height);
    for(unsigned diagonal=0;diagonal<width+height-1;++diagonal) {
        if(diagonal%2) {
            int x=int(std::min(diagonal,width-1)),y=int(diagonal)-x;
            for(;x>=0 && y<int(height);--x,++y)scan.push_back(unsigned(y)*width+unsigned(x));
        }else {
            int y=int(std::min(diagonal,height-1)),x=int(diagonal)-y;
            for(;y>=0 && x<int(width);--y,++x)scan.push_back(unsigned(y)*width+unsigned(x));
        }
    }
    auto unary=[&](unsigned base,unsigned maximum,const std::string& name) {
        unsigned value=0;
        while(value<maximum && !adaptive(base+std::min(value,1u),name))++value;
        if(value==maximum) {
            unsigned order=0;
            while(!bypass(name+"_remaining"))if(++order>14)throw std::runtime_error("Run-level escape overflow");
            unsigned suffix=0;for(unsigned i=0;i<order;++i)suffix=(suffix<<1)|unsigned(bypass(name+"_remaining"));
            value+=(1u<<order)-1+suffix;
        }
        return value;
    };
    unsigned position=0,previousLevel=6;
    for(;;) {
        const unsigned rank=std::min(previousLevel-1,5u),context=rank*2+(chroma?12:0);
        const unsigned run=unary(runContextBase+context,16,"coeff_run");
        if(run>=scan.size()-position)throw std::runtime_error("Coefficient run exceeds transform");
        position+=run;
        const unsigned level=unary(levelContextBase+context,8,"coeff_level_minus1")+1;
        if(level>32767)throw std::runtime_error("Run-level coefficient exceeds signed 16-bit range");
        const auto offset=scan[position];
        const auto value=bypass("coeff_sign")?-std::int32_t(level):std::int32_t(level);
        out.matrix[offset]=value;out.firstLevels.push_back({offset%width,offset/width,value});
        if(!out.region)out.region=ScanRegion{offset%width,offset/width};
        else {out.region->x=std::max(out.region->x,offset%width);out.region->y=std::max(out.region->y,offset/width);}
        if(position+1==scan.size())break;
        unsigned logarithm=0;for(unsigned n=position+1;n>1;n>>=1)++logarithm;
        if(weighted(last1ContextBase+rank+(chroma?6:0),last2ContextBase+logarithm+(chroma?12:0),"coeff_last"))break;
        previousLevel=level;++position;
    }
    return out;
}
// Ordinary unsplit luma intra SRCC tail. EnhancedStEnableFlag is derived1
// in the supplied syntax. Zero CTP has neither IST nor a trailing EST bin.
template<class Adaptive>
IntraTransformSelection readUnsplitIntraTransformSelection(const QuantizedBlock& block,bool istEnabled,bool pictureTs,bool enhancedTs,Adaptive adaptive) {
    IntraTransformSelection selection;if(!block.region)return selection;
    if(block.matrix.size()!=block.width*block.height)throw std::invalid_argument("Incomplete quantized matrix for transform selection");
    if(istEnabled && block.width<64 && block.height<64) {
        const auto even=std::count_if(block.matrix.begin(),block.matrix.end(),[](auto value){return value%2==0;});
        selection.ist=(!pictureTs && (block.region->x>=16 || block.region->y>=16))?0:unsigned(even%2==0);
        if(pictureTs)selection.ist=enhancedTs?(selection.ist?2:1):0;
    }
    if(!selection.ist)selection.est=adaptive(458,"est_tu_flag");
    return selection;
}
template<class Adaptive,class Bypass>
QuantizedBlock readSrccBlock(unsigned width,unsigned height,bool coded,bool chroma,bool intra,bool pictureTs,Adaptive adaptive,Bypass bypass) {
    if(width<2 || height<2 || width>128 || height>128 || (width&(width-1)) || (height&(height-1)))throw std::invalid_argument("Invalid transform dimensions");
    QuantizedBlock out;out.width=width;out.height=height;out.codedBlockFlag=coded;out.matrix.resize(width*height);
    if(!coded)return out;
    const auto x=readScanRegionAxis(width,chroma,false,adaptive,bypass);
    const auto y=readScanRegionAxis(height,chroma,true,adaptive,bypass);out.region=ScanRegion{x,y};
    SignificanceState significance;MagnitudeState magnitude;
    const unsigned groups=((x+1)*(y+1)+15)/16;
    for(unsigned group=groups;group>0;) {
        auto positions=readSignificanceGroup(*out.region,width,--group,chroma,intra,significance,adaptive);
        auto levels=readCoefficientLevels(*out.region,positions,chroma,intra,pictureTs,magnitude,adaptive,bypass);
        for(const auto& c:levels)out.matrix[c.y*width+c.x]=c.value;
        if(group==groups-1){out.firstGroup=std::move(positions);out.firstLevels=std::move(levels);}
    }
    return out;
}
}
