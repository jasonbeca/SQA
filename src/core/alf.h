#pragma once
#include "sample_plane.h"
#include "syntax.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace sqa {

namespace alf_detail {

inline void filterEnhancedComponent(SamplePlane& plane, const AlfFilter& filterConfig) {
    if (filterConfig.coefficients.size() < 15) return;

    const unsigned width = plane.width();
    const unsigned height = plane.height();
    const unsigned bitDepth = plane.bitDepth();
    const int maxPixel = (1 << bitDepth) - 1;

    // 1. Reconstruct 15 coefficients
    // filterConfig.coefficients[0..13]: outer symmetric coefficients
    // filterConfig.coefficients[14]: central difference
    std::array<int, 15> c{};
    int sum = 0;
    for (int i = 0; i < 14; ++i) {
        c[i] = filterConfig.coefficients[i];
        sum += (2 * c[i]);
    }
    const int shiftDelta = int(filterConfig.shift) - 6;
    const int coeffPred = (1 << (6 + shiftDelta)) - sum;
    c[14] = coeffPred + filterConfig.coefficients[14];

    const int shift = 6 + shiftDelta;
    const int offset = 1 << (shift - 1);

    // 2. Replication padding: 3 pixels in all 4 directions (clamp to border)
    const int pad = 3;
    const int padWidth = int(width) + 2 * pad;
    const int padHeight = int(height) + 2 * pad;
    std::vector<int> padded(std::size_t(padWidth) * padHeight);

    const auto src = plane.samples();
    for (int y = 0; y < int(height); ++y) {
        for (int x = 0; x < int(width); ++x) {
            padded[(y + pad) * padWidth + (x + pad)] = src[y * width + x];
        }
    }

    // Border replication padding
    // Up & Down padding
    for (int p = 0; p < pad; ++p) {
        for (int x = 0; x < int(width); ++x) {
            padded[p * padWidth + (x + pad)] = padded[pad * padWidth + (x + pad)];
            padded[(padHeight - 1 - p) * padWidth + (x + pad)] = padded[(pad + height - 1) * padWidth + (x + pad)];
        }
    }
    // Left & Right padding (including corners)
    for (int y = 0; y < padHeight; ++y) {
        for (int p = 0; p < pad; ++p) {
            padded[y * padWidth + p] = padded[y * padWidth + pad];
            padded[y * padWidth + (padWidth - 1 - p)] = padded[y * padWidth + (pad + width - 1)];
        }
    }

    // 3. 15-coefficient diamond filter convolution
    auto dst = plane.mutableSamples();
    for (int y = 0; y < int(height); ++y) {
        const int py = y + pad;
        const int* pad0 = &padded[py * padWidth + pad];
        const int* pad1 = &padded[(py + 1) * padWidth + pad];
        const int* pad2 = &padded[(py - 1) * padWidth + pad];
        const int* pad3 = &padded[(py + 2) * padWidth + pad];
        const int* pad4 = &padded[(py - 2) * padWidth + pad];
        const int* pad5 = &padded[(py + 3) * padWidth + pad];
        const int* pad6 = &padded[(py - 3) * padWidth + pad];

        for (int x = 0; x < int(width); ++x) {
            int pixel = c[0] * (pad5[x] + pad6[x]);
            pixel += c[1] * (pad3[x + 2] + pad4[x - 2]);
            pixel += c[2] * (pad3[x + 1] + pad4[x - 1]);
            pixel += c[3] * (pad3[x] + pad4[x]);
            pixel += c[4] * (pad3[x - 1] + pad4[x + 1]);
            pixel += c[5] * (pad3[x - 2] + pad4[x + 2]);

            pixel += c[6] * (pad1[x + 2] + pad2[x - 2]);
            pixel += c[7] * (pad1[x + 1] + pad2[x - 1]);
            pixel += c[8] * (pad1[x] + pad2[x]);
            pixel += c[9] * (pad1[x - 1] + pad2[x + 1]);
            pixel += c[10] * (pad1[x - 2] + pad2[x + 2]);

            pixel += c[11] * (pad0[x - 3] + pad0[x + 3]);
            pixel += c[12] * (pad0[x - 2] + pad0[x + 2]);
            pixel += c[13] * (pad0[x - 1] + pad0[x + 1]);
            pixel += c[14] * (pad0[x]);

            pixel = (pixel + offset) >> shift;
            dst[y * width + x] = static_cast<std::uint16_t>(std::clamp(pixel, 0, maxPixel));
        }
    }
}

} // namespace alf_detail

inline void applyAlf(SamplePlane& planeY, SamplePlane& planeU, SamplePlane& planeV,
                     const AlfParameters& alf) {
    // 1. Luma ALF
    if (alf.enabled[0] && !alf.luma.empty()) {
        alf_detail::filterEnhancedComponent(planeY, alf.luma[0]);
    }
    // 2. Chroma ALF (U & V)
    if (alf.enabled[1]) {
        alf_detail::filterEnhancedComponent(planeU, alf.chroma[0]);
    }
    if (alf.enabled[2]) {
        alf_detail::filterEnhancedComponent(planeV, alf.chroma[1]);
    }
}

} // namespace sqa
