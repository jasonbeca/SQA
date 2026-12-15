#pragma once
#include <array>
#include <utility>
#include <stdexcept>
namespace sqa {
struct DbrDirectionParameters {
    bool enabled{},zeroStrengthEnabled{};
    std::array<unsigned,2> offsets{},zeroStrengthOffsets{};
    unsigned threshold{};
};
inline void validateDbrDirection(const DbrDirectionParameters& p) {
    if(!p.enabled && !p.zeroStrengthEnabled)return;
    if(p.threshold<1 || p.threshold>2)throw std::runtime_error("DBR threshold outside 1..2");
    for(const auto& [enabled,offsets]:{std::pair{p.enabled,p.offsets},std::pair{p.zeroStrengthEnabled,p.zeroStrengthOffsets}})
        if(enabled)for(const auto offset:offsets)if(offset<1 || offset>4)throw std::runtime_error("DBR offset outside 1..4");
}
}
