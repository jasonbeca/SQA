#pragma once
#include <vector>
#include <stdexcept>
#include <limits>
namespace sqa {
// Coordinates are always in the luma grid, including chroma callers.
inline bool patchFilterAvailable(const std::vector<unsigned>& ids,bool cross,
        unsigned width,unsigned height,unsigned ctu,int x,int y,int nx,int ny) {
    if(x<0 || y<0 || nx<0 || ny<0 || unsigned(x)>=width || unsigned(y)>=height || unsigned(nx)>=width || unsigned(ny)>=height)return false;
    if(cross)return true;
    if(!ctu)throw std::runtime_error("Patch filter CTU size missing");
    const unsigned columns=(width+ctu-1)/ctu,rows=(height+ctu-1)/ctu;
    if(ids.size()!=std::size_t(columns)*rows)throw std::runtime_error("Patch filter ownership incomplete");
    const auto a=ids.at((unsigned(y)/ctu)*columns+unsigned(x)/ctu);
    const auto b=ids.at((unsigned(ny)/ctu)*columns+unsigned(nx)/ctu);
    if(a==std::numeric_limits<unsigned>::max() || b==std::numeric_limits<unsigned>::max())throw std::runtime_error("Patch filter owner unavailable");
    return a==b;
}
}
