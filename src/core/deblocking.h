#pragma once
#include "sample_plane.h"
#include "deblocking_refinement.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sqa {

struct DeblockParams {
    int alphaCOffset{0};
    int betaOffset{0};
    int chromaQpDeltaCb{0};
    int chromaQpDeltaCr{0};
    int dfType{1}; // 1 = improved deblock filter (DBK_SCC)
    bool disabled{false};
    unsigned qp{45};
    std::array<DbrDirectionParameters,2> dbr; // vertical, horizontal
    unsigned lcuSize{};
    std::vector<unsigned> lcuQps;
    std::vector<int> scuQps;
};

namespace deblock_detail {

inline constexpr std::array<std::uint8_t, 64> alphaTable = {
    0,  0,  0,  0,  0,  0,  0,  0,
    1,  1,  1,  1,  1,  1,  1,  1,
    1,  1,  1,  1,  1,  2,  2,  2,
    2,  2,  2,  3,  3,  3,  3,  4,
    4,  4,  5,  5,  6,  6,  7,  7,
    8,  9,  10, 10, 11, 12, 13, 15,
    16, 17, 19, 21, 23, 25, 27, 29,
    32, 35, 38, 41, 45, 49, 54, 59
};

inline constexpr std::array<std::uint8_t, 64> betaTable = {
    0,  0,  0,  0,  0,  0,  0,  0,
    0,  1,  1,  1,  1,  1,  1,  1,
    1,  1,  1,  1,  1,  1,  2,  2,
    2,  2,  2,  2,  3,  3,  3,  3,
    4,  4,  5,  5,  5,  6,  6,  7,
    8,  8,  9,  10, 11, 12, 13, 14,
    15, 16, 17, 18, 19, 20, 21, 22,
    23, 23, 24, 24, 25, 25, 26, 27
};

inline constexpr std::array<int, 64> qpChromaAdjust = {
    0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
    10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
    20, 21, 22, 23, 24, 25, 26, 27, 28, 29,
    30, 31, 32, 33, 34, 35, 36, 37, 38, 39,
    40, 41, 42, 42, 43, 43, 44, 44, 45, 45,
    46, 46, 47, 47, 48, 48, 48, 49, 49, 49,
    50, 50, 50, 51
};

struct EdgeLineDecision { int strength{},effectiveStrength{},alpha{},beta{},qp{}; bool refined{}; };

inline EdgeLineDecision edgeLineDecision(std::span<const std::uint16_t> samples, int step, int offset,
                                         int qp, int alphaOffset, int betaOffset, int dfType,
                                         unsigned bitDepth) {
    const int shift1 = int(bitDepth) - 8;
    const int alphaIndex = std::clamp(qp + alphaOffset, 0, 63);
    const int betaIndex = std::clamp(qp + betaOffset, 0, 63);
    const int alpha = int(alphaTable[alphaIndex]) << shift1;
    const int beta = int(betaTable[betaIndex]) << shift1;

    // Line samples: L3, L2, L1, L0 | R0, R1, R2, R3
    const int L3 = int(samples[offset - 4 * step]);
    const int L2 = int(samples[offset - 3 * step]);
    const int L1 = int(samples[offset - 2 * step]);
    const int L0 = int(samples[offset - 1 * step]);
    const int R0 = int(samples[offset + 0 * step]);
    const int R1 = int(samples[offset + 1 * step]);
    const int R2 = int(samples[offset + 2 * step]);
    const int R3 = int(samples[offset + 3 * step]);

    const int absDelta = std::abs(R0 - L0);
    int fs = 0;

    if (dfType && absDelta >= 4 * alpha) {
        fs = 0;
    } else {
        int flatnessLeft = (std::abs(L1 - L0) < beta) ? 2 : 0;
        if (std::abs(L2 - L0) < beta) ++flatnessLeft;
        int flatnessRight = (std::abs(R0 - R1) < beta) ? 2 : 0;
        if (std::abs(R0 - R2) < beta) ++flatnessRight;

        switch (flatnessLeft + flatnessRight) {
        case 6:
            fs = (std::abs(R0 - R1) <= beta / 4 && std::abs(L0 - L1) <= beta / 4 &&
                  (!dfType || (std::abs(R0 - R3) <= beta / 2 && std::abs(L0 - L3) <= beta / 2)) &&
                  absDelta < alpha) ? 4 : 3;
            break;
        case 5:
            fs = (R1 == R0 && L0 == L1 && (!dfType || std::abs(L2 - R2) < alpha)) ? 3 : 2;
            break;
        case 4:
            fs = (flatnessLeft == 2) ? 2 : 1;
            break;
        case 3:
            fs = (std::abs(L1 - R1) < beta) ? 1 : 0;
            break;
        default:
            fs = 0;
            break;
        }
    }

    return {fs,fs,alpha,beta,qp};
}

inline EdgeLineDecision filterEdgeLine(std::span<std::uint16_t> samples, int step, int offset,
                                       int qp, int alphaOffset, int betaOffset, int dfType,
                                       unsigned bitDepth, bool isChroma,
                                       const DbrDirectionParameters* refinement=nullptr,bool skipFiltering=false) {
    auto decision=edgeLineDecision(samples,step,offset,qp,alphaOffset,betaOffset,dfType,bitDepth);
    if(skipFiltering)decision.strength=0;
    int fs=decision.strength;
    const int maxPixel = (1 << bitDepth) - 1;
    const int L3=int(samples[offset-4*step]),L2=int(samples[offset-3*step]);
    const int L1=int(samples[offset-2*step]),L0=int(samples[offset-step]);
    const int R0=int(samples[offset]),R1=int(samples[offset+step]);
    const int R2=int(samples[offset+2*step]),R3=int(samples[offset+3*step]);

    if (isChroma) {
        if (fs > 0) --fs;
        switch (fs) {
        case 3:
            samples[offset - 2 * step] = unsigned(std::clamp((L2 * 3 + L1 * 8 + L0 * 3 + R0 * 2 + 8) >> 4, 0, maxPixel));
            samples[offset + 1 * step] = unsigned(std::clamp((R2 * 3 + R1 * 8 + R0 * 3 + L0 * 2 + 8) >> 4, 0, maxPixel));
            [[fallthrough]];
        case 2:
        case 1:
            samples[offset - 1 * step] = unsigned(std::clamp((L1 * 3 + L0 * 10 + R0 * 3 + 8) >> 4, 0, maxPixel));
            samples[offset + 0 * step] = unsigned(std::clamp((R1 * 3 + R0 * 10 + L0 * 3 + 8) >> 4, 0, maxPixel));
            break;
        default:
            break;
        }
    } else {
        switch (fs) {
        case 4:
            samples[offset - 1 * step] = unsigned(std::clamp((L2 * 3 + L1 * 8 + L0 * 10 + R0 * 8 + R1 * 3 + 16) >> 5, 0, maxPixel));
            samples[offset + 0 * step] = unsigned(std::clamp((R2 * 3 + R1 * 8 + R0 * 10 + L0 * 8 + L1 * 3 + 16) >> 5, 0, maxPixel));
            samples[offset - 2 * step] = unsigned(std::clamp((L2 * 4 + L1 * 5 + L0 * 4 + R0 * 3 + 8) >> 4, 0, maxPixel));
            samples[offset + 1 * step] = unsigned(std::clamp((R2 * 4 + R1 * 5 + R0 * 4 + L0 * 3 + 8) >> 4, 0, maxPixel));
            samples[offset - 3 * step] = unsigned(std::clamp((L3 * 2 + L2 * 2 + L1 * 2 + L0 * 1 + R0 + 4) >> 3, 0, maxPixel));
            samples[offset + 2 * step] = unsigned(std::clamp((R3 * 2 + R2 * 2 + R1 * 2 + R0 * 1 + L0 + 4) >> 3, 0, maxPixel));
            break;
        case 3:
            samples[offset - 1 * step] = unsigned(std::clamp((L2 + (L1 << 2) + (L0 << 2) + (L0 << 1) + (R0 << 2) + R1 + 8) >> 4, 0, maxPixel));
            samples[offset + 0 * step] = unsigned(std::clamp((L1 + (L0 << 2) + (R0 << 2) + (R0 << 1) + (R1 << 2) + R2 + 8) >> 4, 0, maxPixel));
            samples[offset - 2 * step] = unsigned(std::clamp((L2 * 3 + L1 * 8 + L0 * 4 + R0 + 8) >> 4, 0, maxPixel));
            samples[offset + 1 * step] = unsigned(std::clamp((R2 * 3 + R1 * 8 + R0 * 4 + L0 + 8) >> 4, 0, maxPixel));
            break;
        case 2:
            samples[offset - 1 * step] = unsigned(std::clamp(((L1 << 1) + L1 + (L0 << 3) + (L0 << 1) + (R0 << 1) + R0 + 8) >> 4, 0, maxPixel));
            samples[offset + 0 * step] = unsigned(std::clamp(((L0 << 1) + L0 + (R0 << 3) + (R0 << 1) + (R1 << 1) + R1 + 8) >> 4, 0, maxPixel));
            break;
        case 1:
            samples[offset - 1 * step] = unsigned(std::clamp((L0 * 3 + R0 + 2) >> 2, 0, maxPixel));
            samples[offset + 0 * step] = unsigned(std::clamp((R0 * 3 + L0 + 2) >> 2, 0, maxPixel));
            break;
        default:
            break;
        }
    }
    decision.effectiveStrength=fs;
    if(!isChroma && refinement) {
        validateDbrDirection(*refinement);
        const bool zero=decision.strength==0;
        if(zero?refinement->zeroStrengthEnabled:refinement->enabled) {
            const std::array<int,6> before{L2,L1,L0,R0,R1,R2};
            const std::array<int,6> classifier{0,0,(R0-L0+2)>>2,(L0-R0+2)>>2,0,0};
            for(int i=0;i<6;++i) {
                const int at=offset+(i-3)*step,after=samples[at];int value=after;
                if(zero && std::abs(classifier[i])>int(refinement->threshold))
                    value=classifier[i]<0?after-int(refinement->zeroStrengthOffsets[0]):after+int(refinement->zeroStrengthOffsets[1]);
                else if(std::abs(before[i]-after)>int(refinement->threshold))
                    value=((before[i]+after+1)>>1)+(before[i]>after?-int(refinement->offsets[0]):int(refinement->offsets[1]));
                samples[at]=std::uint16_t(std::clamp(value,0,maxPixel));
                decision.refined|=int(samples[at])!=after;
            }
        }
    }
    return decision;
}

} // namespace deblock_detail

enum class EdgeFilterType : std::uint8_t {
    None = 0,
    LumaOnly = 1,
    All = 2
};

// Chroma deblocking is performed on the 16-pixel luma grid, even though the
// edge map can mark CU boundaries on the 8-pixel luma grid.
inline bool deblockingChromaEdgeApplicable(EdgeFilterType type,unsigned lumaBoundary) {
    return type==EdgeFilterType::All && lumaBoundary%16==0;
}

struct DeblockLineDecision {
    unsigned component{};
    bool vertical{};
    unsigned boundaryX{},boundaryY{};
    int qp{},strength{},effectiveStrength{},alpha{},beta{};
    bool refined{},skipped{};
};

struct EdgeMap {
    unsigned widthInScu{0};
    unsigned heightInScu{0};
    // dir 0: vertical edges (x-boundaries), dir 1: horizontal edges (y-boundaries)
    std::vector<std::uint8_t> verEdges;
    std::vector<std::uint8_t> horEdges;
    std::vector<std::uint8_t> skipVer,skipHor;

    EdgeMap(unsigned width, unsigned height)
        : widthInScu((width + 3) / 4), heightInScu((height + 3) / 4),
          verEdges(std::size_t(widthInScu) * heightInScu, 0),
          horEdges(std::size_t(widthInScu) * heightInScu, 0),
          skipVer(std::size_t(widthInScu) * heightInScu,0),skipHor(std::size_t(widthInScu) * heightInScu,0) {}

    void setVer(unsigned scuX, unsigned scuY, EdgeFilterType type) {
        if (scuX < widthInScu && scuY < heightInScu) {
            verEdges[scuY * widthInScu + scuX] = static_cast<std::uint8_t>(type);
        }
    }

    void setHor(unsigned scuX, unsigned scuY, EdgeFilterType type) {
        if (scuX < widthInScu && scuY < heightInScu) {
            horEdges[scuY * widthInScu + scuX] = static_cast<std::uint8_t>(type);
        }
    }

    EdgeFilterType ver(unsigned scuX, unsigned scuY) const {
        if (scuX < widthInScu && scuY < heightInScu) {
            return static_cast<EdgeFilterType>(verEdges[scuY * widthInScu + scuX]);
        }
        return EdgeFilterType::None;
    }

    EdgeFilterType hor(unsigned scuX, unsigned scuY) const {
        if (scuX < widthInScu && scuY < heightInScu) {
            return static_cast<EdgeFilterType>(horEdges[scuY * widthInScu + scuX]);
        }
        return EdgeFilterType::None;
    }

    void setCuEdges(unsigned x, unsigned y, unsigned width, unsigned height, EdgeFilterType type = EdgeFilterType::All) {
        if (x > 0 && (x % 8 == 0)) {
            const unsigned scuX = x / 4;
            const unsigned hScu = height / 4;
            for (unsigned i = 0; i < hScu && (y / 4 + i) < heightInScu; ++i) {
                if (ver(scuX, y / 4 + i) == EdgeFilterType::None) {
                    setVer(scuX, y / 4 + i, type);
                }
            }
        }
        if (y > 0 && (y % 8 == 0)) {
            const unsigned scuY = y / 4;
            const unsigned wScu = width / 4;
            for (unsigned i = 0; i < wScu && (x / 4 + i) < widthInScu; ++i) {
                if (hor(x / 4 + i, scuY) == EdgeFilterType::None) {
                    setHor(x / 4 + i, scuY, type);
                }
            }
        }
    }

    void setInternalHorEdge(unsigned x, unsigned y, unsigned width, EdgeFilterType type = EdgeFilterType::LumaOnly) {
        if (y > 0 && (y % 8 == 0)) {
            const unsigned scuY = y / 4;
            const unsigned wScu = width / 4;
            for (unsigned i = 0; i < wScu && (x / 4 + i) < widthInScu; ++i) {
                if (hor(x / 4 + i, scuY) == EdgeFilterType::None) {
                    setHor(x / 4 + i, scuY, type);
                }
            }
        }
    }

    void setInternalVerEdge(unsigned x, unsigned y, unsigned height, EdgeFilterType type = EdgeFilterType::LumaOnly) {
        if (x > 0 && (x % 8 == 0)) {
            const unsigned scuX = x / 4;
            const unsigned hScu = height / 4;
            for (unsigned i = 0; i < hScu && (y / 4 + i) < heightInScu; ++i) {
                if (ver(scuX, y / 4 + i) == EdgeFilterType::None) {
                    setVer(scuX, y / 4 + i, type);
                }
            }
        }
    }
};

// CModel com_df.c averages the two luma QPs, but maps each chroma QP
// separately before averaging. QPs include the bit-depth offset.
inline std::array<int,3> deblockingBoundaryQps(const DeblockParams& params,
        unsigned width,unsigned height,unsigned bitDepth,unsigned x,unsigned y,bool vertical) {
    if((vertical && !x) || (!vertical && !y) || x>=width || y>=height || bitDepth<8)
        throw std::runtime_error("Invalid deblocking QP boundary");
    auto at=[&](unsigned px,unsigned py)->int{
        if(!params.scuQps.empty()){
            const unsigned columns=(width+3)/4,rows=(height+3)/4;
            if(params.scuQps.size()!=std::size_t(columns)*rows)throw std::runtime_error("Incomplete spatial CU QPs");
            const int qp=params.scuQps.at(std::size_t(py/4)*columns+px/4);
            if(qp<0 || qp>63+8*int(bitDepth-8))throw std::runtime_error("Deblocking CU QP unavailable or outside range");
            return qp;
        }
        if(params.lcuQps.empty())return int(params.qp);
        if(!params.lcuSize)throw std::runtime_error("Spatial deblocking QP has no CTU size");
        const unsigned cols=(width+params.lcuSize-1)/params.lcuSize;
        const unsigned rows=(height+params.lcuSize-1)/params.lcuSize;
        if(params.lcuQps.size()!=std::size_t(cols)*rows)throw std::runtime_error("Incomplete spatial deblocking QPs");
        return int(params.lcuQps.at((py/params.lcuSize)*cols+px/params.lcuSize));
    };
    const int p=at(vertical?x-1:x,vertical?y:y-1),q=at(x,y);
    const int offset=8*int(bitDepth-8);
    auto mapped=[&](int qp,int delta){
        int base=std::clamp(qp+delta-offset,-16,63);
        if(base>=0)base=deblock_detail::qpChromaAdjust[base];
        return std::clamp(base+offset,0,63+offset);
    };
    return {((p+q+1)>>1)-offset,
            ((mapped(p,params.chromaQpDeltaCb)+mapped(q,params.chromaQpDeltaCb)+1)>>1)-offset,
            ((mapped(p,params.chromaQpDeltaCr)+mapped(q,params.chromaQpDeltaCr)+1)>>1)-offset};
}

inline void deblockPicture(SamplePlane& planeY, SamplePlane& planeU, SamplePlane& planeV,
                           const EdgeMap& edgeMap, const DeblockParams& params,
                           std::vector<DeblockLineDecision>* decisions=nullptr) {
    if (params.disabled) return;

    const unsigned width = planeY.width();
    const unsigned height = planeY.height();
    const unsigned bitDepth = planeY.bitDepth();

    auto dataY = planeY.mutableSamples();
    auto dataU = planeU.mutableSamples();
    auto dataV = planeV.mutableSamples();

    // 1. Pass 0: Vertical edges (left boundaries of 4x4 blocks at x_pel > 0, on 8-pixel grid)
    for (unsigned mbY = 0; mbY < height / 4; ++mbY) {
        for (unsigned mbX = 0; mbX < width / 4; ++mbX) {
            if (mbX == 0) continue;
            const auto edgeType = edgeMap.ver(mbX, mbY);
            if (edgeType == EdgeFilterType::None) continue;

            const unsigned xPel = mbX * 4;
            const unsigned yPel = mbY * 4;
            if (xPel % 8 != 0) continue;
            const auto qps=deblockingBoundaryQps(params,width,height,bitDepth,xPel,yPel,true);
            const int qp=qps[0],qpU=qps[1],qpV=qps[2];
            const bool skipped=edgeMap.skipVer.at(std::size_t(mbY)*edgeMap.widthInScu+mbX)!=0;

            // Filter 4 luma rows
            for (unsigned row = 0; row < 4; ++row) {
                const int offset = int((yPel + row) * width + xPel);
                const auto decision=deblock_detail::filterEdgeLine(dataY, 1, offset, int(qp),
                                                                    params.alphaCOffset, params.betaOffset,
                                                                    params.dfType, bitDepth, false,&params.dbr[0],skipped);
                if(decisions)decisions->push_back({0,true,xPel,yPel+row,decision.qp,decision.strength,decision.effectiveStrength,decision.alpha,decision.beta,decision.refined,skipped});
            }

            // Chroma vertical filtering on 16-pixel luma grid (8-pixel chroma grid)
            if (deblockingChromaEdgeApplicable(edgeType,xPel)) {
                const unsigned cX = xPel / 2;
                const unsigned cY = yPel / 2;
                const unsigned cWidth = width / 2;
                for (unsigned row = 0; row < 2; ++row) {
                    const int offset = int((cY + row) * cWidth + cX);
                    const auto decisionU=deblock_detail::filterEdgeLine(dataU, 1, offset, qpU,
                                                                         params.alphaCOffset, params.betaOffset,
                                                                         params.dfType, bitDepth, true,nullptr,skipped);
                    const auto decisionV=deblock_detail::filterEdgeLine(dataV, 1, offset, qpV,
                                                                         params.alphaCOffset, params.betaOffset,
                                                                         params.dfType, bitDepth, true,nullptr,skipped);
                    if(decisions){decisions->push_back({1,true,cX,cY+row,decisionU.qp,decisionU.strength,decisionU.effectiveStrength,decisionU.alpha,decisionU.beta,false,skipped});
                                  decisions->push_back({2,true,cX,cY+row,decisionV.qp,decisionV.strength,decisionV.effectiveStrength,decisionV.alpha,decisionV.beta,false,skipped});}
                }
            }
        }
    }

    // 2. Pass 1: Horizontal edges (top boundaries of 4x4 blocks at y_pel > 0, on 8-pixel grid)
    for (unsigned mbY = 0; mbY < height / 4; ++mbY) {
        if (mbY == 0) continue;
        for (unsigned mbX = 0; mbX < width / 4; ++mbX) {
            const auto edgeType = edgeMap.hor(mbX, mbY);
            if (edgeType == EdgeFilterType::None) continue;

            const unsigned xPel = mbX * 4;
            const unsigned yPel = mbY * 4;
            if (yPel % 8 != 0) continue;
            const auto qps=deblockingBoundaryQps(params,width,height,bitDepth,xPel,yPel,false);
            const int qp=qps[0],qpU=qps[1],qpV=qps[2];
            const bool skipped=edgeMap.skipHor.at(std::size_t(mbY)*edgeMap.widthInScu+mbX)!=0;

            // Filter 4 luma columns
            for (unsigned col = 0; col < 4; ++col) {
                const int offset = int(yPel * width + (xPel + col));
                const auto decision=deblock_detail::filterEdgeLine(dataY, int(width), offset, int(qp),
                                                                    params.alphaCOffset, params.betaOffset,
                                                                    params.dfType, bitDepth, false,&params.dbr[1],skipped);
                if(decisions)decisions->push_back({0,false,xPel+col,yPel,decision.qp,decision.strength,decision.effectiveStrength,decision.alpha,decision.beta,decision.refined,skipped});
            }

            // Chroma horizontal filtering on 16-pixel luma grid (8-pixel chroma grid)
            if (deblockingChromaEdgeApplicable(edgeType,yPel)) {
                const unsigned cX = xPel / 2;
                const unsigned cY = yPel / 2;
                const unsigned cWidth = width / 2;
                for (unsigned col = 0; col < 2; ++col) {
                    const int offset = int(cY * cWidth + (cX + col));
                    const auto decisionU=deblock_detail::filterEdgeLine(dataU, int(cWidth), offset, qpU,
                                                                         params.alphaCOffset, params.betaOffset,
                                                                         params.dfType, bitDepth, true,nullptr,skipped);
                    const auto decisionV=deblock_detail::filterEdgeLine(dataV, int(cWidth), offset, qpV,
                                                                         params.alphaCOffset, params.betaOffset,
                                                                         params.dfType, bitDepth, true,nullptr,skipped);
                    if(decisions){decisions->push_back({1,false,cX+col,cY,decisionU.qp,decisionU.strength,decisionU.effectiveStrength,decisionU.alpha,decisionU.beta,false,skipped});
                                  decisions->push_back({2,false,cX+col,cY,decisionV.qp,decisionV.strength,decisionV.effectiveStrength,decisionV.alpha,decisionV.beta,false,skipped});}
                }
            }
        }
    }
}

} // namespace sqa
