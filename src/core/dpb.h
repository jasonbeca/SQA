#pragma once
#include "motion.h"
#include "affine_motion.h"
#include "sample_plane.h"
#include <memory>
#include <optional>
#include <vector>

namespace sqa {

struct DecodedReferenceFrame {
    unsigned frameIndex{0};
    unsigned doi{0};
    unsigned layer{0};
    bool library{false};
    std::optional<unsigned> libraryIndex;
    int codingType{0}; // 1 = I, 2 = P, 3 = B
    SamplePlane y;
    SamplePlane u;
    SamplePlane v;
    std::optional<ScaledTemporalMotionPlane> motion;
    // Raw spatial motion and the distances of its own reference pictures.
    // Scaling is performed afresh for each consumer picture.
    std::optional<SpatialMotionMap> spatialMotion;
    std::optional<std::int64_t> distanceIndex;
    std::vector<std::optional<std::int64_t>> list0Distances;
    std::vector<std::optional<std::int64_t>> list1Distances;

    DecodedReferenceFrame(unsigned idx, unsigned d, int type,
                          SamplePlane planeY, SamplePlane planeU, SamplePlane planeV)
        : frameIndex(idx), doi(d), codingType(type),
          y(std::move(planeY)), u(std::move(planeU)), v(std::move(planeV)) {}
};

// 5.4.6.7.8.4.2: integer reciprocal, magnitude rounding and signed clipping.
inline MotionVector scaleTemporalMotion(MotionVector mv,std::int64_t targetDistance,std::int64_t sourceDistance) {
    return scaleMotionDistance(mv,targetDistance,sourceDistance);
}

inline ScaledTemporalMotionPlane temporalMotionForP(const DecodedReferenceFrame& reference,std::int64_t currentDistance,
        std::optional<std::int64_t> referenceMotionDistance=std::nullopt) {
    ScaledTemporalMotionPlane out(reference.y.width(),reference.y.height());
    out.bindPrivacySource(reference.y.privacyMap());
    if(reference.codingType==1)return out;
    if((reference.codingType!=2 && reference.codingType!=3) || !reference.spatialMotion || !reference.distanceIndex)
        throw std::runtime_error("Reference picture temporal motion metadata unavailable");
    const auto referenceDistance=referenceMotionDistance.value_or(*reference.distanceIndex);
    // 5.4.6.7.10.3: one stored vector per 16x16 region, sampled at its
    // center (including shortened regions at the right/bottom picture edge).
    for(unsigned y=0;y<reference.y.height();y+=16)for(unsigned x=0;x<reference.y.width();x+=16){
        const auto w=std::min(16u,reference.y.width()-x),h=std::min(16u,reference.y.height()-y);
        auto motion=reference.spatialMotion->at(x+w/2,y+h/2);
        if(!motion || !motion->anyReference())continue;
        // Ordinary P-slice TMVP (skip candidate 0) requires colocated list 0
        // only, exactly as the reference decoder's get_col_mv_from_list0.
        if(motion->valid(0)) {
            const auto ref=unsigned(motion->refIndex[0]);
            if(ref>=reference.list0Distances.size() || !reference.list0Distances[ref])
                throw std::runtime_error("Colocated reference distance unavailable");
            MotionSample scaled;scaled.refIndex[0]=0;
            scaled.mv[0]=scaleTemporalMotion(motion->mv[0],currentDistance-referenceDistance,referenceDistance-*reference.list0Distances[ref]);
            for(unsigned row=y/4;row<(y+h+3)/4;++row)for(unsigned col=x/4;col<(x+w+3)/4;++col) {
                out.set(col,row,scaled);
                out.setExtended(col,row,scaled);
            }
            continue;
        }
        // SBTMVP sub-blocks use get_col_mv_from_list0_ext: a colocated L1-only
        // region still yields motion, projected into the current list 0.
        const auto ref=unsigned(motion->refIndex[1]);
        if(ref>=reference.list1Distances.size() || !reference.list1Distances[ref])
            throw std::runtime_error("Colocated reference distance unavailable");
        MotionSample scaled;scaled.refIndex[0]=0;scaled.refIndex[1]=-1;
        scaled.mv[0]=scaleTemporalMotion(motion->mv[1],currentDistance-referenceDistance,referenceDistance-*reference.list1Distances[ref]);
        for(unsigned row=y/4;row<(y+h+3)/4;++row)for(unsigned col=x/4;col<(x+w+3)/4;++col)out.setExtended(col,row,scaled);
    }
    return out;
}

inline ScaledTemporalMotionPlane temporalMotionForB(const DecodedReferenceFrame& refL0,
                                                   const DecodedReferenceFrame& refL1,
                                                   std::int64_t currentDistance,
                                                   std::optional<std::int64_t> ref0MotionDistance=std::nullopt,
                                                   std::optional<std::int64_t> ref1MotionDistance=std::nullopt) {
    ScaledTemporalMotionPlane out(refL1.y.width(), refL1.y.height());
    out.bindPrivacySource(refL1.y.privacyMap());
    const auto distance0=ref0MotionDistance?ref0MotionDistance:refL0.distanceIndex;
    const auto distance1=ref1MotionDistance?ref1MotionDistance:refL1.distanceIndex;
    if(!distance0 || !distance1)
        throw std::runtime_error("Reference picture distance metadata unavailable for B-picture TMVP");
    if(refL1.codingType == 1 || !refL1.spatialMotion)
        return out; // Intra colocated picture has no temporal motion
    for(unsigned y=0; y<refL1.y.height(); y+=16) {
        for(unsigned x=0; x<refL1.y.width(); x+=16) {
            const auto w=std::min(16u, refL1.y.width()-x);
            const auto h=std::min(16u, refL1.y.height()-y);
            auto motion=refL1.spatialMotion->at(x+w/2, y+h/2);
            if(!motion || !motion->anyReference()) continue;
            const unsigned sourceList=motion->valid(0)?0:1;
            const auto& sourceDistances=sourceList?refL1.list1Distances:refL1.list0Distances;
            const auto refIdx0 = unsigned(motion->refIndex[sourceList]);
            if(refIdx0 >= sourceDistances.size() || !sourceDistances[refIdx0])
                throw std::runtime_error("Colocated reference distance unavailable");
            const std::int64_t ptr_col = *distance1;
            const std::int64_t ptr_col_ref = *sourceDistances[refIdx0];
            const std::int64_t sourceDist = ptr_col - ptr_col_ref;
            if(sourceDist == 0) continue;
            MotionSample scaled;
            scaled.refIndex[0] = 0;
            scaled.refIndex[1] = 0;
            scaled.mv[0] = scaleTemporalMotion(motion->mv[sourceList], currentDistance - *distance0, sourceDist);
            scaled.mv[1] = scaleTemporalMotion(motion->mv[sourceList], currentDistance - *distance1, sourceDist);
            // ETMVP drive_scaled_tmporal_motion preserves each colocated list
            // independently; ordinary get_col_mv_ext projects its first valid
            // list to BOTH current lists. They are distinct source semantics.
            MotionSample etmvp;
            for(unsigned list=0;list<2;++list)if(motion->valid(list)) {
                const auto& distances=list?refL1.list1Distances:refL1.list0Distances;
                const auto index=unsigned(motion->refIndex[list]);
                if(index>=distances.size() || !distances[index])throw std::runtime_error("ETMVP colocated list distance unavailable");
                const auto source=*distance1-*distances[index];
                if(!source)throw std::runtime_error("ETMVP colocated reference has zero distance");
                etmvp.refIndex[list]=0;
                etmvp.mv[list]=scaleTemporalMotion(motion->mv[list],currentDistance-*(list?distance1:distance0),source);
            }
            for(unsigned row=y/4; row<(y+h+3)/4; ++row) {
                for(unsigned col=x/4; col<(x+w+3)/4; ++col) {
                    // Ordinary skip/UMVE get_col_mv requires colocated L0.
                    // AWP/SBTMVP get_col_mv_ext may instead use colocated L1.
                    if(motion->valid(0))out.set(col,row,scaled);
                    out.setExtended(col,row,scaled);
                    out.setEtmvp(col,row,etmvp);
                }
            }
        }
    }
    return out;
}

class DecodedPictureBuffer {
    std::vector<std::shared_ptr<DecodedReferenceFrame>> frames_;
    std::size_t maxCapacity_{16};

public:
    explicit DecodedPictureBuffer(std::size_t maxCapacity = 16) : maxCapacity_(maxCapacity) {
        if(!maxCapacity)throw std::invalid_argument("Reference cache capacity must be positive");
    }

    // Configured analysis cache capacity, not a normative DPB limit.
    std::size_t cacheCapacity() const { return maxCapacity_; }

    void insert(std::shared_ptr<DecodedReferenceFrame> frame) {
        if(!frame)throw std::invalid_argument("Cannot insert null reference frame");
        if (frames_.size() >= maxCapacity_) {
            frames_.erase(frames_.begin());
        }
        frames_.push_back(std::move(frame));
    }

    std::shared_ptr<DecodedReferenceFrame> findByDoi(unsigned doi,unsigned layer=0) const {
        for (auto it = frames_.rbegin(); it != frames_.rend(); ++it) {
            if (!(*it)->library && (*it)->doi == doi && (*it)->layer==layer) return *it;
        }
        return nullptr;
    }

    std::shared_ptr<DecodedReferenceFrame> findByIndex(unsigned frameIndex) const {
        for (auto it = frames_.rbegin(); it != frames_.rend(); ++it) {
            if ((*it)->frameIndex == frameIndex) return *it;
        }
        return nullptr;
    }

    const std::vector<std::shared_ptr<DecodedReferenceFrame>>& frames() const {
        return frames_;
    }

    void clear() {
        frames_.clear();
    }
};

} // namespace sqa
