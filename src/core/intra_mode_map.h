#pragma once
#include "leaf.h"
#include "sample_plane.h"
namespace sqa {
// Ordinary-intra modes at four-sample granularity, distinct from CU geometry
// and reconstructed pixels. Non-intra/unavailable neighbors have no mode.
class IntraModeMap {
    unsigned width_,height_;
    SamplePlane modes_;
public:
    IntraModeMap(unsigned width,unsigned height,std::shared_ptr<PrivacyMap> privacy={}):width_(width),height_(height),modes_((width+3)/4,(height+3)/4,8,std::move(privacy),4) {}
    std::optional<unsigned> at(int x,int y)const {
        if(x<0 || y<0 || unsigned(x)>=width_ || unsigned(y)>=height_)return std::nullopt;
        return modes_.sample(x/4,y/4);
    }
    void publish(const IntraPredictionBlock& b) {
        if(!b.resolvedMode || *b.resolvedMode>65 || b.x%4 || b.y%4 || b.width%4 || b.height%4 || !b.width || !b.height || b.x>=width_ || b.y>=height_ || b.width>width_-b.x || b.height>height_-b.y)throw std::invalid_argument("Invalid intra mode block");
        modes_.publish(b.x/4,b.y/4,b.width/4,b.height/4,std::vector<unsigned>((b.width/4)*(b.height/4),*b.resolvedMode));
    }
    void resolve(std::vector<IntraPredictionBlock>& blocks,FimcState* fimc) {
        for(auto& b:blocks) {
            const auto predictors=fimc?fimc->predictors():spatialIntraPredictors(at(int(b.x)-1,int(b.y)).value_or(0),at(int(b.x),int(b.y)-1).value_or(0));
            b.resolvedMode=resolveLumaMode(b.modeIndex,b.extended,predictors);publish(b);
            if(fimc)fimc->update(*b.resolvedMode);
        }
    }
};
}
