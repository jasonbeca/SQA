#pragma once
#include "partition.h"
#include <algorithm>
#include <optional>
#include <vector>

namespace sqa {
struct CuQpRecord {
    CodingNode geometry;
    unsigned predictor{},qp{},codedCountBefore{};
    int delta{};
    bool deltaCoded{},nonzero{};
    bool privateArithmetic{},mosaicOnly{};
};

// dec_eco_cu_delta_qp uses four independent contexts. A zero first bin
// introduces an unsigned unary magnitude-minus-one and a bypass sign.
template<class Adaptive,class Bypass>
int readCuQpDelta(unsigned codedCount,unsigned bitDepth,Adaptive adaptive,Bypass bypass) {
    if(bitDepth!=8 && bitDepth!=10)throw std::invalid_argument("Unsupported CU QP bit depth");
    if(adaptive(640+std::min(codedCount,2u),"cu_qp_delta_abs"))return 0;
    unsigned magnitude=1;
    const unsigned maximum=32+4*(bitDepth-8);
    while(!adaptive(643,"cu_qp_delta_abs")) {
        if(++magnitude>maximum)throw std::runtime_error("CU QP delta outside profile range");
    }
    return bypass("cu_qp_delta_sign")?-int(magnitude):int(magnitude);
}

class CuQpGroupState {
    unsigned width_,height_,columns_,groupArea_,patchQp_,range_,predictor_,codedCount_{};
public:
    std::vector<int> scuQps;
    CuQpGroupState(unsigned width,unsigned height,unsigned groupLog2,unsigned patchQp,unsigned bitDepth)
        :width_(width),height_(height),columns_((width+3)/4),groupArea_(groupLog2<=6?1u<<(2*groupLog2):0),
         patchQp_(patchQp),range_(64+8*(bitDepth-8)),predictor_(patchQp),
         scuQps(std::size_t(columns_)*((height+3)/4),-1) {
        if(!width || !height || groupLog2<3 || groupLog2>6 || (bitDepth!=8 && bitDepth!=10) || patchQp>=range_)
            throw std::invalid_argument("Invalid CU QP group parameters");
    }
    unsigned at(unsigned x,unsigned y)const {
        if(x>=width_ || y>=height_)throw std::runtime_error("CU QP coordinate outside picture");
        const int value=scuQps.at(std::size_t(y/4)*columns_+x/4);
        if(value<0)throw std::runtime_error("CU QP owner has not been decoded");
        return unsigned(value);
    }
    // Invoked on every visited luma coding node, before its split syntax.
    void beginNode(const CodingNode& node) {
        std::optional<unsigned> leftQp;
        if(node.x && node.y<height_) {
            const int left=scuQps.at(std::size_t(node.y/4)*columns_+(node.x-1)/4);
            if(left>=0)leftQp=unsigned(left);
        }
        beginNode(node,leftQp);
    }
    // Public/private groups share the actual owner QP grid but have distinct
    // predictors/counts. The caller supplies the domain-eligible left owner.
    void beginNode(const CodingNode& node,std::optional<unsigned> leftQp) {
        if(node.width*node.height<groupArea_)return;
        if(leftQp && *leftQp>=range_)throw std::runtime_error("Invalid left owner CU QP");
        codedCount_=0;predictor_=leftQp.value_or(patchQp_);
    }
    unsigned predictor()const{return predictor_;}
    unsigned codedCount()const{return codedCount_;}
    unsigned applyDelta(int delta)const {
        const int maximum=int(range_/2);
        if(delta < -maximum || delta>maximum)throw std::runtime_error("CU QP delta outside profile range");
        return unsigned((int(predictor_)+delta+int(range_))%int(range_));
    }
    void publishOwner(const CodingNode& node,unsigned qp) {
        if(qp>=range_ || node.x%4 || node.y%4 || !node.width || !node.height || node.x>=width_ || node.y>=height_)
            throw std::runtime_error("Invalid decoded CU QP geometry or value");
        for(unsigned y=node.y/4;y<(std::min(height_,node.y+node.height)+3)/4;++y)
            for(unsigned x=node.x/4;x<(std::min(width_,node.x+node.width)+3)/4;++x){
                auto& value=scuQps.at(std::size_t(y)*columns_+x);
                if(value>=0)throw std::runtime_error("Decoded CU QP owners overlap");
                value=int(qp);
            }
    }
    void advance(unsigned qp,bool nonzero) {
        if(qp>=range_)throw std::runtime_error("Invalid CU QP group update");
        if(nonzero){++codedCount_;predictor_=qp;}
    }
    void finish(const CodingNode& node,unsigned qp,bool nonzero) {
        publishOwner(node,qp);advance(qp,nonzero);
    }
};
} // namespace sqa
