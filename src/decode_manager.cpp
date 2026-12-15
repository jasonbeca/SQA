#include "decode_manager.h"
#include <algorithm>

namespace sqa {

DecodeManager::DecodeManager(QObject* parent)
    : QObject(parent)
{
}

void DecodeManager::reset(std::size_t pictureCount, std::size_t dpbCapacity) {
    m_decodedPictures.clear();
    m_decodedPictures.resize(pictureCount);
    for(auto& view : m_decodedPictures) {
        view.state = "Not decoded";
    }
    m_decodedPictureCount = 0;
    m_dpb = std::make_shared<DecodedPictureBuffer>(dpbCapacity > 0 ? dpbCapacity : (pictureCount + 1));
    m_frameCache.clear();
}

void DecodeManager::setInitialState(std::vector<DecodedPictureView> views,
                                    std::shared_ptr<DecodedPictureBuffer> dpb,
                                    std::size_t count) {
    m_decodedPictures = std::move(views);
    m_dpb = std::move(dpb);
    m_decodedPictureCount = count;
    m_frameCache.clear();
    for(std::size_t i = 0; i < m_decodedPictureCount && i < m_decodedPictures.size(); ++i) {
        if(!m_decodedPictures[i].reconstruction.isNull()) {
            m_frameCache.trackFrame(i, m_decodedPictures[i], FrameDataTier::Tier1_ActiveInteractive);
        }
    }
}

bool DecodeManager::decodeSinglePicture(
    std::size_t index,
    const DecodeContext& ctx,
    DecodedPictureBuffer& dpb,
    DecodedPictureView& view)
{
    if(index >= ctx.pictures.size()) return false;
    const auto& picture = ctx.pictures[index];

    try {
        const auto patch = std::find_if(ctx.patches.begin(), ctx.patches.end(), [&](const auto& p){
            return p.picture == index && p.header.index == 0;
        });
        if(patch == ctx.patches.end()) throw std::runtime_error("Picture has no decodable patch0");
        if(!picture.sequenceNal || !ctx.sequences.contains(*picture.sequenceNal) || !picture.parametersReady || !picture.parametersNal)
            throw std::runtime_error("Missing sequence or picture parameters");

        const auto& sequence = ctx.sequences.at(*picture.sequenceNal);
        const auto& params = ctx.parameters.at(*picture.parametersNal);
        if(index>=ctx.references.size() || index>=ctx.distances.size())throw std::runtime_error("Picture prediction context missing");
        auto predictionContext=makePicturePredictionContext(dpb,ctx.references[index],sequence,picture.prefix,ctx.distances[index],ctx.distances);
        const auto& referenceSamples=predictionContext.samples;
        const auto& temporal=predictionContext.temporal;
        const auto decoded = decodePicturePatches(ctx.nals, ctx.patches, index, sequence, picture.prefix, &params,
                                                  temporal ? &*temporal : nullptr,
                                                  referenceSamples ? &*referenceSamples : nullptr);
        const bool srccEnabled = sequence.tools.contains("srcc_enable_flag") && sequence.tools.at("srcc_enable_flag") != 0;
        view = makePictureView(decoded, picture.prefix.bitDepth, effectiveCuQpIsUniform(sequence, params), srccEnabled);
        if(referenceSamples)for(unsigned list=0;list<2;++list){
            for(const auto& entry : ctx.references[index].lists[list]) {
                if(entry.active && entry.picture) {
                    view.predictionReferences[list].push_back(dpb.findByIndex(unsigned(*entry.picture)));
                }
            }
        }
        view.ctuSize = 1u << sequence.lcuLog2;
        if(!decoded.issues.empty()) view.error = QString::fromStdString(decoded.issues.back());
        if(view.reconstruction.isNull()) view.state = "Decode unavailable";

        if(decoded.decodedLuma && decoded.decodedU && decoded.decodedV) {
            try {
                auto filtered = std::make_shared<FilteredPicture>(filterDecodedPicture(decoded, picture.prefix, params, sequence));
                auto stored = std::make_shared<DecodedReferenceFrame>(unsigned(index), picture.prefix.doi, picture.prefix.codingType,
                                                                      filtered->filtered[0], filtered->filtered[1], filtered->filtered[2]);
                stored->distanceIndex = ctx.distances[index];
                stored->spatialMotion = decoded.spatialMotion;
                stored->layer = picture.prefix.layer;
                stored->library = sequence.libraryStream;
                if(stored->library) stored->libraryIndex = picture.prefix.libraryPictureIndex;
                for(const auto& ref : ctx.references[index].lists[0]) {
                    stored->list0Distances.push_back(motionReferenceDistance(ref, ctx.distances[index], ctx.distances));
                }
                for(const auto& ref : ctx.references[index].lists[1]) {
                    stored->list1Distances.push_back(motionReferenceDistance(ref, ctx.distances[index], ctx.distances));
                }
                dpb.insert(std::move(stored));
                view.yuv = yuvImage(filtered->filtered[0], filtered->filtered[1], filtered->filtered[2]);
                view.edges = filtered->edges;
                view.filterStages = std::move(filtered);
            } catch(const std::exception& e) {
                view.filterError = QString::fromUtf8(e.what());
                view.state = "Filtering unavailable";
                view.complete = false;
                view.yuv = QImage();
            }
        }
        return true;
    } catch(const std::exception& e) {
        view.state = "Decode unavailable";
        view.error = QString::fromUtf8(e.what());
        return false;
    }
}

void DecodeManager::decodeInitialPictures(
    std::size_t count,
    const DecodeContext& ctx,
    std::vector<DecodedPictureView>& views,
    std::shared_ptr<DecodedPictureBuffer>& dpb)
{
    if(!dpb) {
        dpb = std::make_shared<DecodedPictureBuffer>(ctx.pictures.size() + 1);
    }
    const std::size_t limit = std::min(count, ctx.pictures.size());
    for(std::size_t index = 0; index < limit; ++index) {
        decodeSinglePicture(index, ctx, *dpb, views[index]);
    }
}

void DecodeManager::decodePictureUpTo(std::size_t targetIndex, const DecodeContext& ctx, int currentActiveIndex) {
    if(!m_dpb || targetIndex >= ctx.pictures.size()) return;
    if(targetIndex < m_decodedPictureCount && !m_decodedPictures[targetIndex].reconstruction.isNull()) return;

    for(std::size_t index = m_decodedPictureCount; index <= targetIndex && index < ctx.pictures.size(); ++index) {
        auto& view = m_decodedPictures[index];
        decodeSinglePicture(index, ctx, *m_dpb, view);

        m_decodedPictureCount = index + 1;
        m_frameCache.trackFrame(index, view, FrameDataTier::Tier1_ActiveInteractive);

        while(m_frameCache.isOverBudget()) {
            std::vector<std::size_t> protectedFrames;
            if(currentActiveIndex >= 0) protectedFrames.push_back(std::size_t(currentActiveIndex));
            if(m_dpb) {
                for(const auto& refFrame : m_dpb->frames()) {
                    if(refFrame) protectedFrames.push_back(std::size_t(refFrame->frameIndex));
                }
            }
            auto candidate = m_frameCache.selectEvictionCandidate(protectedFrames);
            if(!candidate) break;
            if(*candidate < m_decodedPictures.size()) {
                m_frameCache.demoteToTier3(*candidate, m_decodedPictures[*candidate]);
            }
        }

        emit pictureDecoded(index, view);
    }
}

} // namespace sqa
