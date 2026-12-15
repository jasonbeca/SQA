#pragma once
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
namespace sqa {
struct ReferenceYuvFormat {
    int width{},height{},bitDepth{};
    bool operator==(const ReferenceYuvFormat&) const = default;
    std::optional<std::int64_t> bytes() const {
        if(width<=0 || height<=0 || (width&1) || (height&1) || bitDepth<8 || bitDepth>16)return std::nullopt;
        const auto samples=std::int64_t(width)*height;
        if(samples>std::numeric_limits<std::int64_t>::max()/3)return std::nullopt;
        return (samples+samples/2)*(bitDepth>8?2:1);
    }
};
inline std::optional<std::int64_t> referenceYuvByteOffset(int streamIndex,int pictureOffset,
    const std::map<int,ReferenceYuvFormat>& formats,bool uniformFallback) {
    const auto selected=formats.find(streamIndex);
    if(selected==formats.end() || !selected->second.bytes())return std::nullopt;
    const auto target=std::int64_t(streamIndex)+pictureOffset;
    if(target<0)return std::nullopt;
    bool uniform=uniformFallback;
    for(const auto& [index,format]:formats)if(format!=selected->second)uniform=false;
    if(uniform) {
        const auto size=*selected->second.bytes();
        if(target>std::numeric_limits<std::int64_t>::max()/size)return std::nullopt;
        return target*size;
    }
    std::int64_t offset=0;
    for(std::int64_t i=0;i<target;++i) {
        const auto original=i-pictureOffset;
        if(original<std::numeric_limits<int>::min() || original>std::numeric_limits<int>::max())return std::nullopt;
        const auto found=formats.find(int(original));
        const auto size=found!=formats.end()?found->second.bytes():uniform?selected->second.bytes():std::nullopt;
        if(!size || offset>std::numeric_limits<std::int64_t>::max()-*size)return std::nullopt;
        offset+=*size;
    }
    return offset;
}
}
