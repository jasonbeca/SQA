#pragma once
#include <algorithm>
#include "syntax.h"
namespace sqa {
inline bool isCodedPatch(unsigned type){return type==1 || type==2 || type==4 || type==12 || type==14 || type==17 || type==18;}
struct PatchHeader {
    SyntaxReport syntax;
    unsigned index{},qp{};
    bool fixedQp{},headerComplete{};
    std::array<bool,3> sao{};
    std::size_t entropyPayloadByte{};
    std::optional<std::size_t> entropyFileByte;
};

struct PatchLcuRegion { unsigned x{},y{},width{},height{}; };

// Match CModel dec.c patch initialization (PATCH_M4839=1): the horizontal
// remainder joins the final column; a vertical remainder forms a final row.
inline PatchLcuRegion uniformPatchLcuRegion(const Sequence& sequence,const PicturePrefix& picture,unsigned index) {
    auto value=[&](const std::string& name)->unsigned{
        const auto f=std::find_if(sequence.syntax.fields.begin(),sequence.syntax.fields.end(),[&](const auto& item){return item.name==name;});
        if(f==sequence.syntax.fields.end() || f->value<0)throw std::runtime_error("Missing patch layout syntax: "+name);
        return unsigned(f->value);
    };
    const auto suffix="["+std::to_string(picture.layer)+"]";
    if(!value("stable_patch_flag"+suffix) || !value("uniform_patch_flag"+suffix))
        throw std::runtime_error(sequence.profile==0x30?"Main Profile requires stable uniform Patch layout":"Nonuniform/dynamic patch layout is not implemented");
    const unsigned lcu=1u<<sequence.lcuLog2;
    const unsigned columns=(picture.width+lcu-1)/lcu,rows=(picture.height+lcu-1)/lcu;
    const unsigned nominalWidth=value("patch_width_minus1"+suffix)+1;
    const unsigned nominalHeight=value("patch_height_minus1"+suffix)+1;
    const unsigned patchColumns=std::max(1u,columns/nominalWidth);
    const unsigned patchRows=(rows+nominalHeight-1)/nominalHeight;
    if(index>=patchColumns*patchRows)throw std::runtime_error("Patch index outside SPS patch grid");
    const unsigned column=index%patchColumns,row=index/patchColumns;
    const unsigned x=column*nominalWidth,y=row*nominalHeight;
    return {x,y,column+1==patchColumns?columns-x:nominalWidth,std::min(nominalHeight,rows-y)};
}

inline std::optional<bool> effectivePatchSaoEnable(const PatchHeader& patch,
                                                    const Sequence& sequence,
                                                    unsigned component) {
    if(component>=3) return std::nullopt;
    const auto enabled=sequence.tools.find("sao_enable_flag");
    if(enabled==sequence.tools.end()) return std::nullopt;
    if(enabled->second==0) return false;
    const std::string fieldName="patch_sao_enable_flag["+std::to_string(component)+"]";
    const auto field=std::find_if(patch.syntax.fields.begin(),patch.syntax.fields.end(),[&](const auto& item){
        return item.name==fieldName;
    });
    if(field!=patch.syntax.fields.end()) return field->value!=0;
    if(!patch.headerComplete) return std::nullopt;
    return patch.sao[component];
}
// Table32: byte-aligned patch header only. Entropy payload remains undecoded.
inline PatchHeader parsePatchHeader(const NalUnit& nal,const Sequence& sequence,const PictureParameters& parameters,const PicturePrefix& picture) {
    PatchHeader p;
    if(!isCodedPatch(nal.type) || !nal.completeHeader || nal.encryption || nal.forbidden || !nal.issues.empty() || !sequence.syntax.complete || !parameters.syntax.complete || !picture.syntax.complete || nal.layer!=picture.layer) {
        p.syntax.issues.push_back("Valid patch, matching picture layer and complete SPS/PPS/picture header required");return p;
    }
    try {
        SyntaxReader r(nal,p.syntax);p.index=r.u("patch_index",8);
        if(p.index>127)throw std::runtime_error("Patch index outside 0..127");
        p.qp=picture.qp;p.fixedQp=parameters.fixedQp;
        if(!parameters.fixedQp) {p.fixedQp=r.u("fixed_patch_qp_flag",1)!=0;p.qp=r.u("patch_qp",7);}
        if(p.qp>63+8*(picture.bitDepth-8))throw std::runtime_error("Patch QP outside bit-depth range");
        if(sequence.tools.contains("sao_enable_flag") && sequence.tools.at("sao_enable_flag"))
            for(unsigned c=0;c<3;++c)p.sao[c]=r.u("patch_sao_enable_flag["+std::to_string(c)+"]",1)!=0;
        while(p.syntax.consumedBits%8)if(r.u("aec_byte_alignment_bit",1)!=1)throw std::runtime_error("Patch alignment bit must be one");
        p.entropyPayloadByte=p.syntax.consumedBits/8;
        if(p.entropyPayloadByte>=nal.payload.size())throw std::runtime_error("Missing patch entropy payload");
        if(p.entropyPayloadByte>=nal.payloadFileOffsets.size())throw std::runtime_error("Missing entropy byte provenance");
        p.entropyFileByte=nal.payloadFileOffsets[p.entropyPayloadByte];p.headerComplete=true;
    }catch(const std::exception& e){p.syntax.issues.push_back(e.what());}
    return p;
}
struct PatchIndexEntry {std::size_t nal{};std::optional<std::size_t> picture;PatchHeader header;};
inline std::vector<PatchIndexEntry> indexPatches(const std::vector<NalUnit>& nals,const std::map<std::size_t,Sequence>& sequences,const std::map<std::size_t,PictureParameters>& parameters,const std::vector<PictureIndexEntry>& pictures) {
    std::vector<PatchIndexEntry> result;
    std::map<std::size_t,std::size_t> headers;for(std::size_t i=0;i<pictures.size();++i)headers.emplace(pictures[i].headerNal,i);
    std::optional<std::size_t> active;std::optional<unsigned> lastIndex;
    for(std::size_t i=0;i<nals.size();++i) {
        if(nals[i].type==7 || nals[i].type==11 || nals[i].type==16){active.reset();lastIndex.reset();}
        if(nals[i].type==3){active.reset();lastIndex.reset();if(headers.contains(i))active=headers.at(i);}
        if(!isCodedPatch(nals[i].type))continue;
        PatchIndexEntry entry;entry.nal=i;entry.picture=active;
        if(active) {
            const auto& picture=pictures[*active];
            if(picture.sequenceNal && picture.parametersNal && sequences.contains(*picture.sequenceNal) && parameters.contains(*picture.parametersNal)) {
                entry.header=parsePatchHeader(nals[i],sequences.at(*picture.sequenceNal),parameters.at(*picture.parametersNal),picture.prefix);
                if(entry.header.headerComplete) {
                    if(lastIndex && entry.header.index<=*lastIndex) {entry.header.headerComplete=false;entry.header.syntax.issues.push_back("Patch indices must increase within a picture");}
                    lastIndex=entry.header.index;
                }
            }else entry.header.syntax.issues.push_back("Missing active patch parameter context");
        }else entry.header.syntax.issues.push_back("No preceding picture header for patch");
        result.push_back(std::move(entry));
    }
    return result;
}
}
