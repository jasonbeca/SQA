#pragma once
#include "partition.h"
namespace sqa {
struct TreeTask {CodingNode geometry;unsigned constraint{};bool lumaOnly{},chromaOnly{};std::vector<std::pair<CodingNode,SplitMode>> path;};
// Leaves stay current until payload completion. Chroma follows all descendants.
class TreeCursor {
    unsigned pictureWidth_,pictureHeight_;
    std::vector<TreeTask> pending_;
public:
    TreeCursor(CodingNode root,unsigned pictureWidth,unsigned pictureHeight):pictureWidth_(pictureWidth),pictureHeight_(pictureHeight),pending_{{root,0,false,false}} {
        if(!pictureWidth || !pictureHeight || root.x>=pictureWidth || root.y>=pictureHeight || !root.width || !root.height)throw std::invalid_argument("Invalid coding tree root");
    }
    bool empty()const{return pending_.empty();}
    std::size_t pendingCount()const{return pending_.size();}
    const TreeTask& current()const{if(empty())throw std::runtime_error("Coding tree exhausted");return pending_.back();}
    void finishCurrent(){if(empty())throw std::runtime_error("Coding tree exhausted");pending_.pop_back();}
    void expand(SplitMode split,unsigned childConstraint,bool intra=true) {
        const auto task=current();
        if(task.chromaOnly || split==SplitMode::None || childConstraint>2)throw std::invalid_argument("Invalid tree expansion");
        const auto children=splitChildren(task.geometry,split,pictureWidth_,pictureHeight_);
        if(children.empty())throw std::runtime_error("No visible coding tree children");
        const bool separates=!task.lumaOnly && splitSeparatesChroma(task.geometry,split);
        auto childPath=task.path;
        childPath.emplace_back(task.geometry,split);
        pending_.pop_back();
        if(separates)pending_.push_back({task.geometry,0,false,true,childPath});
        for(auto it=children.rbegin();it!=children.rend();++it)pending_.push_back({*it,childConstraint,task.lumaOnly || separates,false,childPath});
    }
};
}
