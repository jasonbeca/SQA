#pragma once
#include "lcu.h"
#include "dpb.h"
#include "reference_index.h"
#include <iterator>

namespace sqa {

inline ReferencePictureSamples activeReferenceSamples(const DecodedPictureBuffer& dpb,
        const PictureReferences& references,std::optional<std::int64_t> currentDistance,
        const std::vector<std::optional<std::int64_t>>& distances) {
    std::vector<ReferencePictureSamples> samples0;
    std::vector<std::optional<std::int64_t>> motionDistances0;
    for(const auto& entry:references.lists[0]) {
        if(!entry.active)break;
        if(!entry.picture)throw std::runtime_error("Active L0 reference cannot be resolved");
        const auto frame=dpb.findByIndex(unsigned(*entry.picture));
        if(!frame)throw std::runtime_error("Active L0 filtered reference is unavailable");
        samples0.push_back({&frame->y,&frame->u,&frame->v,ReferenceSampleStage::Filtered,frame->codingType==1});
        samples0.back().libraryMotionIdentity=frame->library || entry.interLayer;
        samples0.back().interLayer=entry.interLayer;samples0.back().spatialMotion=frame->spatialMotion?&*frame->spatialMotion:nullptr;
        samples0.back().producerReferenceDistances={frame->list0Distances,frame->list1Distances};
        motionDistances0.push_back(motionReferenceDistance(entry,currentDistance,distances));
    }
    if(samples0.empty())throw std::runtime_error("Active L0 reference list is empty");
    auto result=samples0.front();result.list0=std::move(samples0);
    result.currentDistance=currentDistance;result.referenceDistances=std::move(motionDistances0);

    if(!references.lists[1].empty()) {
        std::vector<ReferencePictureSamples> samples1;
        std::vector<std::optional<std::int64_t>> motionDistances1;
        for(const auto& entry:references.lists[1]) {
            if(!entry.active)break;
            if(!entry.picture)throw std::runtime_error("Active L1 reference cannot be resolved");
            const auto frame=dpb.findByIndex(unsigned(*entry.picture));
            if(!frame)throw std::runtime_error("Active L1 filtered reference is unavailable");
            samples1.push_back({&frame->y,&frame->u,&frame->v,ReferenceSampleStage::Filtered,frame->codingType==1});
            samples1.back().libraryMotionIdentity=frame->library || entry.interLayer;
            samples1.back().interLayer=entry.interLayer;samples1.back().spatialMotion=frame->spatialMotion?&*frame->spatialMotion:nullptr;
            samples1.back().producerReferenceDistances={frame->list0Distances,frame->list1Distances};
            motionDistances1.push_back(motionReferenceDistance(entry,currentDistance,distances));
        }
        result.list1=std::move(samples1);
        result.referenceDistances1=std::move(motionDistances1);
    }
    return result;
}

inline ReferencePictureSamples activeL0ReferenceSamples(const DecodedPictureBuffer& dpb,
        const PictureReferences& references,std::optional<std::int64_t> currentDistance,
        const std::vector<std::optional<std::int64_t>>& distances) {
    return activeReferenceSamples(dpb,references,currentDistance,distances);
}

struct PicturePredictionContext {
    std::optional<ReferencePictureSamples> samples;
    std::optional<ScaledTemporalMotionPlane> temporal;
};
// All production entry points use the same active references, consumer motion
// distances and explicit PH temporal-tool controls.
inline PicturePredictionContext makePicturePredictionContext(const DecodedPictureBuffer& dpb,
        const PictureReferences& references,const Sequence& sequence,const PicturePrefix& picture,
        std::optional<std::int64_t> currentDistance,const std::vector<std::optional<std::int64_t>>& distances) {
    PicturePredictionContext result;
    if(picture.codingType==1)return result;
    if(picture.codingType!=2 && picture.codingType!=3)throw std::runtime_error("Unsupported picture prediction type");
    if(!currentDistance)throw std::runtime_error("Picture display distance cannot be resolved");
    for(const auto& list:references.lists)for(const auto& entry:list){
        if(!entry.active)break;
        if(!entry.picture)throw std::runtime_error("Active reference cannot be resolved");
        const auto frame=dpb.findByIndex(unsigned(*entry.picture));
        if(!frame)throw std::runtime_error("Filtered reference picture unavailable");
        if(frame->y.width()!=picture.width || frame->y.height()!=picture.height) {
            if(!sequence.resampling && !(sequence.ssvc && entry.interLayer))throw std::runtime_error("Reference resampling is not enabled for this binding");
            const bool half=frame->y.width()*2==picture.width && frame->y.height()*2==picture.height;
            const bool twice=frame->y.width()==picture.width*2 && frame->y.height()==picture.height*2;
            if(!half && !twice)throw std::runtime_error("Unsupported reference resampling dimensions");
        }
    }
    auto first=[&](unsigned list){
        const auto& active=references.lists[list];
        if(active.empty() || !active.front().active || !active.front().picture)throw std::runtime_error("Active temporal reference unavailable");
        return dpb.findByIndex(unsigned(*active.front().picture));
    };
    const auto ref0=first(0);
    const auto ref1=picture.codingType==3?first(1):std::shared_ptr<DecodedReferenceFrame>{};
    result.samples=activeReferenceSamples(dpb,references,currentDistance,distances);
    result.samples->ssvcSpatialMvp=sequence.ssvc && picture.layer<sequence.layers.size() && !sequence.layers[picture.layer].independent &&
        sequence.tools.contains("mvp_ref_layer_enable_flag") && sequence.tools.at("mvp_ref_layer_enable_flag");
    result.samples->predictionLcuSize=1u<<sequence.lcuLog2;
    auto configureResampling=[&](ReferencePictureSamples& samples) {
        if(samples.y->width()!=picture.width || samples.y->height()!=picture.height)
            samples.resamplingScale=samples.y->width()>picture.width?2u:0u;
    };
    configureResampling(*result.samples);
    for(auto& samples:result.samples->list0)configureResampling(samples);
    for(auto& samples:result.samples->list1)configureResampling(samples);
    if(sequence.tools.contains("rcm_mvp_enable_flag") && sequence.tools.at("rcm_mvp_enable_flag")) {
        auto& samples=*result.samples;
        for(unsigned list=0;list<2;++list) {
            const auto& active=list?samples.list1:samples.list0;
            const auto& motionDistances=list?samples.referenceDistances1:samples.referenceDistances;
            samples.rcmMvp[list].resize(active.size());
            for(unsigned index=0;index<active.size();++index)for(unsigned candidate=0;candidate<2;++candidate) {
                const int sourceList=picture.rcm.list[candidate],sourceIndex=picture.rcm.refIdx[candidate];
                if(sourceList<0 || sourceList>1 || sourceIndex<0)throw std::runtime_error("Invalid RCM MVP reference identity");
                const auto& sources=sourceList?samples.list1:samples.list0;
                const auto& sourceDistances=sourceList?samples.referenceDistances1:samples.referenceDistances;
                if(unsigned(sourceIndex)>=sources.size())throw std::runtime_error("RCM MVP reference is not active");
                // Match the original refp.ptr + is_library_picture predicate,
                // with slot0 precedence, including default zero disabled slots.
                if(motionDistances[index] && sourceDistances[sourceIndex] &&
                   motionDistances[index]==sourceDistances[sourceIndex] &&
                   active[index].libraryMotionIdentity==sources[sourceIndex].libraryMotionIdentity) {
                    samples.rcmMvp[list][index]=MotionVector{picture.rcm.mv[candidate][0],picture.rcm.mv[candidate][1]};
                    break;
                }
            }
        }
    }
    bool tmvp=sequence.tools.contains("tmvp_enable_flag") && sequence.tools.at("tmvp_enable_flag");
    for(const auto& field:picture.syntax.fields)if(field.name=="picture_tmvp_enable_flag")tmvp=field.value!=0;
    const auto& colocated=ref1?ref1:ref0;
    if(tmvp && (colocated->y.width()!=picture.width || colocated->y.height()!=picture.height))
        throw std::runtime_error("TMVP reference geometry differs from the current picture");
    if(!tmvp)result.temporal.emplace(picture.width,picture.height);
    else if(picture.codingType==2){
        result.temporal=temporalMotionForP(*ref0,*currentDistance,
            motionReferenceDistance(references.lists[0].front(),currentDistance,distances));
    }else{
        result.temporal=temporalMotionForB(*ref0,*ref1,*currentDistance,
            motionReferenceDistance(references.lists[0].front(),currentDistance,distances),
            motionReferenceDistance(references.lists[1].front(),currentDistance,distances));
    }
    return result;
}

inline FollowingIntraLeaf retainedFirstIntraLeaf(const FirstLcuPrefix& decoded) {
    FollowingIntraLeaf leaf;
    leaf.path=decoded.firstLeafPath;leaf.tools=decoded.intraTools;leaf.blocks=decoded.intraBlocks;
    leaf.residualPrefix=decoded.firstLeafResidualPrefix;leaf.transform=decoded.firstLeafTransform;
    leaf.reconstructed=decoded.reconstructedLeaf;
    leaf.combinedChroma=decoded.firstLeafChromaPrefix;
    leaf.combinedChromaSamples=decoded.firstLeafChromaSamples;
    leaf.combinedChromaQuantized=decoded.firstLeafChromaQuantized;
    leaf.combinedChromaDequantized=decoded.firstLeafChromaDequantized;
    leaf.combinedChromaResidual=decoded.firstLeafChromaResidual;
    leaf.combinedChromaSecTrans=decoded.firstLeafChromaSecTrans;
    leaf.combinedChromaCalculations=decoded.firstLeafChromaCalculations;
    leaf.combinedChromaQps=decoded.firstLeafChromaQps;
    leaf.transforms=decoded.lumaTransforms;
    if(!leaf.transforms.empty()) {
        leaf.dtQuantized=decoded.quantizedBlocks;leaf.dtDequantized=decoded.dequantizedBlocks;
        leaf.dtCalculations=decoded.transformCalculations;
        leaf.dtResidual=decoded.residualBlocks;leaf.dtSecTrans=decoded.secTransBlocks;
    }else if(decoded.quantizedBlocks.size()==1) {
        leaf.quantized=decoded.quantizedBlocks.front();
        if(!decoded.transformCalculations.empty())leaf.calculation=decoded.transformCalculations.front();
        if(!decoded.dequantizedBlocks.empty())leaf.dequantized=decoded.dequantizedBlocks.front();
        if(!decoded.residualBlocks.empty())leaf.residual=decoded.residualBlocks.front();
        if(!decoded.secTransBlocks.empty())leaf.secTrans=decoded.secTransBlocks.front();
    }
    return leaf;
}

// Independent per-Patch entropy state and prediction availability; combine
// only actual decoded samples, leaves and controls before picture filtering.
inline FirstLcuPrefix decodePicturePatches(const std::vector<NalUnit>& nals,
        const std::vector<PatchIndexEntry>& patches,std::size_t pictureIndex,
        const Sequence& sequence,const PicturePrefix& picture,const PictureParameters* parameters,
        const ScaledTemporalMotionPlane* temporal=nullptr,const ReferencePictureSamples* reference=nullptr,bool privacyPermission=true) {
    std::vector<const PatchIndexEntry*> selected;
    for(const auto& patch:patches)if(patch.picture==pictureIndex)selected.push_back(&patch);
    if(selected.empty())throw std::runtime_error("Picture has no coded patches");
    auto privacyForPatch=[&](const PatchIndexEntry& entry)->const NalUnit*{
        const NalUnit* found=nullptr;
        for(std::size_t index=entry.nal+1;index<nals.size();++index){
            const auto& candidate=nals[index];
            if(candidate.layer!=picture.layer)continue;
            if(candidate.type==3 || isCodedPatch(candidate.type))break;
            if(candidate.type==19){if(found)throw std::runtime_error("Multiple private payloads associated with one Patch");found=&candidate;}
        }
        return found;
    };
    auto retainReferenceIdentities=[&](FirstLcuPrefix& decoded){
        if(!reference)return;
        std::vector<const SamplePlane*> identities;
        for(unsigned list=0;list<2;++list){
            const auto& active=list?reference->list1:reference->list0;
            const auto count=active.empty()?(list?0u:1u):unsigned(active.size());
            for(unsigned index=0;index<count;++index){
                const auto* plane=reference->selected(list,index).y;
                if(!plane)throw std::runtime_error("Deblocking reference identity unavailable");
                auto found=std::find(identities.begin(),identities.end(),plane);
                if(found==identities.end()){identities.push_back(plane);found=identities.end()-1;}
                decoded.filterReferenceIdentities[list].push_back(unsigned(found-identities.begin()));
            }
        }
    };
    const auto cross=sequence.tools.find("cross_patch_loop_filter_enable_flag");
    if(cross==sequence.tools.end())throw std::runtime_error("Patch loop-filter control missing");
    std::cerr << "decodePicturePatches: pictureIndex=" << pictureIndex << " selected.size()=" << selected.size() << "\n";
    if(selected.size()==1){
        auto decoded=decodeFirstLcuPrefix(nals.at(selected[0]->nal),selected[0]->header,sequence,picture,parameters,temporal,reference,privacyForPatch(*selected[0]),privacyPermission);
        decoded.crossPatchLoopFilter=cross->second!=0;
        retainReferenceIdentities(decoded);
        const unsigned ctu=1u<<sequence.lcuLog2;
        const unsigned count=((picture.width+ctu-1)/ctu)*((picture.height+ctu-1)/ctu);
        decoded.lcuPatchIndices.assign(count,std::numeric_limits<unsigned>::max());
        for(const auto address:decoded.lcuAddresses)decoded.lcuPatchIndices.at(address)=selected[0]->header.index;
        return decoded;
    }
    if(picture.codingType!=1 && picture.codingType!=2 && picture.codingType!=3)throw std::runtime_error("Only I/P/B Patch decoding is supported");
    if(picture.libraryPatchCount && *picture.libraryPatchCount!=selected.size())throw std::runtime_error("Library picture patch count mismatch");
    FirstLcuPrefix combined;
    retainReferenceIdentities(combined);
    const unsigned lcuSize=1u<<sequence.lcuLog2,columns=(picture.width+lcuSize-1)/lcuSize;
    const unsigned count=columns*((picture.height+lcuSize-1)/lcuSize);
    std::vector<bool> covered(count);
    std::vector<LcuFilterControls> filters(count);
    std::vector<SaoLcuParameters> sao(count);
    std::vector<unsigned> qps(count);
    std::vector<unsigned> patchIds(count);
    auto mergePlane=[](std::optional<SamplePlane>& destination,const std::optional<SamplePlane>& source) {
        if(!source)throw std::runtime_error("Patch has no decoded component plane");
        if(!destination)destination.emplace(source->width(),source->height(),source->bitDepth());
        for(unsigned y=0;y<source->height();++y)for(unsigned x=0;x<source->width();++x)if(const auto sample=source->sample(x,y)) {
            if(destination->sample(x,y))throw std::runtime_error("Decoded patch component samples overlap");
            destination->setSample(x,y,*sample);
        }
    };
    for(std::size_t i=0;i<selected.size();++i) {
        auto decoded=decodeFirstLcuPrefix(nals.at(selected[i]->nal),selected[i]->header,sequence,picture,parameters,temporal,reference,privacyForPatch(*selected[i]),privacyPermission);
        if(!decoded.complete || !decoded.issues.empty())return decoded;
        if(decoded.lcuAddresses.size()!=decoded.lcuFilters.size() || decoded.lcuAddresses.size()!=decoded.saoLcus.size())throw std::runtime_error("Patch LCU controls have no geometry association");
        for(std::size_t j=0;j<decoded.lcuAddresses.size();++j) {
            const unsigned address=decoded.lcuAddresses[j];
            if(address>=count || covered[address])throw std::runtime_error("Patch CTU coverage overlaps or exceeds picture");
            covered[address]=true;filters[address]=decoded.lcuFilters[j];sao[address]=decoded.saoLcus[j];
            qps[address]=decoded.lcuQps.empty()?selected[i]->header.qp:decoded.lcuQps.at(address);
            patchIds[address]=selected[i]->header.index;
        }
        if(i==0)combined=std::move(decoded);
        else {
            if(combined.decodedQp!=decoded.decodedQp)combined.decodedQp.reset();
            if(combined.privacyMap || decoded.privacyMap){
                if(!combined.privacyMap || !decoded.privacyMap)throw std::runtime_error("Patch privacy map availability differs");
                for(const auto& unit:decoded.privacyUnits)if(!unit.chromaOnly)
                    combined.privacyMap->publish(unit.geometry.x,unit.geometry.y,unit.geometry.width,unit.geometry.height,unit.privateUnit);
                combined.privacyUnits.insert(combined.privacyUnits.end(),decoded.privacyUnits.begin(),decoded.privacyUnits.end());
                combined.mosaicUnits.insert(combined.mosaicUnits.end(),std::make_move_iterator(decoded.mosaicUnits.begin()),std::make_move_iterator(decoded.mosaicUnits.end()));
                combined.mosaicCuQps.insert(combined.mosaicCuQps.end(),decoded.mosaicCuQps.begin(),decoded.mosaicCuQps.end());
            }
            if(!decoded.scuQps.empty()){
                if(combined.scuQps.size()!=decoded.scuQps.size())throw std::runtime_error("Patch CU QP grids disagree");
                for(std::size_t cell=0;cell<decoded.scuQps.size();++cell)if(decoded.scuQps[cell]>=0){
                    if(combined.scuQps[cell]>=0)throw std::runtime_error("Patch CU QP grids overlap");
                    combined.scuQps[cell]=decoded.scuQps[cell];
                }
            }
            combined.cuQps.insert(combined.cuQps.end(),decoded.cuQps.begin(),decoded.cuQps.end());
            mergePlane(combined.decodedLuma,decoded.decodedLuma);
            mergePlane(combined.decodedU,decoded.decodedU);mergePlane(combined.decodedV,decoded.decodedV);
            if(!combined.spatialMotion || !decoded.spatialMotion || !combined.codingMap || !decoded.codingMap)
                throw std::runtime_error("Patch motion/coding map capture missing");
            for(const auto& block:decoded.spatialMotion->blocks())combined.spatialMotion->publish(block);
            for(const auto& block:decoded.codingMap->blocks())combined.codingMap->publish(block.geometry,block.prediction);
            combined.interLeaves.insert(combined.interLeaves.end(),std::make_move_iterator(decoded.interLeaves.begin()),std::make_move_iterator(decoded.interLeaves.end()));
            if(decoded.firstPrediction==PredictionClass::Intra && decoded.reconstructedLeaf)
                combined.followingLeaves.push_back(retainedFirstIntraLeaf(decoded));
            combined.followingLeaves.insert(combined.followingLeaves.end(),std::make_move_iterator(decoded.followingLeaves.begin()),std::make_move_iterator(decoded.followingLeaves.end()));
            combined.chromaLeaves.insert(combined.chromaLeaves.end(),std::make_move_iterator(decoded.chromaLeaves.begin()),std::make_move_iterator(decoded.chromaLeaves.end()));
            combined.symbols.insert(combined.symbols.end(),std::make_move_iterator(decoded.symbols.begin()),std::make_move_iterator(decoded.symbols.end()));
            combined.consumedEntropyBits+=decoded.consumedEntropyBits;
        }
    }
    if(!std::all_of(covered.begin(),covered.end(),[](bool value){return value;}) ||
       !combined.decodedLuma || !combined.decodedU || !combined.decodedV ||
       !combined.decodedLuma->complete() || !combined.decodedU->complete() || !combined.decodedV->complete())
        throw std::runtime_error("Patch set does not decode a complete picture");
    combined.lcuFilters=std::move(filters);combined.saoLcus=std::move(sao);
    combined.lcuQps=std::move(qps);
    combined.lcuPatchIndices=std::move(patchIds);combined.crossPatchLoopFilter=cross->second!=0;
    combined.lcuAddresses.resize(count);for(unsigned i=0;i<count;++i)combined.lcuAddresses[i]=i;
    return combined;
}
}
