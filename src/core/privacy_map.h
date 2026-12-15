#pragma once
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <vector>

namespace sqa {
// Real decoded privacy levels, at the normative four-luma-sample granularity.
// The read level applies only during decoding; finished picture consumers see
// all actually decoded samples. Unknown samples remain unavailable separately.
class PrivacyMap {
    unsigned width_,height_,columns_,readLevel_{2};
    bool permission_;
    std::vector<unsigned char> levels_,owned_;
public:
    PrivacyMap(unsigned width,unsigned height,bool permission=true):width_(width),height_(height),columns_((width+3)/4),permission_(permission),
        levels_(std::size_t(columns_)*((height+3)/4)),owned_(levels_.size()) {
        if(!width || !height)throw std::invalid_argument("Invalid privacy map dimensions");
    }
    unsigned width()const{return width_;}
    unsigned height()const{return height_;}
    unsigned readLevel()const{return readLevel_;}
    bool permission()const{return permission_;}
    void select(unsigned level){if(level>2)throw std::invalid_argument("Invalid privacy read level");readLevel_=level;}
    unsigned level(unsigned x,unsigned y)const {
        if(x>=width_ || y>=height_)throw std::out_of_range("Privacy coordinate outside picture");
        return levels_[std::size_t(y/4)*columns_+x/4];
    }
    bool allows(unsigned x,unsigned y)const{return readLevel_>=level(x,y);}
    void publish(unsigned x,unsigned y,unsigned width,unsigned height,unsigned value){
        if(value>1 || x%4 || y%4 || !width || !height || width%4 || height%4 || x>=width_ || y>=height_)
            throw std::invalid_argument("Invalid privacy CU geometry");
        for(unsigned yy=y/4;yy<(std::min(height_,y+height)+3)/4;++yy)
            for(unsigned xx=x/4;xx<(std::min(width_,x+width)+3)/4;++xx){
                const auto at=std::size_t(yy)*columns_+xx;
                if(owned_[at])throw std::runtime_error("Privacy CU owners overlap");
                levels_[at]=static_cast<unsigned char>(value);owned_[at]=1;
            }
    }
    unsigned inherited(unsigned x,unsigned y,unsigned width,unsigned height)const {
        if(!width || !height || x+width>width_ || y+height>height_)throw std::runtime_error("Invalid chroma privacy region");
        const auto result=level(x,y);
        for(unsigned yy=y;yy<y+height;yy+=4)for(unsigned xx=x;xx<x+width;xx+=4)
            if(!owned_[std::size_t(yy/4)*columns_+xx/4] || level(xx,yy)!=result)
                throw std::runtime_error("Chroma privacy region has missing or inconsistent luma owners");
        return result;
    }
};
} // namespace sqa
