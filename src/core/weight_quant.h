#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>
namespace sqa {
using WeightQuantMatrices = std::array<std::vector<unsigned>,2>;
// SVAC3 defaults and parameter models; aligned with CModel com_tbl.c.
inline constexpr int wqParameterDefaults[2][6] = {
    { 67, 71, 71, 80, 80, 106 },
    { 64, 49, 53, 58, 58,  64 }
};
inline constexpr unsigned wqDefault4[16] = {
    64, 64, 64, 68,
    64, 64, 68, 72,
    64, 68, 76, 80,
    72, 76, 84, 96
};
inline constexpr unsigned wqDefault8[64] = {
    64,  64,  64,  64,  68,  68,  72,  76,
    64,  64,  64,  68,  72,  76,  84,  92,
    64,  64,  68,  72,  76,  80,  88, 100,
    64,  68,  72,  80,  84,  92, 100, 112,
    68,  72,  80,  84,  92, 104, 112, 128,
    76,  80,  84,  92, 104, 116, 132, 152,
    96, 100, 104, 116, 124, 140, 164, 188,
    104, 108, 116, 128, 152, 172, 192, 216
};
inline constexpr unsigned wqModel8[4][64] = {
    
    
    {
        
        0, 0, 0, 4, 4, 4, 5, 5,
        0, 0, 3, 3, 3, 3, 5, 5,
        0, 3, 2, 2, 1, 1, 5, 5,
        4, 3, 2, 2, 1, 5, 5, 5,
        4, 3, 1, 1, 5, 5, 5, 5,
        4, 3, 1, 5, 5, 5, 5, 5,
        5, 5, 5, 5, 5, 5, 5, 5,
        5, 5, 5, 5, 5, 5, 5, 5
    },{
        
        0, 0, 0, 4, 4, 4, 5, 5,
        0, 0, 4, 4, 4, 4, 5, 5,
        0, 3, 2, 2, 2, 1, 5, 5,
        3, 3, 2, 2, 1, 5, 5, 5,
        3, 3, 2, 1, 5, 5, 5, 5,
        3, 3, 1, 5, 5, 5, 5, 5,
        5, 5, 5, 5, 5, 5, 5, 5,
        5, 5, 5, 5, 5, 5, 5, 5
    },{
        
        0, 0, 0, 4, 4, 3, 5, 5,
        0, 0, 4, 4, 3, 2, 5, 5,
        0, 4, 4, 3, 2, 1, 5, 5,
        4, 4, 3, 2, 1, 5, 5, 5,
        4, 3, 2, 1, 5, 5, 5, 5,
        3, 2, 1, 5, 5, 5, 5, 5,
        5, 5, 5, 5, 5, 5, 5, 5,
        5, 5, 5, 5, 5, 5, 5, 5
    },{
        
        0, 0, 0, 3, 2, 1, 5, 5,
        0, 0, 4, 3, 2, 1, 5, 5,
        0, 4, 4, 3, 2, 1, 5, 5,
        3, 3, 3, 3, 2, 5, 5, 5,
        2, 2, 2, 2, 5, 5, 5, 5,
        1, 1, 1, 5, 5, 5, 5, 5,
        5, 5, 5, 5, 5, 5, 5, 5,
        5, 5, 5, 5, 5, 5, 5, 5
    }
};
inline constexpr unsigned wqModel4[4][16] = {
    
    
    {
        
        0, 4, 3, 5,
        4, 2, 1, 5,
        3, 1, 1, 5,
        5, 5, 5, 5
    },{
        
        0, 4, 4, 5,
        3, 2, 2, 5,
        3, 2, 1, 5,
        5, 5, 5, 5
    },{

        
        0, 4, 3, 5,
        4, 3, 2, 5,
        3, 2, 1, 5,
        5, 5, 5, 5
    },{
        
        0, 3, 1, 5,
        3, 4, 2, 5,
        1, 2, 2, 5,
        5, 5, 5, 5
    }
};
inline WeightQuantMatrices defaultWeightQuantMatrices() {
    return {std::vector<unsigned>(std::begin(wqDefault4),std::end(wqDefault4)),std::vector<unsigned>(std::begin(wqDefault8),std::end(wqDefault8))};
}
inline WeightQuantMatrices parameterWeightQuantMatrices(unsigned parameterIndex,unsigned model,const std::array<int,6>& deltas) {
    if(parameterIndex>2 || model>3)throw std::invalid_argument("Reserved weight quantization parameters");
    std::array<unsigned,6> parameters{};
    for(unsigned i=0;i<6;++i) {
        const auto value=std::int64_t(wqParameterDefaults[parameterIndex==1?0:1][i])+(parameterIndex?deltas[i]:0);
        if(value<1 || value>255)throw std::invalid_argument("Weight quantization parameter outside 1..255");
        parameters[i]=unsigned(value);
    }
    WeightQuantMatrices out;
    for(unsigned i=0;i<16;++i)out[0].push_back(parameters[wqModel4[model][i]]);
    for(unsigned i=0;i<64;++i)out[1].push_back(parameters[wqModel8[model][i]]);
    return out;
}
inline std::vector<unsigned> transformWeightQuantMatrix(const WeightQuantMatrices& matrices,unsigned width,unsigned height) {
    if(width<2 || height<2 || width>128 || height>128 || (width&(width-1)) || (height&(height-1)))throw std::invalid_argument("Invalid weighted transform geometry");
    const bool small=width==4 && height==4;
    const auto& matrix=matrices[small?0:1];
    if(matrix.size()!=(small?16u:64u))throw std::invalid_argument("Incomplete active weight quantization matrix");
    unsigned maximum=width>height?width:height,scale=1;
    if(!small && maximum<8)throw std::invalid_argument("Weighted transform geometry below 8 except 4x4");
    if(!small)scale=maximum/8;
    std::vector<unsigned> out(width*height);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
        out[y*width+x]=(x>=32 || y>=32)?0:matrix[(y/scale)*(small?4:8)+x/scale];
    return out;
}
}
