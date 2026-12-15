#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include <list>
#include <unordered_map>
#include <algorithm>
#include "../decoded_picture_view.h"

namespace sqa {

enum class FrameDataTier {
    Tier1_ActiveInteractive, // 当前选中帧：全量样点矩阵、残差、TU/CU 树与细节快照
    Tier2_DpbReference,      // DPB 活动参考帧：保留滤波后最终重建样点与 4x4 MV 运动场，释放中间矩阵与语法树
    Tier3_MetaSummary,       // 非活跃已解码帧：释放像素平面，保留 POC、类型、直方图元数据与缩略图
    Tier4_Evicted            // 已驱逐帧：仅保留文件字节偏移与 NAL 索引
};

class FrameCacheManager {
public:
    static constexpr std::size_t DEFAULT_BUDGET_BYTES = 1536ULL * 1024 * 1024; // 1.5 GB

    explicit FrameCacheManager(std::size_t budgetBytes = DEFAULT_BUDGET_BYTES)
        : m_budgetBytes(budgetBytes) {}

    void setMemoryBudget(std::size_t bytes) {
        m_budgetBytes = bytes;
    }

    std::size_t memoryBudget() const {
        return m_budgetBytes;
    }

    std::size_t currentMemoryUsage() const {
        return m_totalMemoryUsage;
    }

    // 估算单个 DecodedPictureView 占用的真实内存字节数
    static std::size_t estimatePictureViewBytes(const DecodedPictureView& view) {
        std::size_t bytes = sizeof(DecodedPictureView);
        if (!view.reconstruction.isNull()) bytes += static_cast<std::size_t>(view.reconstruction.sizeInBytes());
        if (!view.prediction.isNull()) bytes += static_cast<std::size_t>(view.prediction.sizeInBytes());
        if (!view.yuv.isNull()) bytes += static_cast<std::size_t>(view.yuv.sizeInBytes());
        bytes += view.blocks.capacity() * sizeof(DecodedBlockView);
        bytes += view.transforms.capacity() * sizeof(TransformBlockView);
        bytes += view.motionVectors.capacity() * sizeof(MotionVectorView);
        bytes += view.interLeaves.capacity() * sizeof(sqa::DecodedInterLeaf);
        bytes += view.chromaLeaves.capacity() * sizeof(sqa::DecodedChromaLeaf);
        if (view.filterStages) {
            bytes += sizeof(sqa::FilteredPicture);
            for (int c = 0; c < 3; ++c) {
                bytes += static_cast<std::size_t>(view.filterStages->filtered[c].width()) *
                         view.filterStages->filtered[c].height() * sizeof(std::uint16_t);
            }
        }
        return bytes;
    }

    // 记录某帧被加载或解码，更新内存占用与 LRU 顺序
    void trackFrame(std::size_t frameIndex, const DecodedPictureView& view, FrameDataTier initialTier = FrameDataTier::Tier1_ActiveInteractive) {
        const std::size_t size = estimatePictureViewBytes(view);
        auto it = m_frameTiers.find(frameIndex);
        if (it != m_frameTiers.end()) {
            m_totalMemoryUsage = (m_totalMemoryUsage >= m_frameSizes[frameIndex]) ? (m_totalMemoryUsage - m_frameSizes[frameIndex]) : 0;
            it->second = initialTier;
            m_frameSizes[frameIndex] = size;
            m_totalMemoryUsage += size;
            touch(frameIndex);
            return;
        }

        m_lruOrder.push_front(frameIndex);
        m_lruIterators[frameIndex] = m_lruOrder.begin();
        m_frameTiers[frameIndex] = initialTier;
        m_frameSizes[frameIndex] = size;
        m_totalMemoryUsage += size;
    }

    // 访问某帧，刷新其在 LRU 队列中的时间戳
    void touch(std::size_t frameIndex) {
        auto it = m_lruIterators.find(frameIndex);
        if (it != m_lruIterators.end()) {
            m_lruOrder.erase(it->second);
            m_lruOrder.push_front(frameIndex);
            m_lruIterators[frameIndex] = m_lruOrder.begin();
        }
    }

    // 判断当前是否超出内存预算
    bool isOverBudget() const {
        return m_totalMemoryUsage > m_budgetBytes;
    }

    FrameDataTier tier(std::size_t frameIndex) const {
        auto it = m_frameTiers.find(frameIndex);
        return it != m_frameTiers.end() ? it->second : FrameDataTier::Tier4_Evicted;
    }

    // 挑选最合适的淘汰候选帧（从 LRU 尾部开始找，避开受保护帧如当前显示帧或活动参考帧）
    std::optional<std::size_t> selectEvictionCandidate(const std::vector<std::size_t>& protectedFrames) const {
        for (auto rit = m_lruOrder.rbegin(); rit != m_lruOrder.rend(); ++rit) {
            const std::size_t idx = *rit;
            if (std::find(protectedFrames.begin(), protectedFrames.end(), idx) != protectedFrames.end()) {
                continue;
            }
            auto tierIt = m_frameTiers.find(idx);
            if (tierIt != m_frameTiers.end() && tierIt->second != FrameDataTier::Tier4_Evicted) {
                return idx;
            }
        }
        return std::nullopt;
    }

    // 将某帧从 Tier1 降级驱逐至 Tier3（释放重型 UI 像素与中间划分树，保留错误状态、缩略图等）
    void demoteToTier3(std::size_t frameIndex, DecodedPictureView& view) {
        auto tierIt = m_frameTiers.find(frameIndex);
        if (tierIt == m_frameTiers.end()) return;

        const std::size_t beforeBytes = m_frameSizes[frameIndex];
        view.reconstruction = QImage();
        view.prediction = QImage();
        view.blocks.clear();
        view.blocks.squeeze();
        view.transforms.clear();
        view.transforms.squeeze();
        view.motionVectors.clear();
        view.motionVectors.squeeze();
        view.interLeaves.clear();
        view.interLeaves.shrink_to_fit();
        view.chromaLeaves.clear();
        view.chromaLeaves.shrink_to_fit();
        view.samples = {};

        const std::size_t afterBytes = estimatePictureViewBytes(view);
        tierIt->second = FrameDataTier::Tier3_MetaSummary;
        m_frameSizes[frameIndex] = afterBytes;
        if (m_totalMemoryUsage >= beforeBytes) {
            m_totalMemoryUsage = m_totalMemoryUsage - beforeBytes + afterBytes;
        } else {
            m_totalMemoryUsage = afterBytes;
        }
    }

    // 完全驱逐某帧至 Tier4
    void evictToTier4(std::size_t frameIndex, DecodedPictureView& view) {
        demoteToTier3(frameIndex, view);
        view.yuv = QImage();
        view.filterStages.reset();

        auto tierIt = m_frameTiers.find(frameIndex);
        if (tierIt != m_frameTiers.end()) {
            tierIt->second = FrameDataTier::Tier4_Evicted;
            const std::size_t beforeBytes = m_frameSizes[frameIndex];
            const std::size_t afterBytes = sizeof(DecodedPictureView);
            m_frameSizes[frameIndex] = afterBytes;
            if (m_totalMemoryUsage >= beforeBytes) {
                m_totalMemoryUsage = m_totalMemoryUsage - beforeBytes + afterBytes;
            } else {
                m_totalMemoryUsage = afterBytes;
            }
        }
    }

    void clear() {
        m_lruOrder.clear();
        m_lruIterators.clear();
        m_frameTiers.clear();
        m_frameSizes.clear();
        m_totalMemoryUsage = 0;
    }

private:
    std::size_t m_budgetBytes;
    std::size_t m_totalMemoryUsage{0};
    std::list<std::size_t> m_lruOrder;
    std::unordered_map<std::size_t, std::list<std::size_t>::iterator> m_lruIterators;
    std::unordered_map<std::size_t, FrameDataTier> m_frameTiers;
    std::unordered_map<std::size_t, std::size_t> m_frameSizes;
};

} // namespace sqa
