#pragma once
#include "syntax.h"
#include <algorithm>
#include <set>
namespace sqa {
struct IndexedReference {
    bool library{},active{};
    std::int64_t logicalDoi{};
    unsigned libraryIndex{};
    std::optional<std::size_t> picture;
    std::optional<bool> referenceMarked;
    std::optional<bool> temporalCompatible;
    bool interLayer{};
    unsigned layer{};
};
struct PictureReferences {
    std::optional<std::int64_t> logicalDoi;
    std::array<std::vector<IndexedReference>,2> lists;
};

// CModel com_picman.c assigns Library references ptr = current POC - 1.
// This is the consumer's motion-scaling distance, not a Library display POC.
inline std::optional<std::int64_t> motionReferenceDistance(const IndexedReference& reference,
        std::optional<std::int64_t> currentDistance,
        const std::vector<std::optional<std::int64_t>>& pictureDistances) {
    if(!reference.picture)return std::nullopt;
    // SQA stores twice the display POC as its motion distance. CModel's
    // Library ptr is consumer POC-1, so its distance here is consumer-2.
    if(reference.library || reference.interLayer)return currentDistance?std::optional<std::int64_t>(*currentDistance-2):std::nullopt;
    return *reference.picture<pictureDistances.size()?pictureDistances[*reference.picture]:std::nullopt;
}

enum class PicturePocOrder { Before, After, Unavailable };
// Motion distances use twice the display POC. Preserve missing/invalid values
// instead of relabeling DOI or a Library consumer's synthetic motion ptr.
inline std::optional<std::int64_t> displayPocFromMotionDistance(std::optional<std::int64_t> distance) {
    if(!distance || *distance%2)return std::nullopt;
    return *distance/2;
}

inline PicturePocOrder comparePicturePoc(const std::optional<std::int64_t>& currentPoc,
                                         const std::optional<std::int64_t>& referencePoc) {
    if(!currentPoc || !referencePoc) return PicturePocOrder::Unavailable;
    return *referencePoc < *currentPoc ? PicturePocOrder::Before : PicturePocOrder::After;
}

// Stream/DPB views should use only references that can actually be selected by
// ref_idx. Keep list order (L0 then L1) and collapse duplicate picture entries.
inline std::vector<std::size_t> activeResolvedReferencePictures(const PictureReferences& references) {
    std::vector<std::size_t> result;
    for(const auto& list : references.lists) for(const auto& reference : list) {
        if(!reference.active || !reference.picture) continue;
        if(std::find(result.begin(),result.end(),*reference.picture)==result.end())
            result.push_back(*reference.picture);
    }
    return result;
}

// Header-index binding and display reference marking under successful decode.
// Neither asserts decoded sample readiness or actual DPB allocation/output.
inline std::vector<PictureReferences> indexReferencePictures(const std::vector<NalUnit>& nals,const std::map<std::size_t,Sequence>& sequences,const std::vector<PictureIndexEntry>& pictures) {
    struct Layer {std::optional<unsigned> previous;std::int64_t cycle{};std::map<std::int64_t,std::size_t> indexed;std::set<std::int64_t> marked;bool markingKnown=true;};
    std::map<unsigned,Layer> layers;bool continuityKnown=true;
    // Library indices have their own namespace and survive a sequence end,
    // allowing an embedded library sequence to feed the following display CVS.
    std::map<std::pair<unsigned,unsigned>,std::size_t> libraryPictures;
    std::vector<PictureReferences> out(pictures.size());std::size_t scanned=0;
    for(std::size_t i=0;i<pictures.size();++i){
        const auto& entry=pictures[i];const auto& p=entry.prefix;
        for(;scanned<entry.headerNal && scanned<nals.size();++scanned)if(nals[scanned].type==11 || nals[scanned].type==16){layers.clear();continuityKnown=true;if(nals[scanned].type==16)libraryPictures.clear();}
        if(!p.prefixComplete || !entry.sequenceNal || !sequences.contains(*entry.sequenceNal)){continuityKnown=false;for(auto& [id,state]:layers)state.markingKnown=false;continue;}
        // A missing picture header can hide a DOI wrap. Do not manufacture an
        // absolute DOI or bind later references until an explicit end boundary.
        if(!continuityKnown)continue;
        if(sequences.at(*entry.sequenceNal).libraryStream){
            if(p.libraryPictureIndex)libraryPictures[{p.layer,*p.libraryPictureIndex}]=i;
            continue;
        }
        auto& layer=layers[p.layer];
        if(layer.previous && p.doi<*layer.previous)++layer.cycle;
        layer.previous=p.doi;const auto doi=layer.cycle*256+p.doi;out[i].logicalDoi=doi;
        if(!p.referencePrefixComplete)layer.markingKnown=false;
        std::set<std::int64_t> referenced;
        if(p.referencePrefixComplete)for(unsigned list=0;list<2;++list){
            auto base=doi;
            for(std::size_t j=0;j<p.references[list].size();++j){
                const auto& r=p.references[list][j];IndexedReference resolved;
                resolved.library=r.library;resolved.libraryIndex=r.libraryIndex;resolved.active=j<p.activeReferences[list];resolved.layer=p.layer;
                if(!r.library){
                    base-=r.deltaDoi;resolved.logicalDoi=base;
                    const auto& sequence=sequences.at(*entry.sequenceNal);
                    if(base==doi && p.layer<sequence.layers.size() && !sequence.layers[p.layer].independent && sequence.layers[p.layer].referenceLayer){
                        resolved.interLayer=true;resolved.layer=*sequence.layers[p.layer].referenceLayer;
                    }
                    if(!resolved.interLayer)referenced.insert(base);
                    const auto target=layers.find(resolved.layer);
                    const auto& referenceState=target==layers.end()?layer:target->second;
                    const auto match=referenceState.indexed.find(base);
                    if(target!=layers.end() && match!=referenceState.indexed.end()){
                        resolved.picture=match->second;
                        resolved.temporalCompatible=pictures[match->second].prefix.temporal<=p.temporal;
                    }
                    if(target!=layers.end() && referenceState.markingKnown)resolved.referenceMarked=referenceState.marked.contains(base);
                }else{
                    const auto match=libraryPictures.find({p.layer,r.libraryIndex});
                    if(match!=libraryPictures.end())resolved.picture=match->second;
                }
                out[i].lists[list].push_back(resolved);
            }
        }
        // Both complete lists preserve reference marks, including inactive slots.
        // Once removed, a historical picture can never acquire its mark again.
        if(layer.markingKnown){std::erase_if(layer.marked,[&](auto old){return !referenced.contains(old);});layer.marked.insert(doi);}
        layer.indexed.emplace(doi,i);
    }
    return out;
}
}
