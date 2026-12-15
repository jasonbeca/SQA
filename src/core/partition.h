#pragma once
#include "syntax.h"
namespace sqa {
// depth counts recursive QT/BT/EQT splits; cuDepth mirrors CModel's `cud`
// used by Selection Info and deliberately has different BT/EQT increments.
struct CodingNode {unsigned x{},y{},width{},height{},depth{};bool qtAllowed{true};unsigned cuDepth{};};
struct SplitPermissions {bool none{},qt{},btVertical{},btHorizontal{},eqtVertical{},eqtHorizontal{};};
enum class SplitMode {None,Qt,BtVertical,BtHorizontal,EqtVertical,EqtHorizontal};
// ChildSizeOccur4: descendants decode luma first; the owning node decodes
// its chroma CU only after all those descendants (table33 and table70).
inline bool splitSeparatesChroma(const CodingNode& n,SplitMode mode) {
    switch(mode) {
        case SplitMode::None:return false;
        case SplitMode::Qt:return n.width==8 || n.height==8;
        case SplitMode::BtVertical:return n.width==8;
        case SplitMode::BtHorizontal:return n.height==8;
        case SplitMode::EqtVertical:return n.width==16 || n.height==8;
        case SplitMode::EqtHorizontal:return n.height==16 || n.width==8;
    }
    throw std::invalid_argument("Invalid split mode");
}
inline const char* splitName(SplitMode mode){constexpr const char* names[]={"NO_SPLIT","SPLIT_QT","SPLIT_BT_VER","SPLIT_BT_HOR","SPLIT_EQT_VER","SPLIT_EQT_HOR"};return names[unsigned(mode)];}
inline std::vector<CodingNode> splitChildren(const CodingNode& n,SplitMode mode,unsigned pictureWidth,unsigned pictureHeight) {
    std::vector<CodingNode> children;
    const unsigned cuDepthIncrement = mode==SplitMode::Qt ? 1u
        : mode==SplitMode::BtVertical ? unsigned(n.width>n.height)
        : mode==SplitMode::BtHorizontal ? unsigned(n.height>n.width)
        : (mode==SplitMode::EqtVertical || mode==SplitMode::EqtHorizontal) ? unsigned(n.width!=n.height)
        : 0u;
    auto add=[&](unsigned dx,unsigned dy,unsigned w,unsigned h,bool qt){
        if(!w || !h)throw std::invalid_argument("Split creates zero-sized child");
        if(n.x+dx<pictureWidth && n.y+dy<pictureHeight)children.push_back({n.x+dx,n.y+dy,w,h,n.depth+1,qt,n.cuDepth+cuDepthIncrement});
    };
    const auto w=n.width,h=n.height;
    switch(mode) {
        case SplitMode::None:break;
        case SplitMode::Qt:
            if(w%2 || h%2)throw std::invalid_argument("QT requires even dimensions");
            add(0,0,w/2,h/2,true);add(w/2,0,w/2,h/2,true);add(0,h/2,w/2,h/2,true);add(w/2,h/2,w/2,h/2,true);break;
        case SplitMode::BtVertical:
            if(w%2)throw std::invalid_argument("BT requires even width");
            add(0,0,w/2,h,false);add(w/2,0,w/2,h,false);break;
        case SplitMode::BtHorizontal:
            if(h%2)throw std::invalid_argument("BT requires even height");
            add(0,0,w,h/2,false);add(0,h/2,w,h/2,false);break;
        case SplitMode::EqtVertical:
            if(w%4 || h%2)throw std::invalid_argument("Invalid vertical EQT dimensions");
            add(0,0,w/4,h,false);add(w/4,0,w/2,h/2,false);add(w/4,h/2,w/2,h/2,false);add(w*3/4,0,w/4,h,false);break;
        case SplitMode::EqtHorizontal:
            if(h%4 || w%2)throw std::invalid_argument("Invalid horizontal EQT dimensions");
            add(0,0,w,h/4,false);add(0,h/4,w/2,h/2,false);add(w/2,h/4,w/2,h/2,false);add(0,h*3/4,w,h/4,false);break;
    }
    return children;
}
inline SplitPermissions allowedSplits(const Sequence& s,const CodingNode& n,unsigned picWidth,unsigned picHeight,bool intraOrResampled) {
    if(!n.width || !n.height || n.width>128 || n.height>128 || (n.width&(n.width-1)) || (n.height&(n.height-1)) || n.x>=picWidth || n.y>=picHeight || !s.minCuSize || !s.maxPartRatio)throw std::invalid_argument("Invalid coding-tree geometry or limits");
    SplitPermissions a;const auto w=n.width,h=n.height;
    const bool right=w>picWidth-n.x,bottom=h>picHeight-n.y;
    const bool special=(w==64 && h>64)||(h==64 && w>64);
    if(right || bottom) {
        if(intraOrResampled && w>64 && h>64){a.qt=true;a.none=true;}
        else if(special && w<=s.maxBtSize && h<=s.maxBtSize){a.btHorizontal=true;a.btVertical=true;}
        else if((right && bottom) || w>s.maxBtSize || h>s.maxBtSize)a.qt=true;
        else if(right)a.btVertical=true;else a.btHorizontal=true;
    }else if(special) {
        if(w<=s.maxBtSize && h<=s.maxBtSize){a.btHorizontal=true;a.btVertical=true;}
        a.none=true;
    }else if(n.depth>=s.maxSplitTimes)a.none=true;
    else if(intraOrResampled && w==128 && h==128){a.qt=true;a.none=true;}
    else {
        a.none=w<=h*s.maxPartRatio && h<=w*s.maxPartRatio;
        a.qt=w>s.minQtSize && n.qtAllowed;
        a.btVertical=w<=s.maxBtSize && h<=s.maxBtSize && w>s.minCuSize && h<s.maxPartRatio*w;
        a.btHorizontal=w<=s.maxBtSize && h<=s.maxBtSize && h>s.minCuSize && w<s.maxPartRatio*h;
        a.eqtVertical=w<=s.maxEqtSize && h<=s.maxEqtSize && h>=s.minCuSize*2 && w>=s.minCuSize*4 && h*4<=s.maxPartRatio*w;
        a.eqtHorizontal=w<=s.maxEqtSize && h<=s.maxEqtSize && w>=s.minCuSize*2 && h>=s.minCuSize*4 && w*4<=s.maxPartRatio*h;
    }
    return a;
}
// Neighbor dimensions must come from decoded, available left/top blocks.
template<class Bin>
SplitMode readSplit(const SplitPermissions& a,const CodingNode& n,bool intra,unsigned leftHeight,unsigned topWidth,Bin bin) {
    const bool bt=a.btVertical||a.btHorizontal,eqt=a.eqtVertical||a.eqtHorizontal;
    const unsigned neighbors=unsigned(leftHeight && leftHeight<n.height)+unsigned(topWidth && topWidth<n.width);
    if(!a.none && !a.qt && !bt && !eqt)throw std::runtime_error("No legal split mode");
    bool qt=a.qt;
    if(a.qt && (a.none || bt || eqt))qt=bin(10+(intra && n.width==128?3:neighbors),"qt_split_flag");
    if(qt)return SplitMode::Qt;
    bool bet=!a.none;
    if(a.none && (bt || eqt))bet=bin(14+neighbors+(n.width*n.height>1024?0:n.width*n.height>256?3:6),"bet_split_flag");
    if(!bet)return SplitMode::None;
    bool extended=!bt;if(bt && eqt)extended=bin(23+neighbors,"bet_split_type_flag");
    const bool vertical=extended?a.eqtVertical:a.btVertical,horizontal=extended?a.eqtHorizontal:a.btHorizontal;
    bool direction=vertical;
    if(vertical && horizontal)direction=bin(26+(n.width==128 && n.height==64?4:n.width==64 && n.height==128?3:n.height>n.width?2:n.width>n.height?1:0),"bet_split_dir_flag");
    return extended?(direction?SplitMode::EqtVertical:SplitMode::EqtHorizontal):(direction?SplitMode::BtVertical:SplitMode::BtHorizontal);
}
}
