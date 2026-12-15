#pragma once

#include <QObject>
#include <QImage>
#include <QString>
#include <vector>
#include <map>
#include <memory>
#include <optional>
#include <cstdint>
#include <functional>

#include "decoded_picture_view.h"
#include "core/frame_cache_manager.h"
#include "core/dpb.h"
#include "core/nal.h"
#include "core/syntax.h"
#include "core/patch.h"
#include "core/picture_decode.h"
#include "core/filter_pipeline.h"

namespace sqa {

struct DecodeContext {
    const std::vector<NalUnit>& nals;
    const std::vector<PatchIndexEntry>& patches;
    const std::map<std::size_t, Sequence>& sequences;
    const std::vector<PictureIndexEntry>& pictures;
    const std::map<std::size_t, PictureParameters>& parameters;
    const std::vector<PictureReferences>& references;
    const std::vector<std::optional<std::int64_t>>& distances;
};

class DecodeManager : public QObject {
    Q_OBJECT
public:
    explicit DecodeManager(QObject* parent = nullptr);
    ~DecodeManager() override = default;

    void reset(std::size_t pictureCount, std::size_t dpbCapacity = 0);
    void setInitialState(std::vector<DecodedPictureView> views, std::shared_ptr<DecodedPictureBuffer> dpb, std::size_t count);

    void decodePictureUpTo(std::size_t targetIndex, const DecodeContext& ctx, int currentActiveIndex = -1);

    std::size_t decodedCount() const { return m_decodedPictureCount; }
    const std::size_t* decodedCountPtr() const { return &m_decodedPictureCount; }
    void setDecodedCount(std::size_t count) { m_decodedPictureCount = count; }

    const std::vector<DecodedPictureView>& decodedPictures() const { return m_decodedPictures; }
    std::vector<DecodedPictureView>& decodedPictures() { return m_decodedPictures; }

    std::shared_ptr<DecodedPictureBuffer> dpb() const { return m_dpb; }
    const std::shared_ptr<DecodedPictureBuffer>* dpbPtr() const { return &m_dpb; }
    void setDpb(std::shared_ptr<DecodedPictureBuffer> dpb) { m_dpb = std::move(dpb); }

    FrameCacheManager& frameCache() { return m_frameCache; }
    const FrameCacheManager& frameCache() const { return m_frameCache; }

    // Static helper for background thread loading initial frames
    static void decodeInitialPictures(
        std::size_t count,
        const DecodeContext& ctx,
        std::vector<DecodedPictureView>& views,
        std::shared_ptr<DecodedPictureBuffer>& dpb
    );

    // Decode a single picture given the current DPB and context
    static bool decodeSinglePicture(
        std::size_t index,
        const DecodeContext& ctx,
        DecodedPictureBuffer& dpb,
        DecodedPictureView& view
    );

signals:
    void pictureDecoded(std::size_t index, const DecodedPictureView& view);

private:
    std::vector<DecodedPictureView> m_decodedPictures;
    std::size_t m_decodedPictureCount{0};
    std::shared_ptr<DecodedPictureBuffer> m_dpb;
    FrameCacheManager m_frameCache{1536ULL * 1024 * 1024};
};

} // namespace sqa
