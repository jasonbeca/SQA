#pragma once
#include "leaf.h"
#include "sample_plane.h"
#include "intra_prediction.h"
#include <span>
#include <algorithm>
namespace sqa {
inline unsigned dcPrediction(unsigned width,unsigned height,unsigned bitDepth,std::span<const unsigned> top,std::span<const unsigned> left) {
    if(!width || !height || width>128 || height>128 || (width&(width-1)) || (height&(height-1)) || bitDepth<8 || bitDepth>16 || (!top.empty() && top.size()!=width) || (!left.empty() && left.size()!=height))throw std::invalid_argument("Invalid DC references");
    unsigned sum=0;for(auto samples:{top,left})for(auto value:samples){if(value>=(1u<<bitDepth))throw std::invalid_argument("Invalid reference sample");sum+=value;}
    if(!top.empty() && !left.empty())return ((sum+((width+height)>>1))*(4096/(width+height)))>>12;
    if(!top.empty())return (sum+width/2)/width;
    if(!left.empty())return (sum+height/2)/height;
    return 1u<<(bitDepth-1);
}
struct ReconstructedLeaf {
    std::vector<unsigned> prediction,reconstructed;
    std::vector<IntraPredictionTrace> intra;
    IntraPredictionTrace* captureIntra(){intra.emplace_back();return &intra.back();}
};
// External boundaries may be fully present or absent. Partial-reference
// substitution and patch/privacy restrictions need caller-side routing.
inline ReconstructedLeaf reconstructDcLeaf(SamplePlane& plane,const CodingNode& node,const std::vector<LumaTransformBlock>& blocks,const std::vector<std::vector<std::int32_t>>& residuals,std::span<const unsigned> modes={},bool mipf=false) {
    const auto bitDepth=plane.bitDepth();
    if(!modes.empty() && modes.size()!=blocks.size())throw std::invalid_argument("TB prediction mode count mismatch");
    if(!node.width || !node.height || node.width>128 || node.height>128 || node.x>=plane.width() || node.y>=plane.height() || node.width>plane.width()-node.x || node.height>plane.height()-node.y || blocks.size()!=residuals.size())throw std::invalid_argument("Invalid leaf reconstruction inputs");
    ReconstructedLeaf out;out.prediction.resize(node.width*node.height);out.reconstructed.resize(node.width*node.height);
    for(unsigned y=0;y<node.height;++y)for(unsigned x=0;x<node.width;++x)if(plane.decodedSample(int(node.x+x),int(node.y+y)))throw std::runtime_error("Leaf overlaps previously reconstructed samples");
    const auto maximum=(1u<<bitDepth)-1;
    for(std::size_t i=0;i<blocks.size();++i) {
        const auto& b=blocks[i];
        if(b.x<node.x || b.y<node.y || b.x-node.x>=node.width || b.y-node.y>=node.height || b.width>node.width-(b.x-node.x) || b.height>node.height-(b.y-node.y) || residuals[i].size()!=b.width*b.height)throw std::invalid_argument("Invalid TB reconstruction geometry");
        std::vector<unsigned> top,left;
        auto boundary=[&](bool horizontal){std::vector<unsigned> values;const auto count=horizontal?b.width:b.height;
            for(unsigned i=0;i<count;++i){const int x=horizontal?int(b.x+i):int(b.x)-1,y=horizontal?int(b.y)-1:int(b.y+i);const auto value=plane.sample(x,y);
                if(value)values.push_back(*value);
                else if(x>=int(node.x) && y>=int(node.y) && !plane.decodedSample(x,y))throw std::runtime_error("Reference TB not reconstructed");
            }
            if(!values.empty() && values.size()!=count)throw std::runtime_error("Partial reference boundary substitution pending");return values;
        };
        top=boundary(true);left=boundary(false);
        const auto mode=modes.empty()?0:modes[i];
        auto* trace=out.captureIntra();
        std::vector<unsigned> prediction;
        if(mode==0 && (b.width>64 || b.height>64)){
            captureIntraReferences(trace,plane,b.x,b.y,b.width,b.height,0,mipf,false,false,false);
            prediction.assign(b.width*b.height,dcPrediction(b.width,b.height,bitDepth,top,left));
            trace->beforeRefinement.assign(prediction.begin(),prediction.end());trace->beforeClip=trace->beforeRefinement;
        }else prediction=ordinaryIntraPrediction(plane,b.x,b.y,b.width,b.height,mode,mipf,false,false,trace);
        std::vector<unsigned> reconstructed(b.width*b.height);
        for(std::size_t j=0;j<reconstructed.size();++j)reconstructed[j]=unsigned(std::clamp(std::int64_t(prediction[j])+residuals[i][j],std::int64_t(0),std::int64_t(maximum)));
        plane.publish(b.x,b.y,b.width,b.height,reconstructed);
        for(unsigned y=0;y<b.height;++y)for(unsigned x=0;x<b.width;++x){const auto p=(b.y-node.y+y)*node.width+b.x-node.x+x;out.prediction[p]=prediction[y*b.width+x];out.reconstructed[p]=reconstructed[y*b.width+x];}
    }
    for(unsigned y=0;y<node.height;++y)for(unsigned x=0;x<node.width;++x)if(!plane.decodedSample(int(node.x+x),int(node.y+y)))throw std::runtime_error("Incomplete reconstructed leaf");
    return out;
}
inline ReconstructedLeaf reconstructOriginDc(const CodingNode& node,const std::vector<LumaTransformBlock>& blocks,const std::vector<std::vector<std::int32_t>>& residuals,unsigned bitDepth) {
    if(node.x || node.y)throw std::invalid_argument("Origin leaf required");
    SamplePlane plane(node.width,node.height,bitDepth);return reconstructDcLeaf(plane,node,blocks,residuals);
}
}
