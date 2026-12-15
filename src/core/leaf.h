#pragma once
#include "partition.h"
namespace sqa {
struct ChromaIntraPrefix {unsigned lumaMode{},modeIndex{},mode{};bool codedU{},codedV{},secondary{};};
template<class Adaptive, class Bypass = std::nullptr_t>
ChromaIntraPrefix readChromaIntraMode(unsigned lumaMode,bool crossComponent,Adaptive adaptive,Bypass bypass=nullptr,bool enhanceTscpm=false,bool sawp=false) {
    if(lumaMode>65)throw std::invalid_argument("Invalid chroma-associated luma mode");
    ChromaIntraPrefix out;out.lumaMode=lumaMode;
    const unsigned maximum=crossComponent?5:4;
    while(out.modeIndex<maximum && !adaptive(79+(out.modeIndex==0?0:crossComponent && out.modeIndex==1?2:1),"intra_chroma_pred_mode_index"))++out.modeIndex;
    if(crossComponent && out.modeIndex==1) {
        if(enhanceTscpm) {
            const bool eipm=adaptive(83,"chroma_eipm_index");
            if(eipm) {
                out.mode=5; // IPD_TSCPM_C
            } else {
                bool lt=false, l=false;
                if constexpr(!std::is_same_v<Bypass, std::nullptr_t>) {
                    lt=bypass("chroma_tscpm_lt");
                    if(!lt) l=bypass("chroma_tscpm_l");
                }
                out.mode=lt?6:(l?7:8);
            }
        } else {
            out.mode=5;
        }
        return out;
    }
    const auto index=out.modeIndex-(crossComponent && out.modeIndex!=0?1:0);
    unsigned redundant=0;
    if(lumaMode==0)redundant=1;else if(lumaMode==2)redundant=4;else if(lumaMode==12)redundant=3;else if(lumaMode==24)redundant=2;
    if(sawp)redundant=0;
    if(redundant && out.modeIndex==maximum)throw std::runtime_error("Redundant chroma mode index");
    out.mode=index+(index && redundant && index>=redundant?1:0);
    return out;
}
template<class Adaptive,class BeforeSecondary=std::nullptr_t>
void readChromaResidualFlags(ChromaIntraPrefix& out,bool secondaryAllowed,Adaptive adaptive,BeforeSecondary beforeSecondary=nullptr) {
    out.codedU=adaptive(151,"ctp_u");out.codedV=adaptive(152,"ctp_v");
    if constexpr(!std::is_same_v<BeforeSecondary,std::nullptr_t>)beforeSecondary();
    // Deferred chroma resets IPF/IIP; EnhancedStEnableFlag is derived as 1.
    if(secondaryAllowed && (out.codedU || out.codedV))out.secondary=adaptive(459,"chroma_st_flag");
}
template<class Adaptive, class Bypass = std::nullptr_t>
ChromaIntraPrefix readChromaIntraPrefix(unsigned lumaMode,bool crossComponent,Adaptive adaptive,Bypass bypass=nullptr,bool enhanceTscpm=false) {
    auto out=readChromaIntraMode(lumaMode,crossComponent,adaptive,bypass,enhanceTscpm);
    if(lumaMode!=33 || out.mode!=0)
        readChromaResidualFlags(out,true,adaptive);
    return out;
}
enum class PredictionClass {Intra,Inter,Skip,Direct};
inline const char* predictionName(PredictionClass type){constexpr const char* names[]={"Intra","Inter","Skip","Direct"};return names[unsigned(type)];}
struct PredictionNeighbors {bool leftSkip{},topSkip{},leftIntra{},topIntra{},leftRcm{},topRcm{};};
struct BgcParameters {bool present{},enabled{};unsigned index{};};
// BGC belongs to explicit Inter, after both reference/MVD paths. Skip/Direct
// never consume these models. Keep flag/index independent of other tools.
template<class Bin>
BgcParameters readBgcParameters(bool sequenceEnabled,unsigned pictureType,const CodingNode& node,bool bidirectional,Bin bin) {
    BgcParameters out;
    out.present=sequenceEnabled && pictureType==3 && bidirectional && node.width*node.height>=256;
    if(out.present){out.enabled=bin(680,"bgc_flag");if(out.enabled)out.index=unsigned(bin(681,"bgc_index"));}
    return out;
}
struct DtPartition {bool split{},horizontal{},quarter{},asymmetric{};};
struct IntraPredictionBlock {unsigned x{},y{},width{},height{},modeIndex{};bool extended{};std::optional<unsigned> resolvedMode;};
inline std::array<unsigned,2> spatialIntraPredictors(unsigned left,unsigned top) {
    if(left>65 || top>65)throw std::invalid_argument("Invalid neighboring intra mode");
    if(left!=top)return {std::min(left,top),std::max(left,top)};
    return {0,left?left:2};
}
inline unsigned resolveLumaMode(unsigned index,bool extended,std::array<unsigned,2> predictors) {
    if(index>33 || predictors[0]>=predictors[1] || predictors[1]>65 || (index<2 && extended))throw std::invalid_argument("Invalid intra mode index or predictors");
    if(index<2)return predictors[index];
    // Enumerate the modes other than the two predictors (section5.4.6.6.3.2).
    unsigned remaining=index-2+(extended?32:0);
    for(unsigned mode=0;mode<66;++mode) {
        if(mode==predictors[0] || mode==predictors[1])continue;
        if(remaining--==0)return mode;
    }
    throw std::logic_error("Intra mode mapping exhausted");
}
struct FimcState {
    std::array<std::uint64_t,4> frequencies{};
    std::array<unsigned,2> modes{12,24};
    static unsigned slot(unsigned mode) {
        switch(mode){case 0:return 0;case 2:return 1;case 12:return 2;case 24:return 3;default:return 4;}
    }
    std::array<unsigned,2> predictors()const{return {std::min(modes[0],modes[1]),std::max(modes[0],modes[1])};}
    void update(unsigned mode) {
        const auto i=slot(mode);if(i>=frequencies.size())return;
        const auto count=++frequencies[i];const auto first=modes[0];
        const auto s0=slot(first), s1=slot(modes[1]);
        if(s0<frequencies.size() && count>=frequencies[s0]) {modes[0]=mode;if(first!=mode)modes[1]=first;}
        else if(s1<frequencies.size() && count>=frequencies[s1])modes[1]=mode;
    }
};
// Only the first leaf at picture origin has no preceding external neighbors.
// Sibling traversal must instead query the persistent spatial mode map.
inline void resolveOriginIntraBlocks(std::vector<IntraPredictionBlock>& blocks,FimcState* fimc) {
    if(blocks.empty())return;
    if(blocks.front().x || blocks.front().y)throw std::invalid_argument("Origin leaf required");
    for(std::size_t i=0;i<blocks.size();++i) {
        auto neighbor=[&](int x,int y) {
            if(x<0 || y<0)return 0u;
            for(std::size_t j=0;j<i;++j) {
                const auto& b=blocks[j];
                if(unsigned(x)>=b.x && unsigned(x)-b.x<b.width && unsigned(y)>=b.y && unsigned(y)-b.y<b.height)return b.resolvedMode.value();
            }
            return 0u;
        };
        auto& b=blocks[i];
        const auto predictors=fimc?fimc->predictors():spatialIntraPredictors(neighbor(int(b.x)-1,int(b.y)),neighbor(int(b.x),int(b.y)-1));
        b.resolvedMode=resolveLumaMode(b.modeIndex,b.extended,predictors);
        if(fimc)fimc->update(*b.resolvedMode);
    }
}
inline std::vector<IntraPredictionBlock> intraPredictionBlocks(const CodingNode& node,const DtPartition& dt) {
    if(!node.width || !node.height)throw std::invalid_argument("Empty intra block");
    if(!dt.split)return {{node.x,node.y,node.width,node.height,0,false}};
    const auto length=dt.horizontal?node.height:node.width;
    if(length%4 || length<4)throw std::invalid_argument("DT dimension must divide into quarters");
    const unsigned count=dt.quarter?4:2,quarter=length/4;
    std::vector<IntraPredictionBlock> blocks;unsigned offset=0;
    for(unsigned i=0;i<count;++i) {
        const auto size=dt.quarter?quarter:(i==0?(dt.asymmetric?3*quarter:quarter):(dt.asymmetric?quarter:3*quarter));
        blocks.push_back({node.x+(dt.horizontal?0:offset),node.y+(dt.horizontal?offset:0),dt.horizontal?node.width:size,dt.horizontal?size:node.height,0,false});offset+=size;
    }
    return blocks;
}
template<class Bin>
unsigned readLumaModeIndex(Bin bin) {
    if(bin(72,"intra_luma_pred_mode_index"))return unsigned(bin(78,"intra_luma_pred_mode_index"));
    unsigned suffix=0;for(unsigned i=1;i<=5;++i)suffix=(suffix<<1)|unsigned(bin(72+i,"intra_luma_pred_mode_index"));
    return suffix+2;
}
struct LumaTransformBlock {unsigned x{},y{},width{},height{};bool coded{};};
struct UnsplitIntraResidualPrefix {bool ipf{},iip{},coded{},enhancedTs{};};
// Ordinary non-PCM luma-only unsplit intra, after mode indices. Combined
// components must first decode chroma syntax and use a different route.
template<class Bin>
UnsplitIntraResidualPrefix readUnsplitLumaResidualPrefix(const Sequence& sequence,const CodingNode& node,unsigned mode,bool pictureTs,Bin bin) {
    if(mode>65 || mode==33 || !node.width || !node.height)throw std::invalid_argument("Non-PCM intra leaf required");
    auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
    UnsplitIntraResidualPrefix out;
    if(enabled("intra_pf_enable_flag"))out.ipf=bin(94,"intra_pf_flag");
    if(enabled("iip_enable_flag") && !out.ipf && node.width*node.height>=64 && node.width<=64 && node.height<=64)out.iip=bin(93,"iip_flag");
    out.coded=bin(150,"ctp_y[0]");
    if(out.coded && pictureTs && node.width<64 && node.height<64)out.enhancedTs=bin(456,"enhanced_ts_flag");
    return out;
}
// Ordinary DT intra always has four equal transform blocks, including
// asymmetric partitions with only two prediction blocks (section5.4.6.5).
template<class Bin>
std::vector<LumaTransformBlock> readDtLumaCtp(const CodingNode& node,const DtPartition& dt,Bin bin) {
    if(!dt.split)throw std::invalid_argument("DT split required for DT residual prefix");
    auto equal=dt;equal.quarter=true;equal.asymmetric=false;
    const auto geometry=intraPredictionBlocks(node,equal);
    std::vector<LumaTransformBlock> blocks;
    for(unsigned i=0;i<geometry.size();++i) {
        const auto& b=geometry[i];
        blocks.push_back({b.x,b.y,b.width,b.height,bool(bin(150,"ctp_y["+std::to_string(i)+"]"))});
    }
    return blocks;
}
template<class Bin>
std::vector<IntraPredictionBlock> readIntraPredictionIndices(const CodingNode& node,const DtPartition& dt,Bin bin) {
    auto blocks=intraPredictionBlocks(node,dt);
    for(auto& block:blocks) {
        block.modeIndex=readLumaModeIndex(bin);
        // EipmEnableFlag is derived as1 in the supplied sequence syntax.
        if(block.modeIndex>1)block.extended=bin(82,"luma_eipm_index");
    }
    return blocks;
}
template<class Bin>
DtPartition readDtPartition(const CodingNode& node,unsigned maximum,Bin bin) {
    DtPartition p;const auto w=node.width,h=node.height;
    if(!w || !h)throw std::invalid_argument("Invalid DT dimensions");
    const bool horizontal=h>=16 && h<=maximum && w/h<4 && w<=maximum;
    const bool vertical=w>=16 && w<=maximum && h/w<4 && h<=maximum;
    if(!horizontal && !vertical)return p;
    p.split=bin(450,"dt_split_flag");if(!p.split)return p;
    p.horizontal=horizontal && vertical?bin(451,"dt_split_dir"):horizontal;
    p.quarter=bin(p.horizontal?452:454,p.horizontal?"dt_split_hqt_flag":"dt_split_vqt_flag");
    if(!p.quarter)p.asymmetric=bin(p.horizontal?453:455,p.horizontal?"dt_split_hadt_flag":"dt_split_vadt_flag");
    return p;
}
struct IntraToolPrefix {bool sawp{},dtReached{};DtPartition dt;};
template<class Bin>
IntraToolPrefix readIntraToolPrefix(const Sequence& sequence,const CodingNode& node,Bin bin) {
    auto enabled=[&](const char* key){const auto it=sequence.tools.find(key);return it!=sequence.tools.end() && it->second;};
    // Until per-picture IBC/ISC routing is implemented, stop explicitly rather
    // than skipping their preceding syntax based on guessed PPS values.
    if(enabled("ibc_enable_flag") || enabled("isc_enable_flag"))throw std::runtime_error("Intra IBC/ISC routing pending");
    IntraToolPrefix p;
    if(enabled("sawp_enable_flag") && node.width>=8 && node.height>=8 && node.width<=32 && node.height<=32)p.sawp=bin(444,"sawp_flag");
    if(p.sawp)return p; // SAWP index/mode syntax precedes the next stage.
    if(enabled("dt_enable_flag")) {
        if(!sequence.maxDtSize)throw std::runtime_error("Missing derived DT size");
        p.dt=readDtPartition(node,sequence.maxDtSize,bin);
    }
    p.dtReached=true;return p;
}
struct SkipToolPrefix {bool advanced{},etmvp{},awp{},umve{},affine{},affineUmve{},rcm{};unsigned rcmIdx{};};
// Table79/80: ETMVP candidates 0..4 use contexts79..82, one per bin.
template<class Bin>
unsigned readEtmvpCandidate(Bin bin) {
    unsigned candidate=0;
    while(candidate<4 && !bin(436+candidate,"cu_etmvp_cand_index"))++candidate;
    return candidate;
}
// Skip branch up to affine_umve_flag, before inter-PC and candidate syntax.
template<class Bin>
SkipToolPrefix readSkipToolPrefix(const Sequence& sequence,const PicturePrefix& picture,const CodingNode& node,Bin bin,const PredictionNeighbors& neighbors={}) {
    auto enabled=[&](const char* name){const auto it=sequence.tools.find(name);return it!=sequence.tools.end() && it->second;};
    SkipToolPrefix p;
    if(enabled("rcm_enable_flag") && (picture.rcm.en[0] || picture.rcm.en[1])) {
        const unsigned ctx = 7 + unsigned(neighbors.leftRcm) + unsigned(neighbors.topRcm);
        p.rcm = bin(ctx, "rcm_flag");
        if(p.rcm) {
            if(picture.rcm.en[0] && picture.rcm.en[1]) {
                // Opposite-list B RCM uses both slots; the index is inferred,
                // so consuming an index bin would desynchronise the CU.
                p.rcmIdx = picture.codingType==3 && picture.rcm.list[0]!=picture.rcm.list[1]
                    ?0u:(bin(10, "rcm_idx")?1u:0u);
            } else if(picture.rcm.en[0]) {
                p.rcmIdx = 0;
            } else {
                p.rcmIdx = 1;
            }
            return p;
        }
    }
    bool tmvp=enabled("tmvp_enable_flag");for(const auto& field:picture.syntax.fields)if(field.name=="picture_tmvp_enable_flag")tmvp=field.value!=0;
    const bool awp=enabled("awp_enable_flag") && node.width>=8 && node.height>=8 && node.width<=64 && node.height<=64;
    const bool etmvp=enabled("etmvp_mvap_enable_flag") && tmvp && node.width>=8 && node.height>=8;
    const bool umve=enabled("umve_enable_flag");
    if(umve || awp || etmvp)p.advanced=bin(60,"advanced_pred_flag");
    if(p.advanced && etmvp)p.etmvp=(umve || awp)?bin(435,"etmvp_flag"):true;
    if(p.advanced && !p.etmvp) {
        p.awp=awp?(umve?bin(440,"awp_flag"):true):false;
        p.umve=!p.awp && umve;
    }
    if(enabled("affine_enable_flag") && !p.advanced && node.width>=16 && node.height>=16)p.affine=bin(430,"affine_flag");
    if(p.affine)p.affineUmve=bin(65,"affine_umve_flag");
    return p;
}
// Table35: only the initial classification prefix, before advanced skip/direct
// tools or intra/inter prediction syntax. Neighbor flags must already account
// for availability. Constraint:0 unrestricted,1 intra-only,2 inter-only.
template<class Bin>
PredictionClass readPredictionClass(const CodingNode& node,unsigned pictureType,unsigned constraint,const PredictionNeighbors& neighbors,Bin bin) {
    if(pictureType<1 || pictureType>3 || constraint>2 || !node.width || !node.height)throw std::invalid_argument("Invalid prediction prefix context");
    if(pictureType==1 || constraint==1)return PredictionClass::Intra;
    const auto area=node.width*node.height;
    const auto skipContext=0+(area<64?3:unsigned(neighbors.leftSkip)+unsigned(neighbors.topSkip));
    if(bin(skipContext,"skip_flag"))return PredictionClass::Skip;
    if(bin(50+unsigned(area<64 || node.width>64 || node.height>64),"direct_flag"))return PredictionClass::Direct;
    if(constraint==2)return PredictionClass::Inter;
    unsigned increment;
    if(node.width>64 || node.height>64)increment=5;
    else {
        increment=unsigned(neighbors.leftIntra)+unsigned(neighbors.topIntra);
        if(!increment)increment=area>256?0:area>64?3:4;
    }
    return bin(86+increment,"intra_cu_flag")?PredictionClass::Intra:PredictionClass::Inter;
}
}
