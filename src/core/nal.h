#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace sqa {
struct NalUnit {
    std::size_t prefixOffset{}, offset{}, size{};
    unsigned forbidden{}, encryption{}, authentication{}, authenticationData{}, layer{}, temporal{}, type{};
    bool completeHeader{};
    std::vector<std::uint8_t> payload;
    std::vector<std::size_t> payloadFileOffsets;
    std::vector<std::string> issues;
};
inline const char* nalName(unsigned type) {
    constexpr const char* names[]={"Forbidden","NRAP patch","RAPI patch","Picture header","IDR patch","Extension","SEI","Sequence parameters","Picture parameters","Security parameters","Authentication data","End of stream","Library patch","Audio","RL patch","Access unit delimiter","End of sequence","Display library patch","Library boundary patch","Privacy patch"};
    return type<20 ? names[type] : "Reserved";
}
inline const char* nalShortName(unsigned type) {
    constexpr const char* names[]={"FORBIDDEN","NRAP","RAPI","PH","IDR","EXT","SEI","SPS","PPS","SEC","AUTH","EOS","LBR","AUDIO","RL","AUD","EOSQ","DLP","LBP","PRIV"};
    return type<20 ? names[type] : "RES";
}
// SVAC draft 5.2.1.1 table 11: zero_byte + 00 00 01.
// 5.2.1.2 table 12: a two-byte header (NOT the HEVC header layout).
inline std::vector<NalUnit> scanNals(std::span<const std::uint8_t> bytes) {
    std::vector<std::size_t> starts;
    for(std::size_t i=0;i+3<bytes.size();++i)
        if(bytes[i]==0 && bytes[i+1]==0 && bytes[i+2]==0 && bytes[i+3]==1) {starts.push_back(i);i+=3;}
    std::vector<NalUnit> units;
    for(std::size_t n=0;n<starts.size();++n) {
        NalUnit u;u.prefixOffset=starts[n];u.offset=starts[n]+4;
        auto end=n+1<starts.size()?starts[n+1]:bytes.size();
        // trailing_zero_8bits are outside the NAL (5.2.2.2).
        while(end>u.offset && bytes[end-1]==0)--end;
        u.size=end-u.offset;
        if(u.size<2) {u.issues.push_back("Truncated NAL header");units.push_back(std::move(u));continue;}
        const auto a=bytes[u.offset],b=bytes[u.offset+1];
        u.completeHeader=true;u.forbidden=a>>7;u.encryption=(a>>5)&3;u.authentication=(a>>3)&3;
        u.authenticationData=(a>>2)&1;u.layer=a&3;u.temporal=b>>5;u.type=b&31;
        if(u.forbidden)u.issues.push_back("forbidden_zero_bit is set: legacy SVAC version indication; current draft decoding unavailable");
        if(u.type==0 || u.type>=20)u.issues.push_back("Forbidden or reserved NAL type");
        if(u.encryption)u.issues.push_back("Encrypted payload: decoding unavailable");
        if(n==0) for(std::size_t p=0;p<u.prefixOffset;++p) if(bytes[p]!=0) {u.issues.push_back("Nonzero bytes before first start code");break;}
        for(auto p=u.offset+2;p<end;) {
            if(p+2<end && bytes[p]==0 && bytes[p+1]==0 && bytes[p+2]==3) {
                u.payload.insert(u.payload.end(),{0,0});u.payloadFileOffsets.push_back(p);u.payloadFileOffsets.push_back(p+1);
                if(p+3>=end || bytes[p+3]>3)u.issues.push_back("Invalid emulation prevention sequence");
                p+=3;
            } else {
                if(p+2<end && bytes[p]==0 && bytes[p+1]==0 && bytes[p+2]<3)
                    u.issues.push_back("Unescaped start-code-like payload bytes");
                u.payload.push_back(bytes[p]);u.payloadFileOffsets.push_back(p++);
            }
        }
        units.push_back(std::move(u));
    }
    return units;
}
}
