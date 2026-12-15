#pragma once
#include "leaf.h"
#include "privacy_map.h"
namespace sqa {
// A withheld CU has parsed split geometry but no decoded prediction class.
struct DecodedCodingBlock {CodingNode geometry;std::optional<PredictionClass> prediction;bool rcm{};};
class CodingMap {
    unsigned width_,height_,stride_;
    std::vector<unsigned> cells_;
    std::vector<DecodedCodingBlock> blocks_;
    std::shared_ptr<PrivacyMap> privacy_;
public:
    const std::vector<DecodedCodingBlock>& blocks()const{return blocks_;}
    CodingMap(unsigned width,unsigned height,std::shared_ptr<PrivacyMap> privacy={}):width_(width),height_(height),stride_((width+3)/4),privacy_(std::move(privacy)) {
        if(!width || !height || width>16384 || height>16384)throw std::invalid_argument("Invalid coding map dimensions");
        cells_.resize(std::size_t(stride_)*((height+3)/4));
    }
    const DecodedCodingBlock* at(int x,int y)const {
        if(x<0 || y<0 || unsigned(x)>=width_ || unsigned(y)>=height_)return nullptr;
        if(privacy_ && !privacy_->allows(unsigned(x),unsigned(y)))return nullptr;
        const auto index=cells_[(unsigned(y)/4)*stride_+unsigned(x)/4];return index?&blocks_[index-1]:nullptr;
    }
    void publish(CodingNode node,std::optional<PredictionClass> prediction,bool rcm=false) {
        if(node.x%4 || node.y%4 || !node.width || !node.height || node.width%4 || node.height%4 || node.x>=width_ || node.y>=height_ || node.width>width_-node.x || node.height>height_-node.y)throw std::invalid_argument("Invalid coding block geometry");
        for(unsigned y=node.y;y<node.y+node.height;y+=4)for(unsigned x=node.x;x<node.x+node.width;x+=4)if(cells_[(y/4)*stride_+x/4])throw std::runtime_error("Coding block overlaps decoded map");
        blocks_.push_back({node,prediction,rcm});
        for(unsigned y=node.y;y<node.y+node.height;y+=4)for(unsigned x=node.x;x<node.x+node.width;x+=4)cells_[(y/4)*stride_+x/4]=unsigned(blocks_.size());
    }
};
}
