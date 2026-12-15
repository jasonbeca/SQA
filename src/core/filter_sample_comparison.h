#pragma once
#include "sample_plane.h"
#include <limits>

namespace sqa {
struct FilterSampleComparison {
    std::vector<std::optional<unsigned>> before, after;
    std::vector<bool> changed;
};
// Coordinates belong to this component, including chroma. Missing samples
// remain missing; a difference requires both stages to contain a sample.
inline FilterSampleComparison compareFilterSamples(const SamplePlane* before,
        const SamplePlane* after, int x, int y, unsigned width, unsigned height) {
    if(width>16384 || height>16384 ||
       std::int64_t(x)+width>std::numeric_limits<int>::max() ||
       std::int64_t(y)+height>std::numeric_limits<int>::max())
        throw std::invalid_argument("Invalid filter comparison region");
    FilterSampleComparison result;
    const auto count=std::size_t(width)*height;
    result.before.reserve(count);result.after.reserve(count);result.changed.reserve(count);
    for(unsigned row=0;row<height;++row)for(unsigned col=0;col<width;++col){
        const auto a=before?before->sample(x+int(col),y+int(row)):std::nullopt;
        const auto b=after?after->sample(x+int(col),y+int(row)):std::nullopt;
        result.before.push_back(a);result.after.push_back(b);
        result.changed.push_back(a && b && *a!=*b);
    }
    return result;
}
}
