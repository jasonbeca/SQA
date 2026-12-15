#pragma once
#include "sample_plane.h"
#include "syntax.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace sqa {

namespace esao_detail {

inline constexpr int tabEsaoChromaClassBit[96][3] = {
    {  2,  1, 9}, {  4,  1, 8}, {  6,  3, 9}, {  8,  1, 7}, { 10,  5, 9}, { 12,  3, 8}, { 14,  7, 9}, { 16,  1, 6}, { 18,  9, 9}, { 20,  5, 8}, 
    { 22, 11, 9}, { 24,  3, 7}, { 26, 13, 9}, { 28,  7, 8}, { 30, 15, 9}, { 32,  1, 5}, { 34, 17, 9}, { 36,  9, 8}, { 38, 19, 9}, { 40,  5, 7},
    { 42, 21, 9}, { 44, 11, 8}, { 46, 23, 9}, { 48,  3, 6}, { 50, 25, 9}, { 52, 13, 8}, { 54, 27, 9}, { 56,  7, 7}, { 58, 29, 9}, { 60, 15, 8}, 
    { 62, 31, 9}, { 64,  1, 4}, { 66, 33, 9}, { 68, 17, 8}, { 70, 35, 9}, { 72,  9, 7}, { 74, 37, 9}, { 76, 19, 8}, { 78, 39, 9}, { 80,  5, 6},
    { 82, 41, 9}, { 84, 21, 8}, { 86, 43, 9}, { 88, 11, 7}, { 90, 45, 9}, { 92, 23, 8}, { 94, 47, 9}, { 96,  3, 5}, { 98, 49, 9}, {100, 25, 8}, 
    {102, 51, 9}, {104, 13, 7}, {106, 53, 9}, {108, 27, 8}, {110, 55, 9}, {112,  7, 6}, {114, 57, 9}, {116, 29, 8}, {118, 59, 9}, {120, 15, 7},
    {122, 61, 9}, {124, 31, 8}, {128,  1, 3}, {132, 33, 8}, {136, 17, 7}, {140, 35, 8}, {144,  9, 6}, {148, 37, 8}, {152, 19, 7}, {156, 39, 8}, 
    {160,  5, 5}, {164, 41, 8}, {168, 21, 7}, {172, 43, 8}, {176, 11, 6}, {180, 45, 8}, {184, 23, 7}, {188, 47, 8}, {192,  3, 4}, {196, 49, 8},
    {200, 25, 7}, {204, 51, 8}, {208, 13, 6}, {212, 53, 8}, {216, 27, 7}, {220, 55, 8}, {224,  7, 5}, {228, 57, 8}, {232, 29, 7}, {236, 59, 8}, 
    {240, 15, 6}, {244, 61, 8}, {248, 31, 7}, {256,  1, 2}, {264, 33, 7}, {272, 17, 6}
};

inline void filterLumaBlock(std::span<std::uint16_t> dst, const std::vector<std::uint16_t>& src,
                            unsigned stride, unsigned width, unsigned height, unsigned bitDepth,
                            int boValue, int lumaType, const std::vector<int>& offsets) {
    const int maxPixel = (1 << bitDepth) - 1;
    // Boundary of picture: start_x, end_x, start_y, end_y
    // For entire picture, edges adjacent to picture frame are skipped or clamped.
    for (unsigned y = 1; y + 1 < height; ++y) {
        for (unsigned x = 1; x + 1 < width; ++x) {
            const auto curr = src[y * stride + x];
            if (lumaType == 0) {
                int diff1 = (src[(y - 1) * stride + (x - 1)] > curr) ? 1 : (src[(y - 1) * stride + (x - 1)] < curr ? -1 : 0);
                int diff2 = (src[(y - 1) * stride + x] > curr) ? 1 : (src[(y - 1) * stride + x] < curr ? -1 : 0);
                int diff3 = (src[(y - 1) * stride + (x + 1)] > curr) ? 1 : (src[(y - 1) * stride + (x + 1)] < curr ? -1 : 0);
                int diff4 = (src[y * stride + (x - 1)] > curr) ? 1 : (src[y * stride + (x - 1)] < curr ? -1 : 0);
                int diff5 = (src[y * stride + (x + 1)] > curr) ? 1 : (src[y * stride + (x + 1)] < curr ? -1 : 0);
                int diff6 = (src[(y + 1) * stride + (x - 1)] > curr) ? 1 : (src[(y + 1) * stride + (x - 1)] < curr ? -1 : 0);
                int diff7 = (src[(y + 1) * stride + x] > curr) ? 1 : (src[(y + 1) * stride + x] < curr ? -1 : 0);
                int diff8 = (src[(y + 1) * stride + (x + 1)] > curr) ? 1 : (src[(y + 1) * stride + (x + 1)] < curr ? -1 : 0);

                int diffCount = diff1 + diff2 + diff3 + diff4 + diff5 + diff6 + diff7 + diff8 + 8;
                int bandType = (int(curr) * boValue) >> bitDepth;
                int trueIndex = bandType * 17 + diffCount;
                if (trueIndex >= 0 && unsigned(trueIndex) < offsets.size()) {
                    dst[y * stride + x] = static_cast<std::uint16_t>(std::clamp(int(curr) + offsets[trueIndex], 0, maxPixel));
                }
            } else {
                int diff1 = (src[(y - 1) * stride + (x - 1)] > curr) ? 1 : 0;
                int diff2 = (src[(y - 1) * stride + x] > curr) ? 1 : 0;
                int diff3 = (src[(y - 1) * stride + (x + 1)] > curr) ? 1 : 0;
                int diff4 = (src[y * stride + (x - 1)] > curr) ? 1 : 0;
                int diff5 = (src[y * stride + (x + 1)] > curr) ? 1 : 0;
                int diff6 = (src[(y + 1) * stride + (x - 1)] > curr) ? 1 : 0;
                int diff7 = (src[(y + 1) * stride + x] > curr) ? 1 : 0;
                int diff8 = (src[(y + 1) * stride + (x + 1)] > curr) ? 1 : 0;

                int diffCount = diff1 + diff2 + diff3 + diff4 + diff5 + diff6 + diff7 + diff8;
                int bandType = (int(curr) * boValue) >> bitDepth;
                int trueIndex = bandType * 9 + diffCount;
                if (trueIndex >= 0 && unsigned(trueIndex) < offsets.size()) {
                    dst[y * stride + x] = static_cast<std::uint16_t>(std::clamp(int(curr) + offsets[trueIndex], 0, maxPixel));
                }
            }
        }
    }
}

inline void filterChromaBlock(std::span<std::uint16_t> dst, const std::vector<std::uint16_t>& src,
                              unsigned stride, unsigned width, unsigned height, unsigned bitDepth,
                              int boValue, int shiftValue, const std::vector<int>& offsets) {
    const int maxPixel = (1 << bitDepth) - 1;
    int shiftBo = shiftValue;
    if (bitDepth == 8) shiftBo -= 2;

    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            const auto curr = src[y * stride + x];
            int z = (int(curr) * boValue) >> shiftBo;
            if (z >= 0 && unsigned(z) < offsets.size()) {
                dst[y * stride + x] = static_cast<std::uint16_t>(std::clamp(int(curr) + offsets[z], 0, maxPixel));
            }
        }
    }
}

} // namespace esao_detail

inline void applyEsao(SamplePlane& planeY, SamplePlane& planeU, SamplePlane& planeV,
                      const std::array<EsaoComponent, 3>& esaoComponents) {
    // 1. Luma ESAO
    if (esaoComponents[0].enabled && !esaoComponents[0].sets.empty()) {
        const auto& set = esaoComponents[0].sets[0];
        const int shiftIndex = int(set.adaptive);
        const auto width = planeY.width();
        const auto height = planeY.height();
        const auto bitDepth = planeY.bitDepth();

        // Copy source for uncorrupted neighbor reads
        std::vector<std::uint16_t> src(planeY.samples().begin(), planeY.samples().end());
        auto dst = planeY.mutableSamples();

        esao_detail::filterLumaBlock(dst, src, width, width, height, bitDepth,
                                     shiftIndex, int(set.lumaType), set.coefficients);
    }

    // 2. Chroma ESAO (U & V)
    auto filterChromaComponent = [](SamplePlane& plane, const EsaoComponent& comp) {
        if (!comp.enabled || comp.sets.empty()) return;
        const auto& set = comp.sets[0];
        const int labelIndex = int(set.adaptive);
        if (labelIndex >= 96) return;

        const int boValue = esao_detail::tabEsaoChromaClassBit[labelIndex][1];
        const int shiftValue = esao_detail::tabEsaoChromaClassBit[labelIndex][2];
        const auto width = plane.width();
        const auto height = plane.height();
        const auto bitDepth = plane.bitDepth();

        std::vector<std::uint16_t> src(plane.samples().begin(), plane.samples().end());
        auto dst = plane.mutableSamples();

        // The syntax reader already expands sparse band-mode offsets.
        const auto& fullOffsets = set.coefficients;

        esao_detail::filterChromaBlock(dst, src, width, width, height, bitDepth,
                                       boValue, shiftValue, fullOffsets);
    };

    filterChromaComponent(planeU, esaoComponents[1]);
    filterChromaComponent(planeV, esaoComponents[2]);
}

} // namespace sqa
