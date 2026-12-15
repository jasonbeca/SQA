#pragma once
#include "bit_reader.h"
#include "nal.h"
#include "deblocking_refinement.h"
#include "weight_quant.h"
#include <map>
#include <array>
#include <optional>

namespace sqa {
enum class SyntaxCode { FixedWidth, UnsignedExpGolomb, SignedExpGolomb };
struct SyntaxField {
    std::string name;
    std::int64_t value{};
    std::size_t payloadBit{}, bitCount{};
    // Byte addresses may be discontinuous across an emulation-prevention byte.
    std::vector<std::size_t> fileBytes;
    SyntaxCode code=SyntaxCode::FixedWidth;
};
struct SyntaxReport {
    std::vector<SyntaxField> fields;
    std::vector<std::string> issues;
    bool complete{};
    std::size_t consumedBits{};
};
class SyntaxReader {
    const NalUnit& nal_;
    SyntaxReport& report_;
    BitReader bits_;
    void record(const std::string& name,std::int64_t value,std::size_t start,SyntaxCode code) {
        SyntaxField f{name,value,start,bits_.position()-start,{}};
        f.code=code;
        for(auto b=start/8;b<(bits_.position()+7)/8;++b) {
            if(b>=nal_.payloadFileOffsets.size())throw std::out_of_range("Missing original-byte provenance");
            f.fileBytes.push_back(nal_.payloadFileOffsets[b]);
        }
        report_.fields.push_back(std::move(f));report_.consumedBits=bits_.position();
    }
public:
    SyntaxReader(const NalUnit& nal,SyntaxReport& report):nal_(nal),report_(report),bits_(nal.payload){}
    std::uint32_t u(const std::string& name,unsigned width) {
        const auto start=bits_.position();const auto v=bits_.read(width);record(name,v,start,SyntaxCode::FixedWidth);return v;
    }
    std::uint32_t ue(const std::string& name,std::uint32_t limit=UINT32_MAX) {
        const auto start=bits_.position();const auto v=bits_.ue();record(name,v,start,SyntaxCode::UnsignedExpGolomb);
        if(v>limit)throw std::runtime_error(name+" exceeds allowed/resource limit");
        return v;
    }
    void finish() {
        if(u("rbsp_stop_one_bit",1)!=1)throw std::runtime_error("Invalid rbsp_stop_one_bit");
        while(bits_.position()%8)if(u("rbsp_alignment_zero_bit",1)!=0)throw std::runtime_error("Nonzero RBSP alignment bit");
        if(bits_.remaining())throw std::runtime_error("Unexpected data after RBSP trailing bits");
        report_.complete=true;
    }
    std::int32_t se(const std::string& name) {
        const auto start=bits_.position();const auto value=bits_.se();record(name,value,start,SyntaxCode::SignedExpGolomb);return value;
    }
    std::size_t remaining() const { return bits_.remaining(); }
    std::size_t position() const { return bits_.position(); }
    std::uint32_t peek(unsigned width) const { return bits_.peek(width); }
    bool moreRbspData() const {
        if (bits_.remaining() == 0) return false;
        if (bits_.remaining() >= 8 && bits_.peek(8) == 0x80) return false;
        return true;
    }
};
struct ReferenceEntry { bool library{};std::int64_t deltaDoi{};unsigned libraryIndex{}; };
using ReferenceList=std::vector<ReferenceEntry>;
struct SequenceLayer {
    unsigned displayWidth{},displayHeight{},width{},height{},rprWidth{},rprHeight{};
    bool rpl1IndexExists{},sameRpl{};
    std::array<std::vector<ReferenceList>,2> referenceSets;
    std::array<unsigned,2> defaultActive{};
    bool independent{true};
    std::optional<unsigned> referenceLayer;
};
struct Sequence {
    unsigned maxDtSize{};
    unsigned minCuSize{},maxPartRatio{},maxSplitTimes{},minQtSize{},maxBtSize{},maxEqtSize{};
    SyntaxReport syntax;
    unsigned profile{},level{},chromaFormat{},samplePrecision{},bitDepth{},frameRateCode{},lcuLog2{};
    bool libraryEnabled{},libraryStream{},resampling{},ssvc{};
    unsigned privacyMode{},lowDelay{1},maxDpb{},outputReorderDelay{};
    std::vector<SequenceLayer> layers;
    std::array<std::vector<unsigned>,2> weightMatrices;
    std::map<std::string,unsigned> tools;
};
inline ReferenceList readReferenceList(SyntaxReader& r,const Sequence& s,const std::string& prefix) {
    const bool libraryReferences=s.libraryEnabled && !s.libraryStream ? r.u(prefix+"reference_to_library_enable_flag",1)!=0 : false;
    const auto count=r.ue(prefix+"num_of_ref_pic",15);
    if(count>=s.maxDpb)throw std::runtime_error("Reference count must be smaller than max_dpb_size");
    ReferenceList list;
    for(unsigned i=0;i<count;++i) {
        const auto key=prefix+"ref["+std::to_string(i)+"].";ReferenceEntry ref;
        if(libraryReferences)ref.library=r.u(key+"library_index_flag",1)!=0;
        if(ref.library)ref.libraryIndex=r.ue(key+"referenced_library_picture_index",511);
        else {ref.deltaDoi=r.ue(key+"abs_delta_doi",255);if(ref.deltaDoi && r.u(key+"sign_delta_doi",1))ref.deltaDoi=-ref.deltaDoi;}
        list.push_back(ref);
    }
    return list;
}
// Independently implemented from supplied SVAC draft tables 13–15 (PDF 48–54).
inline Sequence parseSequence(const NalUnit& nal) {
    Sequence s;
    if(!nal.completeHeader || nal.type!=7 || nal.encryption || nal.forbidden || !nal.issues.empty()) {
        s.syntax.issues.push_back("Sequence parsing requires a valid, unencrypted current-version SPS NAL");return s;
    }
    try {
        SyntaxReader r(nal,s.syntax);
        auto flag=[&](const std::string& name){const auto v=r.u(name,1);s.tools[name]=v;return v;};
        auto indexed=[](const std::string& name,unsigned i){return name+"["+std::to_string(i)+"]";};
        s.profile=r.u("profile_id",8);s.level=r.u("level_id",8);
        if(s.profile!=0x30 && s.profile!=0x40 && s.profile!=0x42)throw std::runtime_error("Unrecognized SVAC profile");
        flag("temporal_nesting_flag");s.libraryEnabled=flag("library_picture_enable_flag");s.libraryStream=flag("library_stream_flag");
        if(s.libraryEnabled){flag("duplicate_sequence_header_flag");r.u("library_picture_mode_index",2);}
        flag("rapi_nalu_type_enable_flag");unsigned layerCount=1;
        if(s.profile==0x40 || s.profile==0x42) {
            layerCount=r.u("num_of_layers_minus1",2)+1;s.ssvc=flag("ssvc_enable_flag");
            if(flag("privacy_enable_flag"))s.privacyMode=r.u("privacy_mode_index",2);
            if(!s.ssvc)s.resampling=flag("reference_picture_resampling_enable_flag");
            if(flag("rcm_enable_flag")){flag("rcm_mvp_enable_flag");flag("rcm_mv_precision_type");}
        }
        s.layers.resize(layerCount);
        if(layerCount>1 && !flag("sps_all_independent_layers_flag")) {
            if(s.ssvc && s.privacyMode!=1)flag("mvp_ref_layer_enable_flag");
            for(unsigned i=1;i<layerCount;++i){
                s.layers[i].independent=flag(indexed("sps_independent_layer_flag",i));
                if(!s.layers[i].independent){
                    const unsigned reference=r.u(indexed("ref_layer_id",i),2);
                    if(reference>=i)throw std::runtime_error("Reference layer must precede dependent layer");
                    s.layers[i].referenceLayer=reference;
                }
            }
        }
        for(unsigned i=0;i<layerCount;++i) {
            auto& l=s.layers[i];l.displayWidth=r.u(indexed("sps_horizontal_size",i),14);l.displayHeight=r.u(indexed("sps_vertical_size",i),14);
            l.width=r.u(indexed("sps_pic_width_in_luma",i),14);l.height=r.u(indexed("sps_pic_height_in_luma",i),14);
            if(!l.width || !l.height || !l.displayWidth || !l.displayHeight)throw std::runtime_error("Zero sequence dimensions");
            if(s.resampling){l.rprWidth=r.u(indexed("sps_rpr_pic_width_in_luma",i),14);l.rprHeight=r.u(indexed("sps_rpr_pic_height_in_luma",i),14);}
        }
        s.chromaFormat=r.u("chroma_format",2);const auto precision=r.u("sample_precision",3);
        if(precision!=1 && precision!=2)throw std::runtime_error("Reserved sample_precision");
        s.samplePrecision=precision==1?8:10;
        s.bitDepth=8;
        if(s.profile==0x42){const auto p=r.u("encoding_precision",3);if(p!=1 && p!=2)throw std::runtime_error("Reserved encoding_precision");s.bitDepth=p==1?8:10;}
        if(s.bitDepth<s.samplePrecision)throw std::runtime_error("Encoding precision smaller than sample precision");
        r.u("aspect_ratio",4);s.frameRateCode=r.u("frame_rate_code",4);r.u("bit_rate_lower",18);r.u("bit_rate_upper",12);
        if(s.profile!=0x30)s.lowDelay=flag("low_delay");
        flag("temporal_id_enable_flag");r.u("bbv_buffer_size",18);s.maxDpb=r.u("max_dpb_size_minus1",4)+1;
        for(unsigned i=0;i<layerCount;++i) {
            auto& l=s.layers[i];l.rpl1IndexExists=flag(indexed("rpl1_index_exist_flag",i));l.sameRpl=flag(indexed("rpl1_same_as_rpl0_flag",i));
            for(unsigned list=0;list<(l.sameRpl?1u:2u);++list) {
                const auto prefix="layer["+std::to_string(i)+"].list["+std::to_string(list)+"].";
                const auto count=r.ue(prefix+"num_ref_pic_list_set",64);
                for(unsigned j=0;j<count;++j)l.referenceSets[list].push_back(readReferenceList(r,s,prefix+"set["+std::to_string(j)+"]."));
            }
            if(l.sameRpl)l.referenceSets[1]=l.referenceSets[0];
            for(unsigned j=0;j<2;++j)l.defaultActive[j]=r.ue("num_ref_default_active_minus1["+std::to_string(i)+"]["+std::to_string(j)+"]",14)+1;
        }
        s.lcuLog2=r.u("log2_lcu_size_minus2",3)+2;
        if(s.lcuLog2<5 || s.lcuLog2>7)throw std::runtime_error("Invalid LCU size");
        const auto minCu=r.u("log2_min_cu_size_minus2",2);if(minCu>2)throw std::runtime_error("Reserved minimum CU size");s.minCuSize=1u<<(minCu+2);
        s.maxPartRatio=1u<<(r.u("log2_max_part_ratio_minus2",2)+2);s.maxSplitTimes=r.u("max_split_times_minus6",3)+6;
        const auto minQt=r.u("log2_min_qt_size_minus2",3),maxBt=r.u("log2_max_bt_size_minus2",3);
        if(minQt>5 || maxBt>5)throw std::runtime_error("Reserved QT/BT size");
        s.minQtSize=1u<<(minQt+2);s.maxBtSize=1u<<(maxBt+2);s.maxEqtSize=1u<<(r.u("log2_max_eqt_size_minus3",2)+3);
        if(flag("weight_quant_enable_flag")) {
          if(flag("load_seq_weight_quant_data_flag"))
            for(unsigned matrix=0;matrix<2;++matrix) {
                const unsigned size=matrix==0?4u:8u;
                for(unsigned i=0;i<size*size;++i)
                    s.weightMatrices[matrix].push_back(r.ue("weight_quant_coeff"+std::to_string(size)+"["+std::to_string(i)+"]",255));
            }
          else s.weightMatrices=defaultWeightQuantMatrices();
        }
        for(const auto* key:{"st_enable_flag","sao_enable_flag","alf_enable_flag","affine_enable_flag","smvd_enable_flag","ipcm_enable_flag","amvr_enable_flag"})flag(key);
        s.tools["est_enable_flag"]=s.tools["st_enable_flag"];s.tools["st_chroma_enable_flag"]=s.tools["st_enable_flag"];
        s.tools["num_of_hmvp_cand"]=r.u("num_of_hmvp_cand",4);flag("umve_enable_flag");
        if(s.tools["num_of_hmvp_cand"] && s.tools["amvr_enable_flag"])flag("emvr_enable_flag");
        flag("intra_pf_enable_flag");s.tools["chroma_ipf_enable_flag"]=s.tools["intra_pf_enable_flag"];flag("tscpm_enable_flag");s.tools["enhance_tscpm_enable_flag"]=s.tools["tscpm_enable_flag"];if(flag("dt_enable_flag")){const auto size=r.u("log2_max_dt_size_minus4",2);if(size>2)throw std::runtime_error("Reserved DT size");s.maxDtSize=1u<<(size+4);}
        for(const auto* key:{"pbt_enable_flag","pmc_enable_flag","iip_enable_flag","sawp_enable_flag","mipf_enable_flag"})flag(key);
        if(s.tools["affine_enable_flag"])flag("asr_enable_flag");
        flag("awp_enable_flag");
        if(flag("tmvp_enable_flag")){flag("sbtmvp_enable_flag");flag("etmvp_mvap_enable_flag");}
        for(const auto* key:{"dmvr_enable_flag","bio_enable_flag","bgc_enable_flag","inter_pf_enable_flag","inter_pc_enable_flag","obmc_enable_flag","sbt_enable_flag"})flag(key);
        if(flag("ist_enable_flag"))flag("ts_enable_flag");
        for(const auto* key:{"cu_dqp_enable_flag","srcc_enable_flag","maec_enable_flag","dbr_enable_flag","esao_enable_flag","ccsao_enable_flag"})flag(key);
        if(s.tools["alf_enable_flag"])flag("ealf_enable_flag");
        if(s.profile!=0x30) {
            flag("ibc_enable_flag");flag("isc_enable_flag");
            if(s.tools["ibc_enable_flag"] || s.tools["isc_enable_flag"])r.u("num_of_intra_hmvp_cand",4);
            flag("fimc_enable_flag");s.tools["nn_tools_set_hook"]=r.u("nn_tools_set_hook",8);
            if(s.tools["nn_tools_set_hook"]&1)r.ue("num_of_nn_filter_minus1");
        }
        if(!s.lowDelay)s.outputReorderDelay=r.u("output_reorder_delay",5);
        flag("cross_patch_loop_filter_enable_flag");flag("ref_colocated_patch_flag");
        for(unsigned i=0;i<layerCount;++i)if(flag(indexed("stable_patch_flag",i)) && flag(indexed("uniform_patch_flag",i))) {
            r.ue(indexed("patch_width_minus1",i));r.ue(indexed("patch_height_minus1",i));
        }
        r.u("reserved_bits",2);r.finish();
    }catch(const std::exception& e){s.syntax.issues.push_back(e.what());}
    return s;
}
struct PictureParameters {
    SyntaxReport syntax;
    bool fixedQp{},cuDeltaQp{},deblockingDisabled{},deblockingParameters{},weightQuant{};
    unsigned qpGroupLog2{},deblockingType{},weightDataIndex{},weightParamIndex{},weightModel{};
    std::array<std::int32_t,6> weightDeltas{};
    std::array<std::vector<unsigned>,2> weightMatrices;
    std::map<std::string,unsigned> tools;
};
// Table 30, PDF 62–63. These parameters control subsequent picture and patch syntax.
inline PictureParameters parsePictureParameters(const NalUnit& nal,const Sequence& sequence) {
    PictureParameters p;
    if(!sequence.syntax.complete || nal.type!=8 || !nal.completeHeader || nal.encryption || nal.forbidden || !nal.issues.empty() || nal.layer>=sequence.layers.size()) {
        p.syntax.issues.push_back("Valid PPS NAL and sequence context required");return p;
    }
    try {
        SyntaxReader r(nal,p.syntax);
        auto enabled=[&](const char* name){const auto it=sequence.tools.find(name);return it!=sequence.tools.end() && it->second!=0;};
        auto flag=[&](const char* name){const auto v=r.u(name,1);p.tools[name]=v;return v!=0;};
        p.fixedQp=flag("fixed_picture_qp_flag");
        if(!p.fixedQp && enabled("cu_dqp_enable_flag")) {
            p.cuDeltaQp=flag("cu_delta_qp_flag");
            if(p.cuDeltaQp) {
                p.qpGroupLog2=r.u("cu_qp_group_size_log2_minus3",2)+3;
                if(p.qpGroupLog2>sequence.lcuLog2)throw std::runtime_error("QP group exceeds LCU size");
            }
        }
        p.deblockingDisabled=flag("deblocking_filter_disable_flag");
        if(!p.deblockingDisabled) {
            p.deblockingType=r.u("deblocking_filter_type",1);
            p.deblockingParameters=flag("deblocking_filter_parameter_flag");
        }
        if(enabled("weight_quant_enable_flag")) {
            p.weightQuant=flag("picture_weight_quant_enable_flag");
            if(p.weightQuant) {
                p.weightDataIndex=r.u("picture_weight_quant_data_index",2);
                if(p.weightDataIndex==3)throw std::runtime_error("Reserved picture weight data index");
                if(p.weightDataIndex==1) {
                    r.u("reserved_bits",1);p.weightParamIndex=r.u("weight_quant_param_index",2);p.weightModel=r.u("weight_quant_model",2);
                    if(p.weightParamIndex==3 || p.weightModel==3)throw std::runtime_error("Reserved weight parameter/model index");
                    if(p.weightParamIndex)for(unsigned i=0;i<6;++i)
                        p.weightDeltas[i]=r.se("weight_quant_param_delta"+std::to_string(p.weightParamIndex)+"["+std::to_string(i)+"]");
                    p.weightMatrices=parameterWeightQuantMatrices(p.weightParamIndex,p.weightModel,p.weightDeltas);
                }else if(p.weightDataIndex==2) {
                    for(unsigned matrix=0;matrix<2;++matrix)for(unsigned i=0;i<(matrix==0?16u:64u);++i) {
                        const auto value=r.ue("weight_quant_coeff"+std::to_string(matrix==0?4:8)+"["+std::to_string(i)+"]",255);
                        if(value==0)throw std::runtime_error("Zero weight quantization coefficient");
                        p.weightMatrices[matrix].push_back(value);
                    }
                }
            }
        }
        if(enabled("ibc_enable_flag"))flag("picture_ibc_enable_flag");
        if(enabled("isc_enable_flag")){flag("picture_isc_os_enable_flag");flag("picture_isc_evs_ubvs_enable_flag");}
        if(enabled("fimc_enable_flag"))flag("picture_fimc_enable_flag");
        if(enabled("affine_enable_flag"))flag("affine_subblock_size_flag");
        if(enabled("awp_enable_flag") || enabled("sawp_enable_flag"))flag("picture_awp_refine_index");
        r.finish();
    }catch(const std::exception& e){p.syntax.issues.push_back(e.what());}
    return p;
}
inline bool effectiveCuQpIsUniform(const Sequence& sequence,const PictureParameters& parameters) {
    return sequence.syntax.complete && parameters.syntax.complete && !parameters.cuDeltaQp;
}
inline std::map<std::size_t,PictureParameters> indexPictureParameters(const std::vector<NalUnit>& nals,const std::map<std::size_t,Sequence>& sequences) {
    std::map<std::size_t,PictureParameters> result;
    const Sequence* preceding=nullptr;
    for(std::size_t i=0;i<nals.size();++i) {
        if(nals[i].type==11 || nals[i].type==16)preceding=nullptr;
        if(const auto it=sequences.find(i);it!=sequences.end()) {
            preceding=&it->second;
        }
        if(nals[i].type!=8)continue;
        // PDF116 assigns a PPS to the preceding SPS family. A following
        // picture is not required to inspect a complete PPS at end of input.
        if(preceding)result.emplace(i,parsePictureParameters(nals[i],*preceding));
        else {PictureParameters p;p.syntax.issues.push_back("Cannot identify preceding PPS sequence context");result.emplace(i,std::move(p));}
    }
    return result;
}
struct EsaoSet {
    unsigned adaptive{},lumaType{},startBand{},bandLength{};
    bool bandMode{};
    std::vector<std::int32_t> coefficients;
};
struct EsaoComponent {bool enabled{},lcuControl{};std::vector<EsaoSet> sets;};
inline unsigned esaoChromaBands(unsigned index) {
    if(index>95)throw std::runtime_error("Reserved ESAO chroma adaptive index");
    if(index<=61)return (index+1)*2;
    if(index<=92)return 128+(index-62)*4;
    return 256+(index-93)*8;
}
// Supplied draft table38 and table141; omitted band coefficients remain zero.
inline std::array<EsaoComponent,3> readEsao(SyntaxReader& r) {
    std::array<EsaoComponent,3> components;
    for(unsigned c=0;c<3;++c) {
        auto& component=components[c];const auto suffix="["+std::to_string(c)+"]";
        component.enabled=r.u("picture_esao_enable_flag"+suffix,1)!=0;
        if(!component.enabled)continue;
        component.lcuControl=r.u("picture_esao_lcu_control_flag"+suffix,1)!=0;
        const auto count=component.lcuControl?r.u("picture_esao_set_num_minus1"+suffix,1)+1:1;
        for(unsigned set=0;set<count;++set) {
            EsaoSet value;const auto sub="["+std::to_string(set)+"]";
            unsigned total=0,encoded=0;
            if(c==0) {
                value.adaptive=r.u("picture_esao_adaptive_param_minus1"+sub,4)+1;
                value.lumaType=r.u("esao_luma_param_type"+sub,1);
                total=value.adaptive*(value.lumaType?9:17);encoded=total;
            }else {
                value.adaptive=r.u("picture_esao_adaptive_param_index"+suffix+sub,7);
                total=esaoChromaBands(value.adaptive);encoded=total;
                value.bandMode=r.u("esao_chroma_band_mode_flag"+suffix+sub,1)!=0;
                if(value.bandMode) {
                    value.startBand=r.ue("esao_chroma_start_band"+suffix+sub,total);
                    encoded=r.ue("esao_chroma_band_num"+suffix+sub,total);
                    value.bandLength=encoded;
                    if(value.startBand+encoded>total)throw std::runtime_error("ESAO band range exceeds coefficient table");
                }
            }
            value.coefficients.resize(total);
            for(unsigned i=value.startBand;i<value.startBand+encoded;++i) {
                const auto coefficient=r.se("esao_filter_coeff"+suffix+sub+"["+std::to_string(i)+"]");
                if(coefficient < -15 || coefficient > 15)throw std::runtime_error("ESAO coefficient outside -15..15");
                value.coefficients[i]=coefficient;
            }
            component.sets.push_back(std::move(value));
        }
    }
    return components;
}
struct CcsaoSet {
    bool edgeMode{};
    unsigned candidate{},lumaBands{},chromaBands{},edgeType{},edgeBandIndex{},edgeThreshold{};
    std::vector<std::int32_t> offsets;
};
struct CcsaoComponent {bool enabled{},lcuControl{};std::vector<CcsaoSet> sets;};
// Table39 and PDF169 semantics; array entries correspond to Cb and Cr.
inline std::array<CcsaoComponent,2> readCcsao(SyntaxReader& r) {
    std::array<CcsaoComponent,2> components;
    for(unsigned c=1;c<3;++c) {
        auto& component=components[c-1];const auto suffix="["+std::to_string(c)+"]";
        component.enabled=r.u("picture_ccsao_enable_flag"+suffix,1)!=0;
        if(!component.enabled)continue;
        component.lcuControl=r.u("picture_ccsao_lcu_control_flag"+suffix,1)!=0;
        const auto count=component.lcuControl?r.u("picture_ccsao_set_num_minus1"+suffix,2)+1:1;
        for(unsigned set=0;set<count;++set) {
            CcsaoSet value;const auto sub=suffix+"["+std::to_string(set)+"]";
            value.edgeMode=r.u("picture_ccsao_mode"+sub,1)!=0;
            unsigned classes;
            if(value.edgeMode) {
                value.edgeType=r.u("picture_ccsao_edge_type"+sub,2);
                value.edgeBandIndex=r.u("picture_ccsao_edge_band_num_index"+sub,2);
                value.edgeThreshold=(r.u("picture_ccsao_edge_thr_index"+sub,3)+1)*2;
                classes=(value.edgeBandIndex<2?value.edgeBandIndex+1:value.edgeBandIndex-1)*16;
            }else {
                value.candidate=r.u("picture_ccsao_cand_index"+sub,4);
                if(value.candidate>8)throw std::runtime_error("Reserved CCSAO candidate index");
                value.lumaBands=r.u("picture_ccsao_luma_band_num_minus1"+sub,4)+1;
                value.chromaBands=r.u("picture_ccsao_chroma_band_num_minus1"+sub,1)+1;
                classes=value.lumaBands*value.chromaBands;
            }
            for(unsigned i=0;i<classes;++i) {
                const auto offset=r.se("ccsao_offset"+sub+"["+std::to_string(i)+"]");
                if(offset < -15 || offset > 15)throw std::runtime_error("CCSAO offset outside -15..15");
                value.offsets.push_back(offset);
            }
            component.sets.push_back(std::move(value));
        }
    }
    return components;
}
struct AlfFilter {std::vector<std::int32_t> coefficients;unsigned shift{6};};
struct AlfParameters {
    std::array<bool,3> enabled{};
    bool enhanced{};unsigned regionOrder{};
    std::vector<unsigned> regionStarts;
    std::vector<AlfFilter> luma;
    std::array<AlfFilter,2> chroma;
};
inline AlfParameters readAlf(SyntaxReader& r,bool enhanced) {
    AlfParameters p;p.enhanced=enhanced;
    for(unsigned c=0;c<3;++c)p.enabled[c]=r.u("picture_alf_enable_flag["+std::to_string(c)+"]",1)!=0;
    const unsigned coefficientCount=enhanced?15:9,regions=enhanced?64:16;
    auto filter=[&](const std::string& prefix,const std::string& shiftName) {
        AlfFilter f;
        for(unsigned j=0;j<coefficientCount;++j) {
            const auto v=r.se(prefix+"["+std::to_string(j)+"]");
            if(j+1<coefficientCount && (v < -64 || v > 63))throw std::runtime_error("ALF noncentral coefficient outside -64..63");
            f.coefficients.push_back(v);
        }
        if(enhanced) {
            const auto shift=r.se(shiftName);
            if(shift < -1 || shift > 1)throw std::runtime_error("ALF shift delta outside -1..1");
            f.shift=unsigned(shift+6);
        }
        const int low=enhanced?(f.shift==5?-1824:f.shift==6?-1856:-1920):-1088;
        const int high=enhanced?(f.shift==5?1859:f.shift==6?1827:1763):1071;
        if(f.coefficients.back()<low || f.coefficients.back()>high)throw std::runtime_error("ALF central coefficient outside shift-dependent range");
        return f;
    };
    if(p.enabled[0]) {
        const auto count=r.ue("alf_filter_num_minus1",regions-1)+1;
        if(enhanced)p.regionOrder=r.u("alf_region_order_index",2);
        unsigned start=0;
        for(unsigned i=0;i<count;++i) {
            const auto sub="["+std::to_string(i)+"]";
            if(i) {
                const auto distance=count==regions?1:r.ue("alf_region_distance"+sub,regions-1);
                if(!distance || start+distance>=regions)throw std::runtime_error("Invalid ALF region partition");
                start+=distance;
            }
            p.regionStarts.push_back(start);
            p.luma.push_back(filter("alf_coeff_luma"+sub,"alf_luma_shift_num_minus6"+sub));
        }
    }
    for(unsigned c=0;c<2;++c)if(p.enabled[c+1]) {
        const auto sub="["+std::to_string(c)+"]";
        p.chroma[c]=filter("alf_coeff_chroma"+sub,"alf_chroma_shift_num_minus6"+sub);
    }
    return p;
}
inline std::array<DbrDirectionParameters,2> readDbrDirections(SyntaxReader& r) {
    std::array<DbrDirectionParameters,2> parameters;unsigned axisIndex=0;
    for(const auto* direction:{"v","h"}) {
        const std::string axis=direction;auto& dbr=parameters[axisIndex++];
        dbr.enabled=r.u("picture_dbr_"+axis+"_enable_flag",1)!=0;
        if(dbr.enabled)for(unsigned i=0;i<2;++i)dbr.offsets[i]=r.u("dbr_"+axis+"_offset"+std::to_string(i)+"_minus1",2)+1;
        dbr.zeroStrengthEnabled=r.u("picture_alt_dbr_"+axis+"_enable_flag",1)!=0;
        if(dbr.zeroStrengthEnabled)for(unsigned i=0;i<2;++i)dbr.zeroStrengthOffsets[i]=r.u("dbr_"+axis+"_alt_offset"+std::to_string(i)+"_minus1",2)+1;
        if(dbr.enabled || dbr.zeroStrengthEnabled)dbr.threshold=r.u("dbr_"+axis+"_threshold_minus1",1)+1;
    }
    return parameters;
}
struct RcmPictureParameters {
    bool en[2]{};
    int list[2]{};
    int refIdx[2]{};
    int mv[2][2]{};
    int hpmv[2][2]{};
};
struct PicturePrefix {
    SyntaxReport syntax;
    unsigned doi{},codingType{},layer{},temporal{},outputDelay{};
    std::optional<unsigned> libraryPictureIndex,libraryPatchCount;
    unsigned width{},height{},bitDepth{};
    // Prefix completion is distinct from parsing the complete picture header.
    bool prefixComplete{};
    std::array<ReferenceList,2> references;
    std::array<bool,2> referencesFromSequence{};
    std::array<unsigned,2> referenceSetIndex{},activeReferences{};
    unsigned qp{};
    bool referencePrefixComplete{};
    bool filterPrefixComplete{};
    bool esaoPrefixComplete{};
    bool ccsaoPrefixComplete{};
    bool alfPrefixComplete{};
    AlfParameters alf;
    std::array<CcsaoComponent,2> ccsao;
    std::array<EsaoComponent,3> esao;
    std::int32_t alphaOffset{},betaOffset{},chromaDeltaCb{},chromaDeltaCr{};
    std::array<DbrDirectionParameters,2> dbrDirections; // vertical, horizontal
    RcmPictureParameters rcm;
};
// Table31: without PPS context only the timing/reference/QP prefix is parsed.
// With PPS context, parse filters and trailing bits. NN/RCM extensions currently
// report an explicit unsupported-syntax issue instead of claiming completion.
inline PicturePrefix parsePicturePrefix(const NalUnit& nal,const Sequence& sequence,const PictureParameters* parameters=nullptr) {
    PicturePrefix p;p.layer=nal.layer;p.temporal=nal.temporal;
    if(!sequence.syntax.complete || nal.type!=3 || !nal.completeHeader || nal.encryption || nal.forbidden || !nal.issues.empty() || nal.layer>=sequence.layers.size()) {
        p.syntax.issues.push_back("Valid picture NAL and active sequence context required");return p;
    }
    try {
        SyntaxReader r(nal,p.syntax);p.doi=r.u("decode_order_index",8);
        if(sequence.libraryStream){p.libraryPictureIndex=r.ue("library_picture_index",511);p.libraryPatchCount=r.u("library_patch_num_minus1",8)+1;}
        p.codingType=r.u("picture_coding_type",2);
        if(!p.codingType)throw std::runtime_error("Reserved picture_coding_type");
        bool resampled=false;
        if(sequence.resampling)resampled=r.u("picture_rpr_flag",1)!=0;
        if(sequence.profile!=0x30 && sequence.tools.contains("tmvp_enable_flag") && sequence.tools.at("tmvp_enable_flag"))r.u("picture_tmvp_enable_flag",1);
        if(p.codingType!=1)r.u("random_access_decodable_flag",1);
        r.u("bbv_delay",32);
        if(p.codingType==1 && r.u("time_code_flag",1))r.u("time_code",24);
        if(!sequence.lowDelay)p.outputDelay=r.ue("picture_output_delay",63);else r.ue("bbv_check_times",65534);
        const auto& l=sequence.layers[p.layer];p.width=resampled?l.rprWidth:l.width;p.height=resampled?l.rprHeight:l.height;p.bitDepth=sequence.bitDepth;
        p.prefixComplete=true;
        for(unsigned list=0;list<2;++list) {
            const auto suffix="["+std::to_string(list)+"]";
            p.referencesFromSequence[list]=(list==0 || l.rpl1IndexExists)
                ? r.u("ref_pic_list_set_flag"+suffix,1)!=0 : p.referencesFromSequence[0];
            const auto& sets=l.referenceSets[list];
            if(p.referencesFromSequence[list]) {
                if(sets.empty())throw std::runtime_error("Selected SPS reference list has no sets");
                // Table 31 specifies ue(v), confirmed against the reference
                // decoder. PDF 146's fixed-bit semantic wording conflicts.
                const auto index=(list==1 && !l.rpl1IndexExists)?p.referenceSetIndex[0]
                    : sets.size()>1?r.ue("ref_pic_list_set_index"+suffix,unsigned(sets.size()-1)):0;
                if(index>=sets.size())throw std::runtime_error("Inferred reference list index outside SPS sets");
                p.referenceSetIndex[list]=index;p.references[list]=sets[index];
            }else {
                p.referenceSetIndex[list]=unsigned(sets.size());
                p.references[list]=readReferenceList(r,sequence,"picture.list"+suffix+".");
            }
        }
        if(p.codingType!=1) {
            const bool overrideActive=r.u("num_ref_active_override_flag",1)!=0;
            for(unsigned list=0;list<(p.codingType==3?2u:1u);++list)
                p.activeReferences[list]=overrideActive?r.ue("num_ref_active_minus1["+std::to_string(list)+"]",14)+1:l.defaultActive[list];
        }
        for(unsigned list=0;list<2;++list)
            if(p.activeReferences[list]>p.references[list].size())throw std::runtime_error("Active reference count exceeds selected list");
        p.qp=r.u("picture_qp",7);
        if(p.qp>63+8*(p.bitDepth-8))throw std::runtime_error("Picture QP outside bit-depth range");
        p.referencePrefixComplete=true;
        if(parameters) {
            if(!parameters->syntax.complete)throw std::runtime_error("Invalid active PPS for filter syntax");
            if(sequence.privacyMode==2 || sequence.privacyMode==3)r.u("picture_privacy_enable_flag",1);
            if(p.codingType==2)r.u("reserved_bits",1);
            if(!parameters->deblockingDisabled) {
                if(parameters->deblockingParameters) {
                    p.alphaOffset=r.se("alpha_c_offset");p.betaOffset=r.se("beta_offset");
                    if(p.alphaOffset < -8 || p.alphaOffset > 8 || p.betaOffset < -8 || p.betaOffset > 8)throw std::runtime_error("Deblocking offset outside -8..8");
                }
                if(sequence.tools.contains("dbr_enable_flag") && sequence.tools.at("dbr_enable_flag")) {
                    p.dbrDirections=readDbrDirections(r);
                }
            }
            if(!r.u("chroma_quant_param_disable_flag",1)) {
                p.chromaDeltaCb=r.se("chroma_quant_param_delta_cb");p.chromaDeltaCr=r.se("chroma_quant_param_delta_cr");
                if(p.chromaDeltaCb < -16 || p.chromaDeltaCb > 16 || p.chromaDeltaCr < -16 || p.chromaDeltaCr > 16)throw std::runtime_error("Chroma QP delta outside -16..16");
            }
            p.filterPrefixComplete=true;
            if(sequence.tools.contains("esao_enable_flag") && sequence.tools.at("esao_enable_flag"))p.esao=readEsao(r);
            p.esaoPrefixComplete=true;
            if(sequence.tools.contains("ccsao_enable_flag") && sequence.tools.at("ccsao_enable_flag"))p.ccsao=readCcsao(r);
            p.ccsaoPrefixComplete=true;
            auto enabled=[&](const char* name){const auto it=sequence.tools.find(name);return it!=sequence.tools.end() && it->second!=0;};
            if(enabled("alf_enable_flag"))p.alf=readAlf(r,enabled("ealf_enable_flag"));
            p.alfPrefixComplete=true;
            if(enabled("pmc_enable_flag"))r.u("picture_pmc_param_index",1);
            if(p.codingType!=1 && enabled("umve_enable_flag"))r.u("picture_umve_step_set_index",1);
            if(p.codingType==3 && enabled("obmc_enable_flag"))r.u("picture_obmc_blending_set_index",1);
            if(p.codingType!=1 && enabled("inter_pc_enable_flag"))r.u("picture_inter_pc_skip_flag",1);
            if(enabled("ts_enable_flag"))r.u("picture_ts_enable_flag",1);
            if(sequence.tools.contains("nn_tools_set_hook") && (sequence.tools.at("nn_tools_set_hook")&1))throw std::runtime_error("NN picture syntax not implemented yet");
            if(p.codingType!=1 && enabled("rcm_enable_flag")) {
                const auto indexed=[](const std::string& name,unsigned i){return name+"["+std::to_string(i)+"]";};
                const int numRefActive[2] = { int(p.activeReferences[0]), int(p.activeReferences[1]) };
                for (int i = 0; i < 2; ++i) {
                    if (numRefActive[0] + numRefActive[1] > 1 || i == 0) {
                        p.rcm.en[i] = r.u(indexed("rcm_ref_pic_en", i), 1) != 0;
                    }
                    if (p.rcm.en[i]) {
                        if (p.codingType == 3) {
                            p.rcm.list[i] = r.u(indexed("rcm_ref_pic_list", i), 1);
                        }
                        if (numRefActive[p.rcm.list[i]] > 1) {
                            p.rcm.refIdx[i] = r.ue(indexed("rcm_ref_pic_idx", i));
                        }
                        const int igmvx = r.se(indexed("igmvx", i));
                        const int igmvy = r.se(indexed("igmvy", i));
                        const auto prec = sequence.tools.contains("rcm_mv_precision_type") ? sequence.tools.at("rcm_mv_precision_type") : 0;
                        if (prec == 1) {
                            const int ugmvx = r.u(indexed("ugmvx", i), 2);
                            const int ugmvy = r.u(indexed("ugmvy", i), 2);
                            p.rcm.mv[i][0] = (igmvx << 2) + ugmvx;
                            p.rcm.mv[i][1] = (igmvy << 2) + ugmvy;
                        } else {
                            const int ugmvx = r.u(indexed("ugmvx", i), 4);
                            const int ugmvy = r.u(indexed("ugmvy", i), 4);
                            p.rcm.hpmv[i][0] = (igmvx << 4) + ugmvx;
                            p.rcm.hpmv[i][1] = (igmvy << 4) + ugmvy;
                            auto roundMv = [](int val, int rightShift) -> int {
                                const int add = rightShift > 0 ? (1 << (rightShift - 1)) : 0;
                                return (val >= 0) ? ((val + add) >> rightShift) : -((-val + add) >> rightShift);
                            };
                            p.rcm.mv[i][0] = roundMv(p.rcm.hpmv[i][0], 2);
                            p.rcm.mv[i][1] = roundMv(p.rcm.hpmv[i][1], 2);
                        }
                    }
                }
            }
            r.finish();
        }
    }catch(const std::exception& e){p.syntax.issues.push_back(e.what());}
    return p;
}
struct PictureIndexEntry {
    std::size_t headerNal{};
    PicturePrefix prefix;
    std::optional<std::size_t> sequenceNal,parametersNal;
    bool parametersReady{};
    std::vector<std::string> contextIssues;
};
inline std::vector<PictureIndexEntry> indexPictures(const std::vector<NalUnit>& nals,const std::map<std::size_t,Sequence>& sequences) {
    std::vector<PictureIndexEntry> pictures;
    const Sequence* displaySequence=nullptr;
    const Sequence* librarySequence=nullptr;
    const auto parameters=indexPictureParameters(nals,sequences);
    std::array<std::optional<std::size_t>,2> sequenceIndices,parameterIndices;
    std::optional<unsigned> precedingFamily;
    for(std::size_t i=0;i<nals.size();++i) {
        if(nals[i].type==11 || nals[i].type==16) {
            displaySequence=nullptr;librarySequence=nullptr;
            sequenceIndices={};parameterIndices={};precedingFamily.reset();
        }
        if(const auto it=sequences.find(i);it!=sequences.end()) {
            const auto& s=it->second;
            if(s.libraryStream)librarySequence=&s;else displaySequence=&s;
            precedingFamily=s.libraryStream?1u:0u;sequenceIndices[*precedingFamily]=i;
        }
        if(nals[i].type==8 && precedingFamily)parameterIndices[*precedingFamily]=i;
        if(nals[i].type!=3 || !nals[i].completeHeader)continue;
        // Select library/display context from the following coded patch, not
        // from whichever SPS happened to be most recent in interleaved streams.
        unsigned patchType=0;
        for(auto j=i+1;j<nals.size();++j) {
            const auto type=nals[j].type;
            if(type==3 || type==7 || type==11 || type==16)break;
            if(type==1 || type==2 || type==4 || type==12 || type==14 || type==17 || type==18){patchType=type;break;}
        }
        const bool library=patchType==12 || patchType==17 || patchType==18;
        const auto* active=library?librarySequence:displaySequence;
        PictureIndexEntry entry;entry.headerNal=i;
        const auto family=library?1u:0u;
        entry.sequenceNal=sequenceIndices[family];entry.parametersNal=parameterIndices[family];
        if(entry.parametersNal) {
            const auto it=parameters.find(*entry.parametersNal);
            entry.parametersReady=it!=parameters.end() && it->second.syntax.complete && active && active->syntax.complete;
            if(!entry.parametersReady)entry.contextIssues.push_back("Active picture parameters are invalid or sequence context unavailable");
        }else entry.contextIssues.push_back("No active picture parameter set");
        if(active && patchType)entry.prefix=parsePicturePrefix(nals[i],*active,entry.parametersReady?&parameters.at(*entry.parametersNal):nullptr);
        else entry.prefix.syntax.issues.push_back("Cannot identify active SPS and following coded patch");
        pictures.push_back(std::move(entry));
        if(library){librarySequence=nullptr;sequenceIndices[1].reset();parameterIndices[1].reset();}
    }
    return pictures;
}

struct SeiMessage {
    unsigned payloadType{};
    unsigned payloadSize{};
    std::string payloadName;
    std::vector<SyntaxField> payloadTypeFields;
    std::vector<SyntaxField> payloadSizeFields;
    std::vector<SyntaxField> fields;
};

struct SeiReport {
    SyntaxReport syntax;
    std::vector<SeiMessage> messages;
    bool complete{};
};

inline SeiReport parseSei(const NalUnit& nal) {
    SeiReport s;
    if(!nal.completeHeader || nal.type!=6 || nal.encryption || nal.forbidden || !nal.issues.empty()) {
        s.syntax.issues.push_back("Valid SEI NAL required");
        return s;
    }
    try {
        SyntaxReader r(nal, s.syntax);
        while(r.moreRbspData()) {
            SeiMessage msg;
            const auto payloadTypeStart = s.syntax.fields.size();
            unsigned payloadType = 0;
            while(r.peek(8) == 0xFF) {
                payloadType += 255;
                r.u("ff_byte", 8);
            }
            payloadType += r.u("last_payload_type_byte", 8);
            msg.payloadType = payloadType;
            msg.payloadTypeFields.assign(s.syntax.fields.begin() + std::ptrdiff_t(payloadTypeStart), s.syntax.fields.end());

            const auto payloadSizeStart = s.syntax.fields.size();
            unsigned payloadSize = 0;
            while(r.peek(8) == 0xFF) {
                payloadSize += 255;
                r.u("ff_byte", 8);
            }
            payloadSize += r.u("last_payload_size_byte", 8);
            msg.payloadSize = payloadSize;
            msg.payloadSizeFields.assign(s.syntax.fields.begin() + std::ptrdiff_t(payloadSizeStart), s.syntax.fields.end());

            const auto fieldStart = s.syntax.fields.size();
            const auto bitStart = r.position();

            if(payloadType == 0x7f) {
                msg.payloadName = "version_parameter";
                r.u("svac_version_id", 8);
            } else if(payloadType == 0x10) {
                msg.payloadName = "user_data_md5";
                if(payloadSize == 18) {
                    r.u("data_type", 1);
                }
                for(int i = 0; i < 16; ++i) {
                    r.u("pic_sign[" + std::to_string(i) + "]", 8);
                    if(i % 2 == 1) {
                        r.u("marker_bit", 1);
                    }
                }
                if(payloadSize == 18) {
                    r.u("reserved_bits", 7);
                }
            } else if(payloadType == 0x12) {
                msg.payloadName = "air_parameter";
                r.u("air_bound_x", 16);
                r.u("air_bound_y", 16);
            } else if(payloadType == 0x03) {
                msg.payloadName = "gmv_parameter";
                r.u("gmv_dtx", 8); r.u("gmv_dty", 8); r.u("gmv_dtz", 8);
                r.u("gmv_drx", 8); r.u("gmv_dry", 8); r.u("gmv_drz", 8);
            } else if(payloadType == 0x1a) {
                msg.payloadName = "library_display_info_parameter";
                r.u("library_display_flag", 1);
                r.u("reserved_bits", 7);
            } else {
                msg.payloadName = "reserved_sei_message";
                const auto consumed = (r.position() - bitStart) / 8;
                if(consumed < payloadSize) {
                    for(unsigned i = 0; i < payloadSize - consumed; ++i) {
                        r.u("payload_byte[" + std::to_string(i) + "]", 8);
                    }
                }
            }
            for(std::size_t fi = fieldStart; fi < s.syntax.fields.size(); ++fi) {
                msg.fields.push_back(s.syntax.fields[fi]);
            }
            s.messages.push_back(std::move(msg));
        }
        r.finish();
        s.complete = true;
    } catch(const std::exception& e) {
        s.syntax.issues.push_back(e.what());
    }
    return s;
}

struct SurveillanceExtensionReport {
    SyntaxReport syntax;
    std::string extensionType;
    std::vector<SyntaxField> fields;
    bool complete{};
};

inline SurveillanceExtensionReport parseSurveillanceExtension(const NalUnit& nal) {
    SurveillanceExtensionReport ext;
    if(!nal.completeHeader || nal.type!=5 || nal.encryption || nal.forbidden || !nal.issues.empty()) {
        ext.syntax.issues.push_back("Valid surveillance extension NAL required");
        return ext;
    }
    try {
        SyntaxReader r(nal, ext.syntax);
        while(r.moreRbspData()) {
            const auto eid = r.u("extension_id", 8);
            if(eid == 4) {
                ext.extensionType = "time_stamp_extension";
                const auto len = r.u("extension_length", 8);
                r.u("time_hour", 5);
                r.u("time_minute", 6);
                r.u("time_second", 6);
                r.u("time_fractional", 14);
                const auto refDate = r.u("time_ref_date_flag", 1);
                if(refDate) {
                    r.u("time_year_minus2000", 7);
                    r.u("time_month", 4);
                    r.u("time_day", 5);
                }
                r.u("time_zone", 8);
            } else if(eid == 1) {
                ext.extensionType = "roi_extension";
                const auto len = r.u("extension_length", 8);
                for(unsigned i = 0; i < len; ++i) r.u("roi_data_byte[" + std::to_string(i) + "]", 8);
            } else {
                ext.extensionType = "reserved_extension";
                const auto len = r.u("extension_length", 8);
                for(unsigned i = 0; i < len; ++i) r.u("extension_byte[" + std::to_string(i) + "]", 8);
            }
        }
        r.finish();
        ext.complete = true;
    } catch(const std::exception& e) {
        ext.syntax.issues.push_back(e.what());
    }
    return ext;
}
}
