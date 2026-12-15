#pragma once
#include "lcu_types.h"

namespace sqa {

// Decode all LCUs in patch0 while retaining first-leaf convenience fields for
// diagnostics. Entropy symbols, coding paths, leaves, and decoded sample planes
// cover the picture when result.complete is true.
inline FirstLcuPrefix decodeFirstLcuPrefix(const NalUnit& nal,const PatchHeader& patch,const Sequence& sequence,const PicturePrefix& picture,const PictureParameters* parameters=nullptr,const ScaledTemporalMotionPlane* temporalMotion=nullptr,const ReferencePictureSamples* reference=nullptr,const NalUnit* privacyNal=nullptr,bool privacyPermission=true) {
    FirstLcuPrefix result;
    result.privacyPermission=privacyPermission;
    result.decodedQp=patch.qp;
    std::cerr << "enter decodeFirstLcuPrefix: patchComplete=" << patch.headerComplete << " picComplete=" << picture.syntax.complete << " issues=" << patch.syntax.issues.size() << "\n";
    try {
        if(!patch.headerComplete || !picture.syntax.complete)throw std::runtime_error("Complete patch and picture headers required");
        const bool privacyEnabled=sequence.tools.contains("privacy_enable_flag") && sequence.tools.at("privacy_enable_flag");
        const bool cuPrivacy=privacyEnabled && (sequence.privacyMode==2 || sequence.privacyMode==3);
        bool privacyPicture=false;
        for(const auto& field:picture.syntax.fields)if(field.name=="picture_privacy_enable_flag")privacyPicture=field.value!=0;
        if(privacyPicture && (!privacyEnabled || (sequence.privacyMode!=2 && sequence.privacyMode!=3)))throw std::runtime_error("Unsupported picture privacy mode");
        if(patch.entropyPayloadByte>=nal.payload.size())throw std::runtime_error("Invalid entropy start");
        const bool maec=sequence.tools.contains("maec_enable_flag") && sequence.tools.at("maec_enable_flag");
        result.entropy.emplace(std::span(nal.payload).subspan(patch.entropyPayloadByte),maec,picture.codingType);
        if(privacyPicture && privacyPermission){
            if(!privacyNal || !privacyNal->completeHeader || privacyNal->type!=19 || privacyNal->layer!=nal.layer || privacyNal->temporal!=nal.temporal || privacyNal->encryption || !privacyNal->issues.empty())throw std::runtime_error("Matching unencrypted NAL19 privacy payload required");
            result.privacyEntropy.emplace(std::span(privacyNal->payload),maec,picture.codingType);
        }
        if(cuPrivacy)result.privacyMap=std::make_shared<PrivacyMap>(picture.width,picture.height,privacyPermission);
        const auto privacyMap=result.privacyMap;
        std::optional<ScaledTemporalMotionPlane> privacyTemporal;
        if(privacyMap && temporalMotion){privacyTemporal=*temporalMotion;privacyTemporal->bindPrivacyConsumer(privacyMap);temporalMotion=&*privacyTemporal;}
        std::optional<ReferencePictureSamples> privacyReferences;
        if(privacyMap && reference){
            auto checkPermission=[&](const ReferencePictureSamples& selected){
                if(selected.y && selected.y->privacyMap() && selected.y->privacyMap()->permission()!=privacyPermission)
                    throw std::runtime_error("Reference privacy permission differs from current decode domain");
            };
            checkPermission(*reference);
            for(const auto& selected:reference->list0)checkPermission(selected);
            for(const auto& selected:reference->list1)checkPermission(selected);
            privacyReferences=*reference;
            privacyReferences->privacyConsumer=privacyMap;
            for(auto& selected:privacyReferences->list0)selected.privacyConsumer=privacyMap;
            for(auto& selected:privacyReferences->list1)selected.privacyConsumer=privacyMap;
            reference=&*privacyReferences;
        }
        EntropyRouter engine(*result.entropy,result.privacyEntropy?&*result.privacyEntropy:nullptr);
        bool mosaicPass=false,mosaicOutput=false;
        std::optional<DecodedInterLeaf> mosaicInter;
        auto publicTree=[&](){engine.selectPrivate(false);mosaicOutput=false;if(privacyMap)privacyMap->select(2);};
        // All components and TU layouts use the selected picture's real QM.
        auto dequantize=[&](std::span<const std::int32_t> levels,unsigned w,unsigned h,unsigned qp,unsigned depth) {
            const bool enabled=sequence.tools.contains("weight_quant_enable_flag") && sequence.tools.at("weight_quant_enable_flag");
            if(!enabled || (parameters && !parameters->weightQuant))return sqa::inverseQuantize(levels,w,h,qp,depth);
            if(!parameters || !parameters->syntax.complete)throw std::runtime_error("Complete picture parameters required for weighted quantization");
            const auto& matrices=parameters->weightDataIndex==0?sequence.weightMatrices:parameters->weightMatrices;
            result.activeWeightMatrices=matrices;
            const auto weights=transformWeightQuantMatrix(matrices,w,h);
            return sqa::inverseQuantize(levels,w,h,qp,depth,weights);
        };
        std::optional<CodingNode> activeEntropyOwner;
        auto bitToFile = [&](std::size_t bitPos) -> std::pair<std::size_t, std::size_t> {
            const auto& source=engine.isPrivate()?*privacyNal:nal;
            const std::size_t pByte = (engine.isPrivate()?0:patch.entropyPayloadByte) + (bitPos / 8);
            const std::size_t bInB = bitPos % 8;
            std::size_t fByte = 0;
            if(pByte < source.payloadFileOffsets.size()) {
                fByte = source.payloadFileOffsets[pByte];
            } else if(!source.payloadFileOffsets.empty()) {
                fByte = source.payloadFileOffsets.back() + 1 + (pByte - source.payloadFileOffsets.size());
            }
            return {fByte, bInB};
        };
        auto recordSymbol = [&](const std::string& name, unsigned value, std::optional<unsigned> context,
                                std::size_t before, std::size_t after,
                                const std::optional<CodingNode>& explicitOwner = std::nullopt) {
            auto [fbB, fbitB] = bitToFile(before);
            auto [fbA, fbitA] = bitToFile(after > 0 ? after - 1 : 0);
            if(after == before) { fbA = fbB; fbitA = fbitB; }
            result.symbols.push_back({name, value, context, before, after,
                                      explicitOwner ? explicitOwner : activeEntropyOwner,
                                      fbB, fbitB, fbA, fbitA,engine.isPrivate(),mosaicPass || mosaicOutput});
        };
        bool cuCbf=false;
        auto adaptive=[&](unsigned index,const std::string& name) {
            const auto before=engine.consumedBits();const bool bin=engine.adaptive(index);
            if(index>=150 && index<=152)cuCbf=cuCbf || bin;
            recordSymbol(name,unsigned(bin),index,before,engine.consumedBits());return bin;
        };
        auto bypass=[&](const std::string& name) {
            const auto before=engine.consumedBits();const bool bin=engine.bypass();
            recordSymbol(name,unsigned(bin),std::nullopt,before,engine.consumedBits());return bin;
        };
        auto selectPrivacyLeaf=[&](const CodingNode& node,bool chromaOnly=false){
            if(!privacyMap)return;
            publicTree();
            const bool level=chromaOnly?privacyMap->inherited(node.x,node.y,node.width,node.height):(privacyPicture?adaptive(660,"privacy_level"):false);
            if(!chromaOnly)privacyMap->publish(node.x,node.y,node.width,node.height,level);
            result.privacyUnits.push_back({node,level,chromaOnly,level && !privacyPermission && sequence.privacyMode==3});
            privacyMap->select(level && privacyPermission);engine.selectPrivate(level && privacyPermission);
            mosaicOutput=level && !privacyPermission && sequence.privacyMode==2;
        };
        unsigned currentQp=patch.qp;
        const bool cuDqp=!patch.fixedQp && parameters && parameters->cuDeltaQp;
        std::optional<CuQpGroupState> qpGroup;
        std::optional<CuQpGroupState> privateQpGroup;
        std::optional<CuQpRecord> activeCuQp;
        bool cuQpResolved=false,cuNonzero=false;
        if(cuDqp){
            qpGroup.emplace(picture.width,picture.height,parameters->qpGroupLog2,patch.qp,sequence.bitDepth);
            if(privacyEnabled)privateQpGroup.emplace(picture.width,picture.height,parameters->qpGroupLog2,patch.qp,sequence.bitDepth);
            result.decodedQp.reset();
        }
        auto selectedQpGroup=[&]() -> CuQpGroupState& {
            if(activeCuQp && activeCuQp->privateArithmetic){
                if(!privateQpGroup)throw std::runtime_error("Private CU QP group unavailable");
                return *privateQpGroup;
            }
            return *qpGroup;
        };
        auto finishCuQp=[&](){
            if(!activeCuQp)return;
            activeCuQp->qp=currentQp;activeCuQp->nonzero=cuNonzero;
            selectedQpGroup().advance(currentQp,cuNonzero);
            if(activeCuQp->mosaicOnly)result.mosaicCuQps.push_back(*activeCuQp);
            else {
                qpGroup->publishOwner(activeCuQp->geometry,currentQp);
                result.cuQps.push_back(*activeCuQp);
            }
            activeCuQp.reset();
        };
        auto beginQpNode=[&](const CodingNode& node){
            if(!qpGroup)return;
            finishCuQp();
            std::optional<unsigned> leftQp;
            if(node.x && node.y<picture.height){
                const unsigned columns=(picture.width+3)/4;
                const int left=qpGroup->scuQps.at(std::size_t(node.y/4)*columns+(node.x-1)/4);
                if(left>=0)leftQp=unsigned(left);
            }
            const bool publicLeft=!privacyMap || !node.x || !privacyMap->level(node.x-1,node.y);
            qpGroup->beginNode(node,publicLeft?leftQp:std::nullopt);
            if(privateQpGroup)privateQpGroup->beginNode(node,leftQp);
        };
        auto beginCuQp=[&](const CodingNode& node){
            cuCbf=false;cuNonzero=false;cuQpResolved=false;
            if(!qpGroup)return;
            activeCuQp=CuQpRecord{};activeCuQp->geometry=node;
            activeCuQp->privateArithmetic=engine.isPrivate();activeCuQp->mosaicOnly=mosaicPass;
            auto& group=selectedQpGroup();currentQp=group.predictor();
            activeCuQp->predictor=currentQp;activeCuQp->qp=currentQp;activeCuQp->codedCountBefore=group.codedCount();
        };
        auto resolveCuQp=[&](){
            if(!activeCuQp || cuQpResolved)return;
            cuQpResolved=true;
            activeCuQp->deltaCoded=cuCbf;
            auto& group=selectedQpGroup();
            if(cuCbf)activeCuQp->delta=readCuQpDelta(group.codedCount(),sequence.bitDepth,adaptive,bypass);
            currentQp=group.applyDelta(activeCuQp->delta);
        };
        auto readCombinedFlags=[&](ChromaIntraPrefix& out,bool secondaryAllowed){
            readChromaResidualFlags(out,secondaryAllowed,adaptive,resolveCuQp);
        };
        int lastLcuDeltaQp=0;
        auto readLcuQp=[&]() {
            finishCuQp();
            if(cuDqp)currentQp=patch.qp;
            if(!patch.fixedQp && !cuDqp) {
                // Independent context identities for CModel delta_qp[0..3].
                unsigned symbol=!adaptive(600+(lastLcuDeltaQp!=0),"lcu_qp_delta");
                if(symbol) {
                    unsigned context=2;
                    while(!adaptive(600+context,"lcu_qp_delta")) {
                        if(++symbol>2*(64+8*(sequence.bitDepth-8)))throw std::runtime_error("LCU QP delta unary code exceeds range");
                        context=3;
                    }
                }
                int delta=int((symbol+1)/2);
                if(!(symbol&1))delta=-delta;
                lastLcuDeltaQp=delta;
                const int range=64+8*(sequence.bitDepth-8);
                currentQp=unsigned((int(currentQp)+delta+range)%range);
                result.decodedQp.reset();
            }
            if(result.lcuQps.empty())result.lcuQps.resize(((picture.width+(1u<<sequence.lcuLog2)-1)>>sequence.lcuLog2)*((picture.height+(1u<<sequence.lcuLog2)-1)>>sequence.lcuLog2));
        };
        const bool useSrcc=sequence.tools.contains("srcc_enable_flag") && sequence.tools.at("srcc_enable_flag");
        auto weighted=[&](unsigned first,unsigned second,const std::string& name) {
            const auto before=engine.consumedBits();const bool bin=engine.weighted(first,second);
            recordSymbol(name,unsigned(bin),first,before,engine.consumedBits());return bin;
        };
        bool coefficientTsCoding=false;
        for(const auto& field:picture.syntax.fields)if(field.name=="picture_ts_enable_flag")coefficientTsCoding=field.value!=0;
        auto readBlock=[&](unsigned w,unsigned h,bool coded,bool chroma,bool intra,bool /*pictureTs*/,auto adaptiveBins,auto bypassBins) {
            resolveCuQp();
            // TS_GTX is a picture-wide entropy code, including chroma and DT
            // owners whose actual inverse transform is NOT transform skip.
            auto block=useSrcc?readSrccBlock(w,h,coded,chroma,intra,coefficientTsCoding,adaptiveBins,bypassBins):readRunLevelBlock(w,h,coded,chroma,adaptiveBins,bypassBins,weighted);
            if(activeCuQp)cuNonzero=cuNonzero || std::any_of(block.matrix.begin(),block.matrix.end(),[](auto value){return value!=0;});
            return block;
        };
        auto readIpcmPlaneSamples=[&](unsigned width,unsigned height,unsigned bitDepth) {
            const unsigned sampleDepth=sequence.samplePrecision;
            if((sampleDepth!=8 && sampleDepth!=10) || sampleDepth>bitDepth)
                throw std::runtime_error("IPCM sample/coding precision unavailable or invalid");
            std::vector<unsigned> samples(width*height);
            const unsigned tb_w=width>32?32:width;
            const unsigned tb_h=height>32?32:height;
            const unsigned num_tb_w=width>32?width/32:1;
            const unsigned num_tb_h=height>32?height/32:1;
            for(unsigned h=0;h<num_tb_h;++h) {
                for(unsigned w=0;w<num_tb_w;++w) {
                    for(unsigned r=0;r<tb_h;++r) {
                        for(unsigned c=0;c<tb_w;++c) {
                            const unsigned row=h*tb_h+r;
                            const unsigned col=w*tb_w+c;
                            samples[row*width+col]=engine.readRawBits(sampleDepth) << (bitDepth-sampleDepth);
                        }
                    }
                }
            }
            return samples;
        };
        auto readTransformSelection=[&](const QuantizedBlock& block,bool ist,bool pictureTs,bool enhancedTs,auto bins) {
            auto selectedBins=[&](unsigned context,const std::string& name) {
                const bool hasEst = (sequence.tools.contains("est_enable_flag") && sequence.tools.at("est_enable_flag")) ||
                                    (sequence.tools.contains("st_enable_flag") && sequence.tools.at("st_enable_flag"));
                if(!useSrcc && name=="est_tu_flag" && !hasEst)return false;
                return bins(context,name);
            };
            return readUnsplitIntraTransformSelection(block,ist,pictureTs,enhancedTs,selectedBins);
        };
        const unsigned lcuSize=1u<<sequence.lcuLog2;
        const unsigned picWidthInLcu=(picture.width+lcuSize-1)/lcuSize;
        const auto patchRegion=uniformPatchLcuRegion(sequence,picture,patch.index);
        const bool saoEnabled=sequence.tools.contains("sao_enable_flag") && sequence.tools.at("sao_enable_flag");
        std::array<bool,3> saoFlags{};
        for(unsigned c=0;c<3;++c)saoFlags[c]=saoEnabled && patch.sao[c];
        readLcuQp();
        result.lcuQps.at(patchRegion.y*picWidthInLcu+patchRegion.x)=currentQp;
        result.saoLcus.push_back(readSaoLcuParameters(saoFlags,0,0,patchRegion.width,result.saoLcus,adaptive,bypass));
        result.lcuAddresses.push_back(patchRegion.y*picWidthInLcu+patchRegion.x);
        result.filters=readLcuFilterControls(picture,adaptive,bypass);
        result.lcuFilters.push_back(result.filters);
        result.spatialMotion.emplace(picture.width,picture.height,privacyMap);
        HmvpTable hmvpTable;
        hmvpTable.capacity=sequence.tools.contains("num_of_hmvp_cand")?unsigned(sequence.tools.at("num_of_hmvp_cand")):0;
        auto decodeInter=[&](const CodingNode& node,PredictionClass predictionClass,const PredictionNeighbors& neighbors={}) {
            if((picture.codingType!=2 && picture.codingType!=3) || !reference)throw std::runtime_error("P/B-picture filtered reference is required");
            const auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
            DecodedInterLeaf leaf;leaf.geometry=node;leaf.predictionClass=predictionClass;
            const bool lumaOnly = result.tree ? result.tree->current().lumaOnly : false;

            auto sbtAvailable = [&](const CodingNode& n, unsigned pf, unsigned pc) -> unsigned {
                if (!enabled("sbt_enable_flag") || pf != 0 || pc != 0) return 0;
                const unsigned min_size = 8;
                const unsigned max_size = 64;
                if (n.width > max_size || n.height > max_size) return 0;
                unsigned mode_vert = n.width >= min_size ? 1 : 0;
                unsigned mode_vert_quad = n.width >= min_size * 2 ? 1 : 0;
                unsigned mode_hori = n.height >= min_size ? 1 : 0;
                unsigned mode_hori_quad = n.height >= min_size * 2 ? 1 : 0;
                int cuw_log2 = std::countr_zero(n.width);
                int cuh_log2 = std::countr_zero(n.height);
                if (std::abs(cuw_log2 - cuh_log2) >= 2) {
                    if (cuw_log2 > cuh_log2) mode_hori_quad = 0;
                    else mode_vert_quad = 0;
                }
                if (std::abs(cuw_log2 - cuh_log2) >= 3) {
                    if (cuw_log2 > cuh_log2) mode_hori = 0;
                    else mode_vert = 0;
                }
                return (mode_vert << 0) | (mode_hori << 1) | (mode_vert_quad << 2) | (mode_hori_quad << 3);
            };

            auto decodeResidual = [&](bool isDirect, unsigned pf, unsigned pc) {
                if (node.width > 64 || node.height > 64) {
                    std::fprintf(stderr, "decodeResidual >64: [%u,%u %ux%u] isDirect=%d lumaOnly=%d\n",
                        node.x, node.y, node.width, node.height, int(isDirect), int(lumaOnly));
                }
                bool cbfU = false, cbfV = false, cbfY = false;
                bool tbSplit = false;
                std::array<bool,4> pbtCbf{};
                if (!isDirect) {
                    if (!lumaOnly) {
                        bool ctpZeroFlag = false;
                        if (node.width > 64 || node.height > 64) {
                            ctpZeroFlag = adaptive(149, "ctp_zero_flag");
                        } else {
                            ctpZeroFlag = adaptive(148, "ctp_zero_flag");
                        }
                        leaf.ctpZeroFlag = ctpZeroFlag;
                        if (ctpZeroFlag) return;
                    }

                }
                // com_util.c:is_tb_avaliable excludes predictor filtering and
                // correction; Inter pb_part=2Nx2N implies four NxN TUs.
                if (!pf && !pc && enabled("pbt_enable_flag") && node.width >= 8 && node.height >= 8 && node.width <= 32 && node.height <= 32 && node.width < 4 * node.height && node.height < 4 * node.width)
                    tbSplit = adaptive(157, "pbt_cu_flag");
                if (!lumaOnly) {
                    cbfU = adaptive(151, "ctp_u");
                    cbfV = adaptive(152, "ctp_v");
                }
                if(tbSplit) {
                    for(auto& coded:pbtCbf) {
                        coded=adaptive(150,"ctp_y");
                        cbfY=cbfY || coded;
                    }
                } else cbfY=(!lumaOnly && !cbfU && !cbfV) ? true : adaptive(150,"ctp_y");

                leaf.codedBlockFlags[0] = cbfY;
                cuCbf=cbfY || cbfU || cbfV;
                if(!lumaOnly) {
                    leaf.codedBlockFlags[1] = cbfU;
                    leaf.codedBlockFlags[2] = cbfV;
                }

                bool pictureTs = false;
                for (const auto& f : picture.syntax.fields) if (f.name == "picture_ts_enable_flag") pictureTs = f.value != 0;

                const std::array<bool, 3> coded{{cbfY, cbfU, cbfV}};

                const unsigned sbt_avail = tbSplit ? 0 : sbtAvailable(node, pf, pc);
                bool sbt_flag = false;
                if (cbfY && sbt_avail) {
                    const unsigned sbtCtx = 158 + (node.width * node.height >= 256 ? 0 : 1);
                    sbt_flag = adaptive(sbtCtx, "sbt_cu_flag");
                }

                if (sbt_flag) {
                    leaf.sbtTransform=true;
                    leaf.lumaTransformDepth=1;
                    const bool mode_vert = (sbt_avail >> 0) & 1;
                    const bool mode_hori = (sbt_avail >> 1) & 1;
                    const bool mode_vert_quad = (sbt_avail >> 2) & 1;
                    const bool mode_hori_quad = (sbt_avail >> 3) & 1;

                    unsigned sbt_quad = 0;
                    if ((mode_vert_quad || mode_hori_quad) && (mode_vert || mode_hori)) {
                        sbt_quad = adaptive(160, "sbt_quad_flag") ? 1 : 0;
                    }

                    unsigned sbt_dir = 0;
                    if ((sbt_quad && mode_vert_quad && mode_hori_quad) || (!sbt_quad && mode_vert && mode_hori)) {
                        const unsigned ctx_sbt_dir = 161 + ((node.width == node.height) ? 0 : (node.width < node.height ? 1 : 2));
                        sbt_dir = adaptive(ctx_sbt_dir, "sbt_dir_flag") ? 1 : 0;
                    } else {
                        sbt_dir = (sbt_quad && mode_hori_quad) || (!sbt_quad && mode_hori) ? 1 : 0;
                    }

                    unsigned tuW = node.width;
                    unsigned tuH = node.height;
                    if (sbt_dir == 0) {
                        tuW = sbt_quad ? (node.width / 4) : (node.width / 2);
                        tuH = node.height;
                    } else {
                        tuW = node.width;
                        tuH = sbt_quad ? (node.height / 4) : (node.height / 2);
                    }

                    leaf.quantized[0] = readBlock(tuW, tuH, true, false, false, false, adaptive, bypass);
                    int even_count = 0;
                    for (auto val : leaf.quantized[0]->matrix) {
                        if ((val % 2) == 0) ++even_count;
                    }
                    int sbt_pos = (even_count % 2 != 0) ? 0 : 1;

                    unsigned x_offset = 0;
                    unsigned y_offset = 0;
                    if (sbt_dir == 0) {
                        x_offset = (sbt_pos == 0) ? 0 : (node.width - tuW);
                    } else {
                        y_offset = (sbt_pos == 0) ? 0 : (node.height - tuH);
                    }
                    auto transformGeometry=node;transformGeometry.x+=x_offset;transformGeometry.y+=y_offset;
                    transformGeometry.width=tuW;transformGeometry.height=tuH;leaf.lumaTransformGeometry=transformGeometry;

                    leaf.dequantized[0] = dequantize(leaf.quantized[0]->matrix, tuW, tuH, currentQp, sequence.bitDepth);
                    leaf.quantizationQps[0]=currentQp;

                    TrType horTrans = TrType::DCT2;
                    TrType verTrans = TrType::DCT2;
                    if (tuW <= 32 && tuH <= 32) {
                        if (sbt_dir == 1) {
                            horTrans = TrType::DST7;
                            verTrans = (sbt_pos == 0) ? TrType::DCT8 : TrType::DST7;
                        } else {
                            verTrans = TrType::DST7;
                            horTrans = (sbt_pos == 0) ? TrType::DCT8 : TrType::DST7;
                        }
                        if (tuW > 16) horTrans = TrType::DCT2;
                        if (tuH > 16) verTrans = TrType::DCT2;
                    }
                    if(pictureTs && tuW<64 && tuH<64)
                        leaf.residual[0]=inverseTransformSkip(leaf.dequantized[0],tuW,tuH,sequence.bitDepth,false,transformCalculationForCbf(leaf.calculations[0],leaf.quantized[0]->codedBlockFlag));
                    else leaf.residual[0] = inverseTransform2D(leaf.dequantized[0], tuW, tuH, sequence.bitDepth, horTrans, verTrans, transformCalculationForCbf(leaf.calculations[0],leaf.quantized[0]?leaf.quantized[0]->codedBlockFlag:std::nullopt));

                    for (unsigned ty = 0; ty < tuH; ++ty) {
                        for (unsigned tx = 0; tx < tuW; ++tx) {
                            const std::size_t recIdx = std::size_t(y_offset + ty) * node.width + (x_offset + tx);
                            const auto maxVal = (std::int64_t(1) << sequence.bitDepth) - 1;
                            leaf.reconstruction.y[recIdx] = unsigned(std::clamp(
                                std::int64_t(leaf.reconstruction.y[recIdx]) + leaf.residual[0][ty * tuW + tx],
                                std::int64_t(0), maxVal));
                        }
                    }

                    for (unsigned c = 1; c < (lumaOnly ? 1u : 3u); ++c) {
                        const unsigned w = node.width / 2, h = node.height / 2;
                        if (coded[c]) {
                            leaf.quantized[c] = readBlock(w, h, true, true, false, false, adaptive, bypass);
                            const auto qp = chromaQp(currentQp, c == 1 ? picture.chromaDeltaCb : picture.chromaDeltaCr, sequence.bitDepth);
                            leaf.dequantized[c] = dequantize(leaf.quantized[c]->matrix, w, h, qp, sequence.bitDepth);
                            leaf.quantizationQps[c]=qp;
                            leaf.residual[c] = inverseDctSmall(leaf.dequantized[c], w, h, sequence.bitDepth, transformCalculationForCbf(leaf.calculations[c],leaf.quantized[c]?leaf.quantized[c]->codedBlockFlag:std::nullopt));
                            auto& rec = (c == 1 ? leaf.reconstruction.u : leaf.reconstruction.v);
                            const auto maxVal = (std::int64_t(1) << sequence.bitDepth) - 1;
                            for (std::size_t i = 0; i < rec.size(); ++i) {
                                rec[i] = unsigned(std::clamp(std::int64_t(rec[i]) + leaf.residual[c][i], std::int64_t(0), maxVal));
                            }
                        }
                    }
                } else {
                    leaf.lumaTransformDepth=0;
                    leaf.lumaTransformGeometry=node;
                    for (unsigned c = 0; c < (lumaOnly ? 1u : 3u); ++c) {
                        const unsigned w = node.width / (c ? 2 : 1), h = node.height / (c ? 2 : 1);
                        if(c==0 && tbSplit) {
                            leaf.lumaTransformDepth=1;
                            leaf.lumaTransformGeometry.reset();
                            QuantizedBlock aggregate;aggregate.width=w;aggregate.height=h;
                            aggregate.codedBlockFlag=cbfY;aggregate.matrix.resize(w*h);
                            leaf.dequantized[0].resize(w*h);leaf.residual[0].resize(w*h);
                            for(unsigned tb=0;tb<4;++tb) {
                                DecodedInterLeaf::PbtTransform transform;
                                const unsigned tw=w/2,th=h/2,ox=(tb&1)*tw,oy=(tb>>1)*th;
                                transform.geometry=node;transform.geometry.x+=ox;transform.geometry.y+=oy;
                                transform.geometry.width=tw;transform.geometry.height=th;
                                transform.quantized=readBlock(tw,th,pbtCbf[tb],false,false,false,adaptive,bypass);
                                transform.dequantized=dequantize(transform.quantized.matrix,tw,th,currentQp,sequence.bitDepth);
                                leaf.quantizationQps[0]=currentQp;
                                const auto hor=(tb&1)?TrType::DST7:TrType::DCT8;
                                const auto ver=(tb>>1)?TrType::DST7:TrType::DCT8;
                                transform.residual=inverseTransform2D(transform.dequantized,tw,th,sequence.bitDepth,hor,ver,transformCalculationForCbf(transform.calculation,pbtCbf[tb]));
                                for(unsigned y=0;y<th;++y)for(unsigned x=0;x<tw;++x) {
                                    const auto src=y*tw+x,dst=(oy+y)*w+ox+x;
                                    aggregate.matrix[dst]=transform.quantized.matrix[src];
                                    leaf.dequantized[0][dst]=transform.dequantized[src];
                                    leaf.residual[0][dst]=transform.residual[src];
                                    leaf.reconstruction.y[dst]=unsigned(std::clamp(std::int64_t(leaf.reconstruction.y[dst])+transform.residual[src],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1));
                                }
                                leaf.pbtTransforms.push_back(std::move(transform));
                            }
                            leaf.quantized[0]=std::move(aggregate);
                        } else if (coded[c]) {
                            leaf.quantized[c] = readBlock(w, h, true, c != 0, false, false, adaptive, bypass);
                            const auto qp = c ? chromaQp(currentQp, c == 1 ? picture.chromaDeltaCb : picture.chromaDeltaCr, sequence.bitDepth) : currentQp;
                            leaf.dequantized[c] = dequantize(leaf.quantized[c]->matrix, w, h, qp, sequence.bitDepth);
                            leaf.quantizationQps[c]=qp;
                            bool ist = false;
                            bool pictureTs = false;
                            for (const auto& f : picture.syntax.fields) {
                                if (f.name == "picture_ts_enable_flag" || f.name == "picture_ists_enable_flag") {
                                    pictureTs = (f.value != 0);
                                }
                            }
                            if (c == 0 && enabled("ist_enable_flag") && leaf.quantized[c]->region &&
                                ((pictureTs && !isDirect && w<64 && h<64) || (!pictureTs && w<=16 && h<=16))) {
                                if (pictureTs || (leaf.quantized[c]->region->x < 16 && leaf.quantized[c]->region->y < 16)) {
                                    const auto even = std::count_if(leaf.quantized[c]->matrix.begin(), leaf.quantized[c]->matrix.end(), [](auto v){ return v % 2 == 0; });
                                    ist = (even % 2 == 0);
                                }
                            }
                            if(ist && pictureTs) {
                                leaf.residual[c]=inverseTransformSkip(leaf.dequantized[c],w,h,sequence.bitDepth,false,transformCalculationForCbf(leaf.calculations[c],leaf.quantized[c]->codedBlockFlag));
                            } else if (ist) {
                                leaf.residual[c] = inverseDst7Small(leaf.dequantized[c], w, h, sequence.bitDepth, transformCalculationForCbf(leaf.calculations[c],leaf.quantized[c]?leaf.quantized[c]->codedBlockFlag:std::nullopt));
                            } else {
                                leaf.residual[c] = inverseDctSmall(leaf.dequantized[c], w, h, sequence.bitDepth, transformCalculationForCbf(leaf.calculations[c],leaf.quantized[c]?leaf.quantized[c]->codedBlockFlag:std::nullopt));
                            }
                            auto& rec = (c == 0 ? leaf.reconstruction.y : c == 1 ? leaf.reconstruction.u : leaf.reconstruction.v);
                            const auto maxVal = (std::int64_t(1) << sequence.bitDepth) - 1;
                            for (std::size_t i = 0; i < rec.size(); ++i) {
                                rec[i] = unsigned(std::clamp(std::int64_t(rec[i]) + leaf.residual[c][i], std::int64_t(0), maxVal));
                            }
                        }
                    }
                }
            };

            if(predictionClass==PredictionClass::Inter) {
                bool affine=false;
                if(enabled("affine_enable_flag") && node.width>=16 && node.height>=16) {
                    affine=adaptive(430,"affine_flag");
                }
                if(affine) {
                    unsigned amvr=0;
                    if(enabled("amvr_enable_flag")) {
                        while(amvr < 2 && !adaptive(103 + amvr, "affine_amvr_index")) {
                            ++amvr;
                        }
                    }
                    const unsigned amvrShift=(amvr==0 ? 2 : (amvr==1 ? 4 : 0));

                    if(picture.codingType==2) {
                        const unsigned numRef=picture.activeReferences[0]?picture.activeReferences[0]:1u;
                        const unsigned refIdx=readInterRefIdx(adaptive, numRef);

                        const auto mvp=deriveAffineInterMvp(node, 0, int(refIdx), amvr, *result.spatialMotion,reference);

                        const auto mvd0=readInterMvd(adaptive, bypass);
                        const auto mvd1=readInterMvd(adaptive, bypass);
                        leaf.motionDerivations={{mvp[0],mvd0,amvrShift},{mvp[1],mvd1,amvrShift}};

                        const int mv0x=std::clamp(mvp[0].x + (mvd0.x << amvrShift), -131072, 131071);
                        const int mv0y=std::clamp(mvp[0].y + (mvd0.y << amvrShift), -131072, 131071);
                        const int mv1x=std::clamp(mvp[1].x + (mvd1.x << amvrShift), -131072, 131071);
                        const int mv1y=std::clamp(mvp[1].y + (mvd1.y << amvrShift), -131072, 131071);

                        const std::array<MotionVector,3> controls{
                            MotionVector{mv0x, mv0y},
                            MotionVector{mv1x, mv1y},
                            MotionVector{0, 0}
                        };

                        leaf.affine=AffineMotion{2, int(refIdx), -1, controls, {}};
                        leaf.prediction=predictAffinePBlock(node, 2, controls, *reference, refIdx, 0, 4);
                        for(auto& regions:leaf.prediction.regions)for(auto& region:regions)region.referenceIndex=refIdx;
                        leaf.motion.widthInScu=node.width/4;
                        leaf.motion.heightInScu=node.height/4;
                        for(const auto& mv:affineSubblockField(node, *leaf.affine, 0, 4)) {
                            MotionSample m;
                            m.refIndex[0]=int(refIdx);
                            m.refIndex[1]=-1;
                            m.mv[0]={roundMotion(mv.x, 2), roundMotion(mv.y, 2)};
                            m.mv[1]={0, 0};
                            leaf.motion.samples.push_back(m);
                        }
                    } else { // picture.codingType == 3 (B slice)
                        unsigned interDir = 0;
                        const unsigned area = node.width * node.height;
                        if (area < 64) {
                            adaptive(71, "inter_dir_small");
                            interDir = adaptive(70, "inter_dir_l1") ? 1 : 0;
                        } else {
                            if (adaptive(69, "inter_dir_bi")) {
                                interDir = 2; // PRED_BI
                            } else {
                                interDir = adaptive(70, "inter_dir_l1") ? 1 : 0;
                            }
                        }

                        int refIdx0 = -1, refIdx1 = -1;
                        std::array<MotionVector, 3> controls0{}, controls1{};

                        if (interDir == 0 || interDir == 2) {
                            const unsigned numRef0 = picture.activeReferences[0] ? picture.activeReferences[0] : 1u;
                            refIdx0 = int(readInterRefIdx(adaptive, numRef0));
                            const auto mvp0 = deriveAffineInterMvp(node, 0, refIdx0, amvr, *result.spatialMotion, reference);
                            const auto mvd0 = readInterMvd(adaptive, bypass);
                            const auto mvd1 = readInterMvd(adaptive, bypass);
                            leaf.motionDerivations.push_back({mvp0[0], mvd0, amvrShift});
                            leaf.motionDerivations.push_back({mvp0[1], mvd1, amvrShift});
                            const int mv0x = std::clamp(mvp0[0].x + (mvd0.x << amvrShift), -131072, 131071);
                            const int mv0y = std::clamp(mvp0[0].y + (mvd0.y << amvrShift), -131072, 131071);
                            const int mv1x = std::clamp(mvp0[1].x + (mvd1.x << amvrShift), -131072, 131071);
                            const int mv1y = std::clamp(mvp0[1].y + (mvd1.y << amvrShift), -131072, 131071);
                            controls0 = {MotionVector{mv0x, mv0y}, MotionVector{mv1x, mv1y}, {}};
                        }

                        if (interDir == 1 || interDir == 2) {
                            const unsigned numRef1 = picture.activeReferences[1] ? picture.activeReferences[1] : 1u;
                            refIdx1 = int(readInterRefIdx(adaptive, numRef1));
                            const auto mvp1 = deriveAffineInterMvp(node, 1, refIdx1, amvr, *result.spatialMotion, reference);
                            const auto mvd0 = readInterMvd(adaptive, bypass);
                            const auto mvd1 = readInterMvd(adaptive, bypass);
                            leaf.motionDerivations.push_back({mvp1[0], mvd0, amvrShift});
                            leaf.motionDerivations.push_back({mvp1[1], mvd1, amvrShift});
                            const int mv0x = std::clamp(mvp1[0].x + (mvd0.x << amvrShift), -131072, 131071);
                            const int mv0y = std::clamp(mvp1[0].y + (mvd0.y << amvrShift), -131072, 131071);
                            const int mv1x = std::clamp(mvp1[1].x + (mvd1.x << amvrShift), -131072, 131071);
                            const int mv1y = std::clamp(mvp1[1].y + (mvd1.y << amvrShift), -131072, 131071);
                            controls1 = {MotionVector{mv0x, mv0y}, MotionVector{mv1x, mv1y}, {}};
                        }

                        leaf.motion.widthInScu = node.width / 4;
                        leaf.motion.heightInScu = node.height / 4;
                        if (interDir == 2) {
                            leaf.bgc=readBgcParameters(enabled("bgc_enable_flag"),picture.codingType,node,true,adaptive);
                            leaf.affine = AffineMotion{2, refIdx0, refIdx1, controls0, controls1};
                            leaf.prediction = predictBiAffineBlock(node, 2, controls0, unsigned(refIdx0), controls1, unsigned(refIdx1), *reference, 8,
                                leaf.bgc.enabled?std::optional<unsigned>(leaf.bgc.index):std::nullopt);
                            const auto field0 = affineSubblockField(node, *leaf.affine, 0, 8);
                            const auto field1 = affineSubblockField(node, *leaf.affine, 1, 8);
                            for (std::size_t i = 0; i < field0.size(); ++i) {
                                MotionSample m;
                                m.refIndex[0] = refIdx0;
                                m.refIndex[1] = refIdx1;
                                m.mv[0] = {roundMotion(field0[i].x, 2), roundMotion(field0[i].y, 2)};
                                m.mv[1] = {roundMotion(field1[i].x, 2), roundMotion(field1[i].y, 2)};
                                leaf.motion.samples.push_back(m);
                            }
                        } else if (interDir == 0) {
                            leaf.affine = AffineMotion{2, refIdx0, -1, controls0, {}};
                            leaf.prediction = predictAffinePBlock(node, 2, controls0, *reference, unsigned(refIdx0), 0, 4);
                            for (auto& regions : leaf.prediction.regions) for (auto& region : regions) region.referenceIndex = unsigned(refIdx0);
                            for (const auto& mv : affineSubblockField(node, *leaf.affine, 0, 4)) {
                                MotionSample m;
                                m.refIndex[0] = refIdx0;
                                m.refIndex[1] = -1;
                                m.mv[0] = {roundMotion(mv.x, 2), roundMotion(mv.y, 2)};
                                m.mv[1] = {0, 0};
                                leaf.motion.samples.push_back(m);
                            }
                        } else {
                            leaf.affine = AffineMotion{2, -1, refIdx1, {}, controls1};
                            leaf.prediction = predictAffinePBlock(node, 2, controls1, *reference, unsigned(refIdx1), 1, 4);
                            for (auto& regions : leaf.prediction.regions) for (auto& region : regions) region.referenceIndex = unsigned(refIdx1);
                            for (const auto& mv : affineSubblockField(node, *leaf.affine, 1, 4)) {
                                MotionSample m;
                                m.refIndex[0] = -1;
                                m.refIndex[1] = refIdx1;
                                m.mv[0] = {0, 0};
                                m.mv[1] = {roundMotion(mv.x, 2), roundMotion(mv.y, 2)};
                                leaf.motion.samples.push_back(m);
                            }
                        }
                    }
                    leaf.reconstruction=leaf.prediction;
                } else {
                    const unsigned amvr=readInterAmvr(adaptive, enabled("amvr_enable_flag"));
                    if(picture.codingType==2) {
                        const unsigned numRef=picture.activeReferences[0]?picture.activeReferences[0]:1u;
                        const unsigned refIdx=readInterRefIdx(adaptive, numRef);
                        const auto mvd=readInterMvd(adaptive, bypass);
                        OrdinaryMvpDerivation spatial;
                        const auto mvp=deriveInterMvp(node, 0, int(refIdx), amvr, *result.spatialMotion,reference,&spatial);
                        leaf.motionDerivations={{mvp,mvd,amvr,std::move(spatial)}};
                        const int mvx=std::clamp(mvp.x+(mvd.x<<amvr), -32768, 32767);
                        const int mvy=std::clamp(mvp.y+(mvd.y<<amvr), -32768, 32767);
                        const MotionVector mv{mvx, mvy};

                        leaf.prediction=predictOrdinaryInterBlock(node, mv, *reference, refIdx, 0);
                        leaf.motion.widthInScu=node.width/4;
                        leaf.motion.heightInScu=node.height/4;
                        MotionSample sample;
                        sample.refIndex[0]=int(refIdx);
                        sample.refIndex[1]=-1;
                        sample.mv[0]=mv;
                        sample.mv[1]={0, 0};
                        leaf.motion.samples.assign(std::size_t(leaf.motion.widthInScu)*leaf.motion.heightInScu, sample);
                        leaf.reconstruction=leaf.prediction;
                    } else { // picture.codingType == 3 (B slice)
                        unsigned interDir = 0;
                        const unsigned area = node.width * node.height;
                        if (area < 64) {
                            adaptive(71, "inter_dir_small");
                            interDir = adaptive(70, "inter_dir_l1") ? 1 : 0;
                        } else {
                            if (adaptive(69, "inter_dir_bi")) {
                                interDir = 2; // PRED_BI
                            } else {
                                interDir = adaptive(70, "inter_dir_l1") ? 1 : 0;
                            }
                        }

                        bool smvdFlag = false;
                        const bool smvdCondition = enabled("smvd_enable_flag") && (interDir == 2) &&
                            reference->currentDistance && !reference->referenceDistances.empty() && !reference->referenceDistances1.empty() &&
                            reference->referenceDistances[0] && reference->referenceDistances1[0] &&
                            (*reference->currentDistance - *reference->referenceDistances[0] == *reference->referenceDistances1[0] - *reference->currentDistance);
                        if (smvdCondition) {
                            smvdFlag = adaptive(449, "smvd_flag");
                        }

                        int refIdx0 = -1, refIdx1 = -1;
                        MotionVector mv0{0, 0}, mv1{0, 0};
                        MotionVector mvd0{0, 0};

                        if (interDir == 0 || interDir == 2) {
                            if (smvdFlag) {
                                refIdx0 = 0;
                            } else {
                                const unsigned numRef0 = picture.activeReferences[0] ? picture.activeReferences[0] : 1u;
                                refIdx0 = int(readInterRefIdx(adaptive, numRef0));
                            }
                            OrdinaryMvpDerivation spatial;
                            const auto mvp0 = deriveInterMvp(node, 0, refIdx0, amvr, *result.spatialMotion, reference,&spatial);
                            mvd0 = readInterMvd(adaptive, bypass);
                            leaf.motionDerivations.push_back({mvp0, mvd0, amvr,std::move(spatial)});
                            const int mv0x = std::clamp(mvp0.x + (mvd0.x << amvr), -32768, 32767);
                            const int mv0y = std::clamp(mvp0.y + (mvd0.y << amvr), -32768, 32767);
                            mv0 = {mv0x, mv0y};
                        }

                        if (interDir == 1 || interDir == 2) {
                            if (smvdFlag) {
                                refIdx1 = 0;
                                OrdinaryMvpDerivation spatial;
                                const auto mvp1 = deriveInterMvp(node, 1, refIdx1, amvr, *result.spatialMotion, reference,&spatial);
                                const MotionVector mvd1{-mvd0.x, -mvd0.y};
                                leaf.motionDerivations.push_back({mvp1, mvd1, amvr,std::move(spatial)});
                                const int mv1x = std::clamp(mvp1.x + (mvd1.x << amvr), -32768, 32767);
                                const int mv1y = std::clamp(mvp1.y + (mvd1.y << amvr), -32768, 32767);
                                mv1 = {mv1x, mv1y};
                            } else {
                                const unsigned numRef1 = picture.activeReferences[1] ? picture.activeReferences[1] : 1u;
                                refIdx1 = int(readInterRefIdx(adaptive, numRef1));
                                OrdinaryMvpDerivation spatial;
                                const auto mvp1 = deriveInterMvp(node, 1, refIdx1, amvr, *result.spatialMotion, reference,&spatial);
                                const auto mvd1 = readInterMvd(adaptive, bypass);
                                leaf.motionDerivations.push_back({mvp1, mvd1, amvr,std::move(spatial)});
                                const int mv1x = std::clamp(mvp1.x + (mvd1.x << amvr), -32768, 32767);
                                const int mv1y = std::clamp(mvp1.y + (mvd1.y << amvr), -32768, 32767);
                                mv1 = {mv1x, mv1y};
                            }
                        }

                        leaf.motion.widthInScu = node.width / 4;
                        leaf.motion.heightInScu = node.height / 4;
                        MotionSample sample;
                        sample.refIndex[0] = refIdx0;
                        sample.refIndex[1] = refIdx1;
                        sample.mv[0] = mv0;
                        sample.mv[1] = mv1;
                        leaf.motion.samples.assign(std::size_t(leaf.motion.widthInScu) * leaf.motion.heightInScu, sample);

                        if (interDir == 2) {
                            leaf.bgc=readBgcParameters(enabled("bgc_enable_flag"),picture.codingType,node,true,adaptive);
                            leaf.prediction = predictBiInterBlock(node, mv0, unsigned(refIdx0), mv1, unsigned(refIdx1), *reference,
                                leaf.bgc.enabled?std::optional<unsigned>(leaf.bgc.index):std::nullopt);
                        } else if (interDir == 0) {
                            leaf.prediction = predictOrdinaryInterBlock(node, mv0, *reference, unsigned(refIdx0), 0);
                        } else {
                            leaf.prediction = predictOrdinaryInterBlock(node, mv1, *reference, unsigned(refIdx1), 1);
                        }
                        leaf.reconstruction = leaf.prediction;
                    }
                }

                leaf.prediction.lumaOnly=lumaOnly;
                leaf.reconstruction.lumaOnly=lumaOnly;
                for(auto& sample:leaf.motion.samples)sample.bgcIndex=leaf.prediction.bgcIndex;
                if(leaf.affine)leaf.affine->bgcIndex=leaf.prediction.bgcIndex;
                decodeResidual(false, 0, 0);
                if (!mosaicPass && (!privacyMap || !privacyMap->level(node.x,node.y)) && !affine && !leaf.motion.samples.empty()) {
                    hmvpTable.update(leaf.motion.samples[0]);
                }
            } else {
                leaf.tools=readSkipToolPrefix(sequence,picture,node,adaptive,neighbors);
                const auto& tools=leaf.tools;
                if(std::getenv("SQA_TOOL_DUMP"))
                    std::cerr<<"TOOLS doi="<<picture.doi<<" x="<<node.x<<" y="<<node.y<<" w="<<node.width<<" h="<<node.height
                        <<" cls="<<int(predictionClass)<<" rcm="<<tools.rcm<<" aff="<<tools.affine<<" affU="<<tools.affineUmve
                        <<" etm="<<tools.etmvp<<" awp="<<tools.awp<<" umve="<<tools.umve<<"\n";
                const bool ordinary=!tools.affine && !tools.awp && !tools.etmvp && !tools.umve && !tools.rcm;
                unsigned interPfFlag=0;
                if(predictionClass==PredictionClass::Direct && (ordinary || tools.umve) && enabled("inter_pf_enable_flag") && node.width*node.height>=64 && node.width<=64 && node.height<=64) {
                    if(adaptive(52,"inter_pf_flag")) {
                        interPfFlag=1+(adaptive(53,"inter_pf_index")?1:0);
                    }
                }
                unsigned interPcFlag = 0;
                bool skipPc = false;
                for (const auto& f : picture.syntax.fields) if (f.name == "picture_inter_pc_skip_flag") skipPc = f.value != 0;
                if ((ordinary || tools.umve) && enabled("inter_pc_enable_flag") && !interPfFlag && node.width * node.height >= 64 && node.width <= 128 && node.height <= 128 && (predictionClass == PredictionClass::Direct || skipPc)) {
                    if (adaptive(54, "inter_pc_flag")) {
                        interPcFlag = 1;
                        if (!adaptive(55, "inter_pc_index")) {
                            interPcFlag = 2;
                            if (!adaptive(56, "inter_pc_index")) {
                                interPcFlag = 3;
                            }
                        }
                    }
                }
                // A known intra reference has no temporal motion. A missing provider
                // for an inter reference must not silently become an intra reference.
                ScaledTemporalMotionPlane intraTemporal(picture.width,picture.height);
                const auto* temporal=temporalMotion?temporalMotion:(reference->intraPicture?&intraTemporal:nullptr);
                if(!temporal)throw std::runtime_error("Temporally scaled reference motion is unavailable");
                std::optional<MotionSample> colocated;
                const auto [cx,cy]=etmvpColocatedScu((node.x+(tools.affine?node.width-1:0))/4,(node.y+(tools.affine?node.height-1:0))/4,temporal->widthInScu(),temporal->heightInScu());
                colocated=temporal->at(cx,cy);
                bool tmvp=enabled("tmvp_enable_flag");for(const auto& f:picture.syntax.fields)if(f.name=="picture_tmvp_enable_flag")tmvp=f.value!=0;
                if(!tmvp)colocated.reset();
                bool isMvap = false, isSubTmvp = false;
                if(tools.rcm) {
                    const auto prec = sequence.tools.contains("rcm_mv_precision_type") ? sequence.tools.at("rcm_mv_precision_type") : 0;
                    MotionSample sample;
                    leaf.prediction = predictRcmBlock(node,picture.rcm,tools.rcmIdx,picture.codingType==3,prec,*reference,sample);
                    leaf.motion.widthInScu = node.width / 4;
                    leaf.motion.heightInScu = node.height / 4;
                    leaf.motion.samples.assign(std::size_t(leaf.motion.widthInScu) * leaf.motion.heightInScu, sample);
                    // dec.c updates HMVP from the quarter-pel motion map for
                    // public RCM CUs too; HP MC coordinates are not HMVP MVs.
                    auto& update=leaf.rcmHmvpUpdate.emplace();update.capacity=hmvpTable.capacity;
                    update.input=sample;update.before=hmvpTable.table;
                    update.applied=hmvpTable.capacity && !mosaicPass && (!privacyMap || !privacyMap->level(node.x,node.y));
                    if(update.applied)hmvpTable.update(sample);
                    update.after=hmvpTable.table;
                }else if(tools.affine){
                    leaf.affine=readAffineMotion(node,1u<<sequence.lcuLog2,tools.affineUmve,*result.spatialMotion,colocated,adaptive,bypass,&leaf.affineCandidateIndex,&leaf.affineCandidates);
                    if(std::getenv("SQA_AFF_DUMP")) {
                        const auto& a=*leaf.affine;
                        std::cerr<<"AFF doi="<<picture.doi<<" x="<<node.x<<" y="<<node.y
                            <<" w="<<node.width<<" h="<<node.height<<" idx="<<leaf.affineCandidateIndex
                            <<" v="<<a.vertices<<" r0="<<a.referenceIndex<<" r1="<<a.referenceIndex1
                            <<" c0="<<a.controls[0].x<<","<<a.controls[0].y
                            <<" c1="<<a.controls[1].x<<","<<a.controls[1].y
                            <<" c2="<<a.controls[2].x<<","<<a.controls[2].y
                            <<" src="<<a.candidateSourceKind<<":"<<a.candidateSourceIndex<<"\n";
                        for(std::size_t ci=0;ci<leaf.affineCandidates.size();++ci) {
                            const auto& c=leaf.affineCandidates[ci];
                            std::cerr<<"  cand"<<ci<<" v="<<c.vertices
                                <<" r0="<<c.referenceIndex<<" r1="<<c.referenceIndex1
                                <<" c0="<<c.controls[0].x<<","<<c.controls[0].y
                                <<" c1="<<c.controls[1].x<<","<<c.controls[1].y
                                <<" c2="<<c.controls[2].x<<","<<c.controls[2].y
                                <<" src="<<c.candidateSourceKind<<":"<<c.candidateSourceIndex<<"\n";
                        }
                    }
                    const bool bi = leaf.affine->referenceIndex >= 0 && leaf.affine->referenceIndex1 >= 0;
                    leaf.motion.widthInScu=node.width/4;leaf.motion.heightInScu=node.height/4;
                    if(bi) {
                        leaf.prediction=predictBiAffineBlock(node,leaf.affine->vertices,leaf.affine->controls,unsigned(leaf.affine->referenceIndex),leaf.affine->controls1,unsigned(leaf.affine->referenceIndex1),*reference,8,
                            interPcFlag?std::nullopt:leaf.affine->bgcIndex);
                        const auto field0=affineSubblockField(node,*leaf.affine,0,8);
                        const auto field1=affineSubblockField(node,*leaf.affine,1,8);
                        for(std::size_t i=0;i<field0.size();++i){
                            MotionSample m;
                            m.refIndex[0]=leaf.affine->referenceIndex;
                            m.refIndex[1]=leaf.affine->referenceIndex1;
                            m.mv[0]={roundMotion(field0[i].x,2),roundMotion(field0[i].y,2)};
                            m.mv[1]={roundMotion(field1[i].x,2),roundMotion(field1[i].y,2)};
                            leaf.motion.samples.push_back(m);
                        }
                    } else if(leaf.affine->referenceIndex >= 0) {
                        leaf.prediction=predictAffinePBlock(node,leaf.affine->vertices,leaf.affine->controls,*reference,unsigned(leaf.affine->referenceIndex),0,4);
                        for(auto& regions:leaf.prediction.regions)for(auto& region:regions)region.referenceIndex=unsigned(leaf.affine->referenceIndex);
                        for(const auto& mv:affineSubblockField(node,*leaf.affine,0,4)){
                            MotionSample m;
                            m.refIndex[0]=leaf.affine->referenceIndex;
                            m.refIndex[1]=-1;
                            m.mv[0]={roundMotion(mv.x,2),roundMotion(mv.y,2)};
                            m.mv[1]={0,0};
                            leaf.motion.samples.push_back(m);
                        }
                    } else {
                        leaf.prediction=predictAffinePBlock(node,leaf.affine->vertices,leaf.affine->controls1,*reference,unsigned(leaf.affine->referenceIndex1),1,4);
                        for(auto& regions:leaf.prediction.regions)for(auto& region:regions)region.referenceIndex=unsigned(leaf.affine->referenceIndex1);
                        for(const auto& mv:affineSubblockField(node,*leaf.affine,1,4)){
                            MotionSample m;
                            m.refIndex[0]=-1;
                            m.refIndex[1]=leaf.affine->referenceIndex1;
                            m.mv[0]={0,0};
                            m.mv[1]={roundMotion(mv.x,2),roundMotion(mv.y,2)};
                            leaf.motion.samples.push_back(m);
                        }
                    }
                }else if(tools.etmvp){
                    const auto candidate=readEtmvpCandidate(adaptive);
                    auto left=result.spatialMotion->at(int(node.x)-1,int(node.y+node.height)-1);
                    if(left && left->valid(0) && left->refIndex[0]!=0){left->mv[0]=reference->spatialMotionForReference(left->mv[0],left->refIndex[0],0);left->refIndex[0]=0;}
                    const auto firstStage=deriveEtmvpFirstStageFromScaledLeft(picture.codingType,left);
                    leaf.motion=deriveEtmvpMotionField(picture.codingType,node,picture.width,picture.height,1u<<sequence.lcuLog2,candidate,firstStage,*temporal);
                    leaf.prediction=predictEtmvpPBlock(node,leaf.motion,*reference);
                }else if(tools.awp){
                    const bool isPSlice = (picture.codingType == 2);
                    const bool awpMvrEnabled = enabled("awp_enable_flag");
                    const auto awp=readAwpSyntax(node.width,node.height,isPSlice,awpMvrEnabled,adaptive,bypass);
                    const auto [acx, acy] = awpColocatedScu(node.x/4, node.y/4, node.width/4, node.height/4,
                                                           temporal->widthInScu(), temporal->heightInScu(),
                                                           (1u << sequence.lcuLog2) / 4);
                    // P-slice AWP uses get_col_mv_from_list0 (colocated L0 only);
                    // a colocated L1-only block yields a zero candidate, not the
                    // extended fallback. B-slice AWP uses get_col_mv_ext, which
                    // does accept colocated L1.
                    auto awpColocated = tmvp ? (isPSlice ? temporal->at(acx, acy)
                                                         : temporal->atExtended(acx, acy))
                                             : std::nullopt;
                    if(!isPSlice && (!awpColocated || !awpColocated->anyReference())) {
                        // B-AWP uses the same spatial default temporal slot as
                        // ordinary B TMVP when the colocated owner is intra.
                        MotionSample fallback;fallback.refIndex={0,0};
                        fallback.mv[0]=deriveInterMvp(node,0,0,0,*result.spatialMotion,reference);
                        fallback.mv[1]=deriveInterMvp(node,1,0,0,*result.spatialMotion,reference);
                        awpColocated=fallback;
                    }
                    std::vector<unsigned> awpOrigins;
                    const auto awpCands=deriveAwpBaseCandidates(node,*result.spatialMotion,awpColocated,picture.width,picture.height,reference,&awpOrigins);

                    const std::size_t awpIdx0=(awp.cand0<awpCands.size())?awp.cand0:0;
                    const std::size_t awpIdx1=(awp.cand1<awpCands.size())?awp.cand1:0;
                    MotionSample cand0=awpCands[awpIdx0];
                    MotionSample cand1=awpCands[awpIdx1];
                    if (awp.mvrFlag0) cand0 = applyAwpMvr(cand0, awp.mvrIdx0);
                    if (awp.mvrFlag1) cand1 = applyAwpMvr(cand1, awp.mvrIdx1);
                    leaf.awpCandidates[0]={unsigned(awpIdx0),
                        awpIdx0<awpOrigins.size()?awpOrigins[awpIdx0]:0u,
                        awp.mvrFlag0,awp.mvrIdx0,cand0};
                    leaf.awpCandidates[1]={unsigned(awpIdx1),
                        awpIdx1<awpOrigins.size()?awpOrigins[awpIdx1]:0u,
                        awp.mvrFlag1,awp.mvrIdx1,cand1};
                    const bool awpRefine=parameters && parameters->tools.contains("picture_awp_refine_index") && parameters->tools.at("picture_awp_refine_index");
                    if(std::getenv("SQA_AWP_DUMP")) {
                        std::cerr<<"AWP doi="<<picture.doi<<" x="<<node.x<<" y="<<node.y
                            <<" w="<<node.width<<" h="<<node.height<<" idx="<<awp.index
                            <<" c0="<<awp.cand0<<" c1="<<awp.cand1
                            <<" mvr0="<<awp.mvrFlag0<<":"<<awp.mvrIdx0
                            <<" mvr1="<<awp.mvrFlag1<<":"<<awp.mvrIdx1
                            <<" refine="<<awpRefine
                            <<" tmvp="<<tmvp<<" col=("<<acx<<","<<acy<<")"
                            <<" plane="<<(temporal->at(acx,acy)?temporal->at(acx,acy)->mv[0].x:-999)<<","<<(temporal->at(acx,acy)?temporal->at(acx,acy)->mv[0].y:-999)
                            <<"/r"<<(temporal->at(acx,acy)?temporal->at(acx,acy)->refIndex[0]:-9)
                            <<" colmv="<<(awpColocated?awpColocated->mv[0].x:-999)<<","<<(awpColocated?awpColocated->mv[0].y:-999)
                            <<"/"<<(awpColocated?awpColocated->mv[1].x:-999)<<","<<(awpColocated?awpColocated->mv[1].y:-999)
                            <<" colref="<<(awpColocated?awpColocated->refIndex[0]:-9)<<","<<(awpColocated?awpColocated->refIndex[1]:-9)
                            <<" m0="<<cand0.mv[0].x<<","<<cand0.mv[0].y<<"/r"<<cand0.refIndex[0]
                            <<" m1="<<cand1.mv[0].x<<","<<cand1.mv[0].y<<"/r"<<cand1.refIndex[0]<<"\n";
                    }
                    leaf.prediction=predictAwpPBlock(node,cand0,cand1,awp.index,isPSlice,*reference,awpRefine);
                    leaf.motion=deriveAwpMotionField(node,cand0,cand1,awp.index,isPSlice);
                }else if(tools.umve){
                    bool umveSetFlag = false;
                    for (const auto& f : picture.syntax.fields) if (f.name == "picture_umve_step_set_index") umveSetFlag = f.value != 0;
                    const unsigned baseIdx=adaptive(61,"umve_base_idx")?0:1;
                    unsigned stepIdx=0;
                    if (!umveSetFlag) {
                        if(!adaptive(62,"umve_step_idx")){
                            stepIdx=1;
                            while(stepIdx<4 && !bypass("umve_step_index"))++stepIdx;
                        }
                    } else {
                        if (adaptive(62, "umve_step_idx")) {
                            if (bypass("umve_step_index")) {
                                if (bypass("umve_step_index")) {
                                    stepIdx = bypass("umve_step_index") ? 7 : 6;
                                } else {
                                    stepIdx = 5;
                                }
                            } else {
                                stepIdx = 4;
                            }
                        } else {
                            if (bypass("umve_step_index")) {
                                stepIdx = bypass("umve_step_index") ? 2 : 3;
                            } else {
                                stepIdx = bypass("umve_step_index") ? 1 : 0;
                            }
                        }
                    }
                    unsigned dirIdx=0;
                    if(adaptive(63,"umve_dir_index")){
                        dirIdx=2+(adaptive(64,"umve_dir_index")?1:0);
                    }else{
                        dirIdx=(adaptive(64,"umve_dir_index")?1:0);
                    }
                    auto umveTemporal=colocated;
                    if(picture.codingType==3 && (!umveTemporal || !umveTemporal->anyReference())) {
                        // dec_util.c derives both default spatial MVPs when a
                        // B picture's colocated block is intra/unavailable.
                        // UMVE must receive this temporal-slot candidate, not
                        // the helper's final L0-only zero padding candidate.
                        MotionSample fallback;fallback.refIndex={0,0};
                        fallback.mv[0]=deriveInterMvp(node,0,0,0,*result.spatialMotion,reference);
                        fallback.mv[1]=deriveInterMvp(node,1,0,0,*result.spatialMotion,reference);
                        umveTemporal=fallback;
                    }
                    const auto umveCands=deriveUmveBaseCandidates(node,*result.spatialMotion,umveTemporal);
                    decltype(leaf)::UmveParameters umveParams;
                    umveParams.setFlag=umveSetFlag;
                    umveParams.baseIndex=baseIdx;
                    umveParams.stepIndex=stepIdx;
                    umveParams.directionIndex=dirIdx;
                    umveParams.baseCandidateCount=unsigned(std::min<std::size_t>(umveCands.size(),2));
                    for(unsigned bi=0;bi<umveParams.baseCandidateCount;++bi)umveParams.baseCandidates[bi]=umveCands[bi];
                    leaf.umve=umveParams;
                    MotionSample motion=(baseIdx<umveCands.size())?umveCands[baseIdx]:umveCands[0];
                    if(std::getenv("SQA_UMVE_DUMP")) {
                        std::cerr<<"UMVE doi="<<picture.doi<<" x="<<node.x<<" y="<<node.y<<" w="<<node.width<<" h="<<node.height
                            <<" base="<<baseIdx<<" step="<<stepIdx<<" dir="<<dirIdx<<" set="<<umveSetFlag
                            <<" temp="<<(umveTemporal?(std::to_string(umveTemporal->refIndex[0])+"/"+std::to_string(umveTemporal->mv[0].x)+","+std::to_string(umveTemporal->mv[0].y)):std::string("none"));
                        for(std::size_t ci=0;ci<umveCands.size();++ci)
                            std::cerr<<"  b"<<ci<<" r0="<<umveCands[ci].refIndex[0]<<" r1="<<umveCands[ci].refIndex[1]
                                <<" mv0="<<umveCands[ci].mv[0].x<<","<<umveCands[ci].mv[0].y
                                <<" mv1="<<umveCands[ci].mv[1].x<<","<<umveCands[ci].mv[1].y;
                        std::cerr<<"\n";
                    }
                    const int stepVal=(1<<stepIdx);
                    if (motion.refIndex[0] >= 0 && motion.refIndex[1] >= 0) {
                        int ref_mvd0 = stepVal;
                        int ref_mvd1 = stepVal;
                        int list0_weight = 1 << 14, list1_weight = 1 << 14;
                        int list0_sign = 1, list1_sign = 1;
                        if (reference->currentDistance &&
                            unsigned(motion.refIndex[0]) < reference->referenceDistances.size() &&
                            unsigned(motion.refIndex[1]) < reference->referenceDistances1.size() &&
                            reference->referenceDistances[motion.refIndex[0]] &&
                            reference->referenceDistances1[motion.refIndex[1]]) {
                            const int curDist = int(*reference->currentDistance);
                            const int refDist0 = int(*reference->referenceDistances[motion.refIndex[0]]);
                            const int refDist1 = int(*reference->referenceDistances1[motion.refIndex[1]]);
                            const int diff0 = curDist - refDist0;
                            const int diff1 = curDist - refDist1;
                            if (std::abs(diff1) >= std::abs(diff0)) {
                                list0_weight = (1 << 14) / std::abs(diff1) * std::abs(diff0);
                                if (diff1 * diff0 < 0) list0_sign = -1;
                            } else {
                                list1_weight = (1 << 14) / std::abs(diff0) * std::abs(diff1);
                                if (diff1 * diff0 < 0) list1_sign = -1;
                            }
                        }
                        ref_mvd0 = (list0_weight * ref_mvd0 + (1 << 13)) >> 14;
                        ref_mvd1 = (list1_weight * ref_mvd1 + (1 << 13)) >> 14;
                        ref_mvd0 = std::clamp(list0_sign * ref_mvd0, -(1 << 15), (1 << 15) - 1);
                        ref_mvd1 = std::clamp(list1_sign * ref_mvd1, -(1 << 15), (1 << 15) - 1);

                        int off0X = 0, off0Y = 0, off1X = 0, off1Y = 0;
                        if (dirIdx == 0) { off0X = ref_mvd0; off1X = ref_mvd1; }
                        else if (dirIdx == 1) { off0X = -ref_mvd0; off1X = -ref_mvd1; }
                        else if (dirIdx == 2) { off0Y = ref_mvd0; off1Y = ref_mvd1; }
                        else if (dirIdx == 3) { off0Y = -ref_mvd0; off1Y = -ref_mvd1; }

                        motion.mv[0].x = std::clamp(motion.mv[0].x + off0X, -32768, 32767);
                        motion.mv[0].y = std::clamp(motion.mv[0].y + off0Y, -32768, 32767);
                        motion.mv[1].x = std::clamp(motion.mv[1].x + off1X, -32768, 32767);
                        motion.mv[1].y = std::clamp(motion.mv[1].y + off1Y, -32768, 32767);
                    } else if (motion.refIndex[0] >= 0) {
                        if(dirIdx==0)motion.mv[0].x+=stepVal;
                        else if(dirIdx==1)motion.mv[0].x-=stepVal;
                        else if(dirIdx==2)motion.mv[0].y+=stepVal;
                        else if(dirIdx==3)motion.mv[0].y-=stepVal;
                        motion.mv[0].x=std::clamp(motion.mv[0].x,-32768,32767);
                        motion.mv[0].y=std::clamp(motion.mv[0].y,-32768,32767);
                    } else if (motion.refIndex[1] >= 0) {
                        if(dirIdx==0)motion.mv[1].x+=stepVal;
                        else if(dirIdx==1)motion.mv[1].x-=stepVal;
                        else if(dirIdx==2)motion.mv[1].y+=stepVal;
                        else if(dirIdx==3)motion.mv[1].y-=stepVal;
                        motion.mv[1].x=std::clamp(motion.mv[1].x,-32768,32767);
                        motion.mv[1].y=std::clamp(motion.mv[1].y,-32768,32767);
                    }

                    leaf.motion.widthInScu=node.width/4;leaf.motion.heightInScu=node.height/4;
                    leaf.motion.samples.assign(std::size_t(node.width/4)*(node.height/4),motion);
                    if(interPcFlag)motion.bgcIndex.reset();
                    leaf.prediction=predictBlockWithMotion(node,motion,*reference);
                    if (!mosaicPass && (!privacyMap || !privacyMap->level(node.x,node.y)) && !tools.affine && !tools.awp) {
                        hmvpTable.update(motion);
                    }
                }else{
                    unsigned subtype=0;
                    const auto hmvp=sequence.tools.contains("num_of_hmvp_cand")?sequence.tools.at("num_of_hmvp_cand"):0;
                    const unsigned maxSkipNum=(picture.codingType==2?2u:4u)+std::max(enabled("etmvp_mvap_enable_flag")?5u:0u,unsigned(hmvp));
                    unsigned ctxIdx=0;
                    bool symbol=adaptive(39+ctxIdx,"cu_subtype_index");
                    while(!symbol && subtype<maxSkipNum-2){
                        ++ctxIdx;
                        ++subtype;
                        ctxIdx=std::min(ctxIdx,10u);
                        symbol=adaptive(39+ctxIdx,"cu_subtype_index");
                    }
                    if(!symbol)++subtype;
                    if(picture.codingType==2 && subtype>0)subtype+=2;
                    leaf.skipCandidateIndex=subtype;
                    const auto mvapInfo = enabled("etmvp_mvap_enable_flag")
                        ? deriveMvapInfo(node, *result.spatialMotion, picture.width, picture.height)
                        : MvapCandidateInfo{};

                    const auto skipCandidates=deriveSkipCandidates(node,*result.spatialMotion,colocated,hmvpTable,hmvp,mvapInfo,picture.codingType==2,reference,enabled("sbtmvp_enable_flag"));

                    // Diagnostic only: dump the derived merge candidate list.
                    if(std::getenv("SQA_SKIP_DUMP")) {
                        std::cerr<<"SKIPC doi="<<picture.doi<<" x="<<node.x<<" y="<<node.y
                            <<" w="<<node.width<<" h="<<node.height<<" idx="<<subtype
                            <<" n="<<skipCandidates.size()<<" hmvp="<<hmvpTable.table.size()
                            <<" mvap="<<mvapInfo.validModes.size()<<" mvapEn="<<mvapInfo.enabled<<"\n";
                        for(std::size_t ci=0;ci<skipCandidates.size();++ci) {
                            const auto& c=skipCandidates[ci];
                            std::cerr<<"  c"<<ci<<" r0="<<c.refIndex[0]<<" r1="<<c.refIndex[1]
                                <<" mv0="<<c.mv[0].x<<","<<c.mv[0].y
                                <<" mv1="<<c.mv[1].x<<","<<c.mv[1].y<<"\n";
                        }
                    }

                    isSubTmvp = (subtype == 0 && enabled("sbtmvp_enable_flag") && tmvp && node.width >= 16 && node.height >= 16);
                    isMvap = (subtype >= 4 && subtype < 4 + mvapInfo.validModes.size());
                    if (isMvap) {
                        const int mvapMode = mvapInfo.validModes[subtype - 4];
                        leaf.motion.widthInScu = node.width / 4;
                        leaf.motion.heightInScu = node.height / 4;
                        leaf.motion.samples.resize(std::size_t(leaf.motion.widthInScu) * leaf.motion.heightInScu);
                        for (int h = 0; h < leaf.motion.heightInScu; ++h) {
                            for (int w = 0; w < leaf.motion.widthInScu; ++w) {
                                leaf.motion.samples[w + h * leaf.motion.widthInScu] = getMvapSubblockMotion(
                                    leaf.motion.widthInScu, leaf.motion.heightInScu, mvapMode, w, h, mvapInfo.neighborMotions);
                            }
                        }

                        leaf.prediction.width = node.width;
                        leaf.prediction.height = node.height;
                        leaf.prediction.y.resize(std::size_t(node.width) * node.height);
                        leaf.prediction.u.resize(std::size_t(node.width / 2) * (node.height / 2));
                        leaf.prediction.v.resize(leaf.prediction.u.size());

                        for (unsigned sy = 0; sy < node.height; sy += 8) {
                            for (unsigned sx = 0; sx < node.width; sx += 8) {
                                const unsigned bw = std::min(8u, node.width - sx);
                                const unsigned bh = std::min(8u, node.height - sy);
                                const auto& m = leaf.motion.samples[(sx / 4) + (sy / 4) * leaf.motion.widthInScu];
                                predictSubblockWithMotion(*reference, m, node.x, node.y, node.width, sx, sy, bw, bh, leaf.prediction);
                            }
                        }
                    } else if (isSubTmvp) {
                        leaf.motion=deriveSubTmvpPField(node,*temporal,skipCandidates[0]);
                        leaf.prediction=predictEtmvpPBlock(node,leaf.motion,*reference);
                    } else {
                        MotionSample motion=(subtype<skipCandidates.size())?skipCandidates[subtype]:(skipCandidates.empty()?MotionSample{}:skipCandidates.back());
                        if(interPcFlag)motion.bgcIndex.reset();
                        leaf.motion.widthInScu=node.width/4;leaf.motion.heightInScu=node.height/4;
                        leaf.motion.samples.assign(std::size_t(node.width/4)*(node.height/4),motion);
                        leaf.prediction=predictBlockWithMotion(node,motion,*reference);
                    }

                    const bool subBlock = isSubTmvp || tools.etmvp || isMvap;
                    if (!mosaicPass && (!privacyMap || !privacyMap->level(node.x,node.y)) && !tools.affine && !tools.awp && !subBlock) {
                        hmvpTable.update(leaf.motion.samples[0]);
                    }
                }

                leaf.interPredictionFilter=interPfFlag;
                leaf.interPredictionCorrection=interPcFlag;
                leaf.prediction.interPredictionFilter=interPfFlag;
                leaf.prediction.interPredictionCorrection=interPcFlag;
                const int ipcSize = (isMvap || isSubTmvp) ? 8 : 16;
                leaf.prediction.interPredictionCorrectionSize=unsigned(ipcSize);
                leaf.prediction.lumaOnly=lumaOnly;
                if(interPfFlag || interPcFlag) {
                    leaf.prediction.preFilterSamples={leaf.prediction.y,leaf.prediction.u,leaf.prediction.v};
                    leaf.prediction.postFilterBoundary[0]=captureInterPredictionBoundary(result.decodedLuma?&*result.decodedLuma:nullptr,node.x,node.y,node.width,node.height,sequence.bitDepth);
                    leaf.prediction.postFilterBoundary[1]=captureInterPredictionBoundary(result.decodedU?&*result.decodedU:nullptr,node.x/2,node.y/2,node.width/2,node.height/2,sequence.bitDepth);
                    leaf.prediction.postFilterBoundary[2]=captureInterPredictionBoundary(result.decodedV?&*result.decodedV:nullptr,node.x/2,node.y/2,node.width/2,node.height/2,sequence.bitDepth);
                }
                if(interPfFlag) {
                    applyInterPredictionFilter(leaf.prediction.y,result.decodedLuma?&*result.decodedLuma:nullptr,node.x,node.y,node.width,node.height,sequence.bitDepth,interPfFlag);
                    if(!lumaOnly) {
                        applyInterPredictionFilter(leaf.prediction.u,result.decodedU?&*result.decodedU:nullptr,node.x/2,node.y/2,node.width/2,node.height/2,sequence.bitDepth,interPfFlag);
                        applyInterPredictionFilter(leaf.prediction.v,result.decodedV?&*result.decodedV:nullptr,node.x/2,node.y/2,node.width/2,node.height/2,sequence.bitDepth,interPfFlag);
                    }
                }
                if(interPcFlag) {
                    applyInterPredictionCorrection(leaf.prediction.y,result.decodedLuma?&*result.decodedLuma:nullptr,node.x,node.y,node.width,node.height,sequence.bitDepth,interPcFlag,0,ipcSize);
                    if(!lumaOnly) {
                        applyInterPredictionCorrection(leaf.prediction.u,result.decodedU?&*result.decodedU:nullptr,node.x/2,node.y/2,node.width/2,node.height/2,sequence.bitDepth,interPcFlag,1,ipcSize);
                        applyInterPredictionCorrection(leaf.prediction.v,result.decodedV?&*result.decodedV:nullptr,node.x/2,node.y/2,node.width/2,node.height/2,sequence.bitDepth,interPcFlag,2,ipcSize);
                    }
                }
                leaf.sbtmvp=isSubTmvp;
                leaf.mvap=isMvap;

                leaf.reconstruction=leaf.prediction;
                if(predictionClass==PredictionClass::Direct){
                    decodeResidual(true, interPfFlag, interPcFlag);
                } else if(predictionClass==PredictionClass::Skip) {
                    // Skip has no residual syntax. Deferred chroma belongs to
                    // its own owner and must not acquire this leaf's flags.
                    leaf.codedBlockFlags[0]=false;
                    if(!lumaOnly) {
                        leaf.codedBlockFlags[1]=false;
                        leaf.codedBlockFlags[2]=false;
                    }
                }

            }
            if(mosaicPass){mosaicInter=std::move(leaf);return;}
            if(!result.decodedLuma)result.decodedLuma.emplace(picture.width,picture.height,sequence.bitDepth,privacyMap,1);
            result.decodedLuma->publish(node.x,node.y,node.width,node.height,leaf.reconstruction.y);
            if(!lumaOnly) {
                if(!result.decodedU)result.decodedU.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                if(!result.decodedV)result.decodedV.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                result.decodedU->publish(node.x/2,node.y/2,node.width/2,node.height/2,leaf.reconstruction.u);
                result.decodedV->publish(node.x/2,node.y/2,node.width/2,node.height/2,leaf.reconstruction.v);
            }
            for(auto& sample:leaf.motion.samples)sample.bgcIndex=leaf.prediction.bgcIndex;
            if(leaf.affine)leaf.affine->bgcIndex=leaf.prediction.bgcIndex;
            result.spatialMotion->publish({node,leaf.affine,leaf.motion.samples});
            leaf.prediction.privacyReadLevel=privacyMap?privacyMap->readLevel():2;
            result.interLeaves.push_back(std::move(leaf));
        };
        auto consumeMosaic=[&](const CodingNode& node,bool chromaOnly=false){
            if(!privacyMap || sequence.privacyMode!=2 || privacyMap->readLevel()!=1)return;
            finishCuQp();
            engine.selectPrivate(false);privacyMap->select(0);mosaicPass=true;
            if(!chromaOnly)beginCuQp(node);
            MosaicSyntax unit;unit.geometry=node;unit.chromaOnly=chromaOnly;
            unit.lumaOnly=!chromaOnly && result.tree->current().lumaOnly;unit.qp=currentQp;
            const auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
            bool pictureTs=false;for(const auto& field:picture.syntax.fields)if(field.name=="picture_ts_enable_flag")pictureTs=field.value!=0;
            auto pcm=[&](unsigned component,unsigned width,unsigned height){
                const auto before=engine.consumedBits();unit.raw[component]=readIpcmPlaneSamples(width,height,sequence.samplePrecision);
                recordSymbol("pcm_coeff",component,std::nullopt,before,engine.consumedBits());
            };
            auto stopPcm=[&](){
                const auto before=engine.consumedBits();const auto term=engine.stuffing();
                recordSymbol("aec_ipcm_stuffing_bit",unsigned(term),std::nullopt,before,engine.consumedBits());
                if(!term)throw std::runtime_error("Mosaic IPCM termination mismatch");
            };
            if(chromaOnly){
                const MosaicSyntax* luma=nullptr;
                const unsigned x=node.x+node.width-4,y=node.y+node.height-4;
                for(auto it=result.mosaicUnits.rbegin();it!=result.mosaicUnits.rend();++it)
                    if(!it->chromaOnly && x>=it->geometry.x && y>=it->geometry.y && x<it->geometry.x+it->geometry.width && y<it->geometry.y+it->geometry.height){luma=&*it;break;}
                if(!luma)throw std::runtime_error("Mosaic chroma has no actual public luma syntax owner");
                unit.prediction=luma->prediction==PredictionClass::Intra?PredictionClass::Intra:PredictionClass::Inter;
                unit.qp=luma->qp;unit.lumaModeForChroma=luma->lumaModeForChroma;
                currentQp=unit.qp;
                if(unit.prediction==PredictionClass::Intra){
                    unit.chroma=readChromaIntraPrefix(unit.lumaModeForChroma,enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"));
                    if(unit.lumaModeForChroma==33 && unit.chroma->mode==0){stopPcm();pcm(1,node.width/2,node.height/2);pcm(2,node.width/2,node.height/2);engine.reinitEngine();}
                    else for(unsigned c=1;c<3;++c)unit.quantized[c].push_back(readBlock(node.width/2,node.height/2,c==1?unit.chroma->codedU:unit.chroma->codedV,true,true,pictureTs,adaptive,bypass));
                }else{
                    const bool u=adaptive(151,"ctp_u"),v=adaptive(152,"ctp_v");
                    unit.quantized[1].push_back(readBlock(node.width/2,node.height/2,u,true,false,pictureTs,adaptive,bypass));
                    unit.quantized[2].push_back(readBlock(node.width/2,node.height/2,v,true,false,pictureTs,adaptive,bypass));
                }
            }else{
                PredictionNeighbors neighbors;
                if(const auto* left=result.codingMap?result.codingMap->at(int(node.x)-1,int(node.y)):nullptr){neighbors.leftSkip=left->prediction==PredictionClass::Skip;neighbors.leftIntra=left->prediction==PredictionClass::Intra;neighbors.leftRcm=left->rcm;}
                if(const auto* top=result.codingMap?result.codingMap->at(int(node.x),int(node.y)-1):nullptr){neighbors.topSkip=top->prediction==PredictionClass::Skip;neighbors.topIntra=top->prediction==PredictionClass::Intra;neighbors.topRcm=top->rcm;}
                unit.prediction=readPredictionClass(node,picture.codingType,result.tree->current().constraint,neighbors,adaptive);
                if(unit.prediction!=PredictionClass::Intra){
                    mosaicInter.reset();decodeInter(node,unit.prediction,neighbors);
                    if(!mosaicInter)throw std::runtime_error("Mosaic Inter syntax capture unavailable");
                    unit.skip=mosaicInter->tools;unit.motion=std::move(mosaicInter->motion.samples);
                    for(unsigned c=0;c<3;++c)if(mosaicInter->quantized[c])unit.quantized[c].push_back(std::move(*mosaicInter->quantized[c]));
                    if(!mosaicInter->pbtTransforms.empty()){
                        unit.quantized[0].clear();
                        for(auto& tu:mosaicInter->pbtTransforms){unit.lumaTransforms.push_back({tu.geometry.x,tu.geometry.y,tu.geometry.width,tu.geometry.height,tu.quantized.codedBlockFlag.value_or(false)});unit.quantized[0].push_back(std::move(tu.quantized));}
                    }
                    mosaicInter.reset();
                }else{
                    unit.intra=readIntraToolPrefix(sequence,node,adaptive);
                    auto modeAt=[&](int x,int y){return result.intraModeMap?result.intraModeMap->at(x,y):std::optional<unsigned>{};};
                    if(unit.intra->sawp){
                        const auto left=modeAt(int(node.x)-1,int(node.y)),top=modeAt(int(node.x),int(node.y)-1);
                        unit.sawp=readSawpModes(left?int(*left):-1,top?int(*top):-1,adaptive,bypass);
                        IntraPredictionBlock block{node.x,node.y,node.width,node.height};block.resolvedMode=unit.sawp->modes[0];unit.blocks.push_back(block);
                    }else{
                        unit.blocks=readIntraPredictionIndices(node,unit.intra->dt,adaptive);
                        for(auto& block:unit.blocks){
                            // The public mosaic cannot use any previously coded
                            // PB inside this private CU (privacy level 0 < 1).
                            const auto predictors=spatialIntraPredictors(modeAt(int(block.x)-1,int(block.y)).value_or(0),modeAt(int(block.x),int(block.y)-1).value_or(0));
                            block.resolvedMode=resolveLumaMode(block.modeIndex,block.extended,predictors);
                        }
                    }
                    unit.lumaModeForChroma=*unit.blocks.back().resolvedMode;
                    const unsigned mode=*unit.blocks.front().resolvedMode;
                    if(!unit.lumaOnly)unit.chroma=readChromaIntraMode(mode,enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"),unit.intra->sawp);
                    if(!unit.intra->dt.split && mode==33){
                        if(unit.chroma && unit.chroma->mode!=0)readCombinedFlags(*unit.chroma,true);
                        stopPcm();pcm(0,node.width,node.height);
                        if(unit.chroma && unit.chroma->mode==0){pcm(1,node.width/2,node.height/2);pcm(2,node.width/2,node.height/2);}
                        engine.reinitEngine();
                        if(unit.chroma && unit.chroma->mode!=0)for(unsigned c=1;c<3;++c)unit.quantized[c].push_back(readBlock(node.width/2,node.height/2,c==1?unit.chroma->codedU:unit.chroma->codedV,true,true,pictureTs,adaptive,bypass));
                    }else{
                        if(unit.intra->dt.split)unit.lumaTransforms=readDtLumaCtp(node,unit.intra->dt,adaptive);
                        else if(unit.intra->sawp){
                            UnsplitIntraResidualPrefix residual;residual.coded=adaptive(150,"ctp_y[0]");
                            residual.enhancedTs=residual.coded && pictureTs && node.width<64 && node.height<64?adaptive(456,"enhanced_ts_flag"):false;unit.residual=residual;
                        }else unit.residual=readUnsplitLumaResidualPrefix(sequence,node,mode,pictureTs,adaptive);
                        if(unit.chroma)readCombinedFlags(*unit.chroma,!unit.intra->sawp && (!unit.residual || (!unit.residual->ipf && !unit.residual->iip)));
                        if(unit.intra->dt.split){
                            for(const auto& tu:unit.lumaTransforms)unit.quantized[0].push_back(readBlock(tu.width,tu.height,tu.coded,false,true,pictureTs,adaptive,bypass));
                        }else{
                            unit.quantized[0].push_back(readBlock(node.width,node.height,unit.residual->coded,false,true,pictureTs,adaptive,bypass));
                            unit.transform=readTransformSelection(unit.quantized[0].front(),enabled("ist_enable_flag"),pictureTs,unit.residual->enhancedTs,adaptive);
                        }
                        if(unit.chroma)for(unsigned c=1;c<3;++c)unit.quantized[c].push_back(readBlock(node.width/2,node.height/2,c==1?unit.chroma->codedU:unit.chroma->codedV,true,true,pictureTs,adaptive,bypass));
                    }
                }
            }
            unit.qp=currentQp;
            if(!chromaOnly)finishCuQp();
            result.mosaicUnits.push_back(std::move(unit));mosaicPass=false;
            engine.selectPrivate(true);privacyMap->select(1);
        };
        bool resampled=false;for(const auto& field:picture.syntax.fields)if(field.name=="picture_rpr_flag")resampled=field.value!=0;
        // Mode3 permission0 has no CU syntax in the public payload. The
        // normative privacy concealment is zero, not a decoded prediction.
        auto withholdPrivate=[&](const CodingNode& node,bool chromaOnly=false){
            if(!privacyMap || privacyPermission || sequence.privacyMode!=3 || !privacyMap->level(node.x,node.y))return false;
            if(!chromaOnly){
                if(!result.decodedLuma)result.decodedLuma.emplace(picture.width,picture.height,sequence.bitDepth,privacyMap,1);
                if(!result.decodedU)result.decodedU.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                if(!result.decodedV)result.decodedV.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                result.decodedLuma->publish(node.x,node.y,node.width,node.height,std::vector<unsigned>(std::size_t(node.width)*node.height,0));
                const std::vector<unsigned> chroma(std::size_t(node.width/2)*(node.height/2),0);
                result.decodedU->publish(node.x/2,node.y/2,node.width/2,node.height/2,chroma);
                result.decodedV->publish(node.x/2,node.y/2,node.width/2,node.height/2,chroma);
                if(!result.codingMap)result.codingMap.emplace(picture.width,picture.height,privacyMap);
                result.codingMap->publish(node,std::nullopt);
                if(!result.intraModeMap)result.intraModeMap.emplace(picture.width,picture.height,privacyMap);
            }
            return true;
        };
        bool firstWithheld=false;
        {
            CodingNode node{patchRegion.x*lcuSize,patchRegion.y*lcuSize,lcuSize,lcuSize,0,true};
            result.tree.emplace(node,picture.width,picture.height);
            for(unsigned steps=0;steps<32;++steps) {
                activeEntropyOwner=node;
                publicTree();
                beginQpNode(node);
                const auto permissions=allowedSplits(sequence,node,picture.width,picture.height,picture.codingType==1 || resampled);
                // Every node on the first-child path starts at picture origin;
                // no decoded left/top neighbor exists yet.
                const auto split=readSplit(permissions,node,picture.codingType==1,0,0,adaptive);
                if(!result.rootSplit)result.rootSplit=split;
                result.firstLeafPath.push_back({node,split});
                if(!result.deferredChroma && splitSeparatesChroma(node,split))result.deferredChroma=node;
                const auto area=node.width*node.height;
                const bool eqt=split==SplitMode::EqtVertical || split==SplitMode::EqtHorizontal;
                unsigned childConstraint=result.tree->current().constraint;
                if(!childConstraint && picture.codingType!=1 && ((split!=SplitMode::None && !eqt && area==64) || (eqt && area==128)))
                    childConstraint=adaptive(92,"root_cu_constraint")?1:2;
                if(split==SplitMode::None){result.firstLeafReached=true;break;}
                result.tree->expand(split,childConstraint,picture.codingType==1);
                node=result.tree->current().geometry;
            }
            if(!result.firstLeafReached)throw std::runtime_error("Coding tree traversal limit reached");
            result.predictionConstraint=result.tree->current().constraint;
            result.firstLeafLumaOnly=result.deferredChroma.has_value();
            activeEntropyOwner=result.firstLeafPath.back().geometry;
            selectPrivacyLeaf(result.firstLeafPath.back().geometry);
            consumeMosaic(result.firstLeafPath.back().geometry);
            firstWithheld=withholdPrivate(result.firstLeafPath.back().geometry);
            if(!firstWithheld){
            beginCuQp(result.firstLeafPath.back().geometry);
            result.firstPrediction=readPredictionClass(result.firstLeafPath.back().geometry,picture.codingType,result.predictionConstraint,{},adaptive);
            if(reference && result.firstPrediction!=PredictionClass::Intra) {
                decodeInter(result.firstLeafPath.back().geometry,*result.firstPrediction);
                result.interLeaves.back().path=result.firstLeafPath;
                const auto& leaf=result.interLeaves.back();
                result.skipTools=leaf.tools;
                result.reconstructedLeaf=ReconstructedLeaf{leaf.prediction.y,leaf.reconstruction.y};
            } else {
            if(result.firstPrediction==PredictionClass::Skip)result.skipTools=readSkipToolPrefix(sequence,picture,result.firstLeafPath.back().geometry,adaptive);
            if(result.skipTools && result.skipTools->etmvp)result.etmvpCandidate=readEtmvpCandidate(adaptive);
            if(result.skipTools && !result.skipTools->advanced && !result.skipTools->affine && !result.skipTools->rcm) {
                adaptive(39,"skip_idx");
            }
            if(result.etmvpCandidate && temporalMotion) {
                // patch0's first-child path stays at picture origin, so there
                // is no decoded left-bottom CU for the first-stage predictor.
                const auto firstStage=deriveEtmvpFirstStageFromScaledLeft(picture.codingType,std::nullopt);
                result.etmvpMotion=deriveEtmvpMotionField(picture.codingType,result.firstLeafPath.back().geometry,picture.width,picture.height,1u<<sequence.lcuLog2,*result.etmvpCandidate,firstStage,*temporalMotion);
            }
            }
            if(result.firstPrediction==PredictionClass::Intra)result.intraTools=readIntraToolPrefix(sequence,result.firstLeafPath.back().geometry,adaptive);
            if(result.intraTools && result.intraTools->sawp) {
                const auto node=result.firstLeafPath.back().geometry;
                const auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
                if(!result.intraModeMap)result.intraModeMap.emplace(picture.width,picture.height,privacyMap);
                const auto sawp=readSawpModes(-1,-1,adaptive,bypass);
                const bool refine=parameters && parameters->tools.contains("picture_awp_refine_index") && parameters->tools.at("picture_awp_refine_index");
                const auto weights=sawpWeights(node.width,node.height,sawp.partition,refine);
                if(!result.decodedLuma)result.decodedLuma.emplace(picture.width,picture.height,sequence.bitDepth,privacyMap,1);
                std::array<IntraPredictionTrace,2> sawpTraces;
                const auto a=ordinaryIntraPrediction(*result.decodedLuma,node.x,node.y,node.width,node.height,sawp.modes[0],enabled("mipf_enable_flag"),false,false,&sawpTraces[0]);
                const auto b=ordinaryIntraPrediction(*result.decodedLuma,node.x,node.y,node.width,node.height,sawp.modes[1],enabled("mipf_enable_flag"),false,false,&sawpTraces[1]);
                std::vector<unsigned> pred;pred.reserve(a.size());
                for(std::size_t i=0;i<a.size();++i)pred.push_back((a[i]*weights[i]+b[i]*(8-weights[i])+4)>>3);
                const bool combined=!result.firstLeafLumaOnly;
                if(combined)result.chromaPrefix=readChromaIntraMode(sawp.modes[0],enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"),true);
                result.firstLeafChromaPrefix=result.chromaPrefix;
                const bool coded=adaptive(150,"ctp_y[0]");
                bool pictureTs=false;for(const auto& f:picture.syntax.fields)if(f.name=="picture_ts_enable_flag")pictureTs=f.value!=0;
                const bool enhancedTs=coded && pictureTs && node.width<64 && node.height<64?adaptive(456,"enhanced_ts_flag"):false;
                if(combined)readCombinedFlags(*result.chromaPrefix,false);
                result.quantizedBlocks.push_back(readBlock(node.width,node.height,coded,false,true,pictureTs,adaptive,bypass));
                result.nextTransformSelection=readTransformSelection(result.quantizedBlocks.front(),enabled("ist_enable_flag"),pictureTs,enhancedTs,adaptive);
                if(combined)for(bool chromaCoded:{result.chromaPrefix->codedU,result.chromaPrefix->codedV})
                    result.chromaQuantized.push_back(readBlock(node.width/2,node.height/2,chromaCoded,true,true,pictureTs,adaptive,bypass));
                result.dequantizedBlocks.push_back(dequantize(result.quantizedBlocks.front().matrix,node.width,node.height,currentQp,sequence.bitDepth));
                const auto& dq=result.dequantizedBlocks.front();
                std::vector<std::int32_t> residual;
                if(pictureTs && result.nextTransformSelection->ist)residual=inverseTransformSkip(dq,node.width,node.height,sequence.bitDepth,result.nextTransformSelection->ist==2,transformCalculationAt(result.transformCalculations,0,result.quantizedBlocks.front().codedBlockFlag));
                if(result.nextTransformSelection->ist==1 && !pictureTs && !dq.empty() && (node.width==4 || node.width==8 || node.width==16 || node.width==32) && (node.height==4 || node.height==8 || node.height==16 || node.height==32)) {
                    residual=inverseDst7Small(dq,node.width,node.height,sequence.bitDepth,transformCalculationAt(result.transformCalculations,0,result.quantizedBlocks.front().codedBlockFlag));
                }
                if(result.nextTransformSelection->ist==0 && !dq.empty() && node.width<=32 && node.height<=32){
                    const bool secondary=result.nextTransformSelection->est && enabled("st_enable_flag");
                    std::vector<std::int32_t> sec;
                    if(secondary) sec=inverseSecondary4(dq,node.width,node.height,true,true,transformCalculationAt(result.transformCalculations,0,result.quantizedBlocks.front().codedBlockFlag));
                    result.secTransBlocks.push_back(sec);
                    residual=inverseDctSmall(secondary?sec:dq,node.width,node.height,sequence.bitDepth,transformCalculationAt(result.transformCalculations,0,result.quantizedBlocks.front().codedBlockFlag));
                }
                result.residualBlocks.push_back(residual);
                if(!residual.empty()) {
                    ReconstructedLeaf samples;samples.prediction=pred;
                    for(unsigned k=0;k<2;++k){sawpTraces[k].blendWeights=weights;if(k)for(auto& weight:sawpTraces[k].blendWeights)weight=8-weight;samples.intra.push_back(std::move(sawpTraces[k]));}
                    for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+residual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));
                    const auto modeWeights=sawpWeights(node.width,node.height,sawp.partition,false);
                    for(unsigned y=0;y<node.height;y+=4)for(unsigned x=0;x<node.width;x+=4)result.intraModeMap->publish(IntraPredictionBlock{node.x+x,node.y+y,4,4,0,false,sawp.modes[modeWeights[(y+2)*node.width+x+2]>=4?0:1]});
                    result.decodedLuma->publish(node.x,node.y,node.width,node.height,samples.reconstructed);
                    result.reconstructedLeaf=std::move(samples);
                    if(combined) {
                        if(!result.decodedU)result.decodedU.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                        if(!result.decodedV)result.decodedV.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                        constexpr unsigned chromaModes[5]={0,0,24,12,2};const auto cm=result.chromaPrefix->mode;const unsigned w=node.width/2,h=node.height/2;
                        for(unsigned c=0;c<2;++c){
                            auto& plane=c?*result.decodedV:*result.decodedU;ReconstructedLeaf chroma;
                            if(cm>=5)chroma.prediction=tscpmIntraPrediction(*result.decodedLuma,plane,node.x,node.y,node.x/2,node.y/2,w,h,cm,sequence.bitDepth,false,chroma.captureIntra());
                            else if(cm==0){
                                const auto p0=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,sawp.modes[0],enabled("mipf_enable_flag"),false,true,chroma.captureIntra());
                                const auto p1=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,sawp.modes[1],enabled("mipf_enable_flag"),false,true,chroma.captureIntra());
                                for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
                                    const auto weight=weights[(y*2)*node.width+x*2];
                                    chroma.intra[0].blendWeights.push_back(weight);chroma.intra[1].blendWeights.push_back(8-weight);
                                    chroma.prediction.push_back((p0[y*w+x]*weight+p1[y*w+x]*(8-weight)+4)>>3);
                                }
                            }
                            else chroma.prediction=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,chromaModes[cm],enabled("mipf_enable_flag"),false,true,chroma.captureIntra());
                            const auto qp=chromaQp(currentQp,c?picture.chromaDeltaCr:picture.chromaDeltaCb,sequence.bitDepth);
                            result.chromaQps[c]=qp;
                            const auto cdq=dequantize(result.chromaQuantized[c].matrix,w,h,qp,sequence.bitDepth);
                            result.chromaDequantized.push_back(cdq);
                            const auto cresidual=inverseDctSmall(cdq,w,h,sequence.bitDepth,transformCalculationForCbf(result.chromaCalculations[c],result.chromaQuantized.at(c).codedBlockFlag));
                            result.chromaResidual.push_back(cresidual);
                            for(std::size_t i=0;i<chroma.prediction.size();++i)chroma.reconstructed.push_back(unsigned(std::clamp(std::int64_t(chroma.prediction[i])+cresidual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));
                            plane.publish(node.x/2,node.y/2,w,h,chroma.reconstructed);
                            result.chromaSamples.push_back(std::move(chroma));
                        }
                    }
                }
            }
            else if(result.intraTools && result.intraTools->dtReached) {
                result.intraBlocks=readIntraPredictionIndices(result.firstLeafPath.back().geometry,result.intraTools->dt,adaptive);
                const bool fimcPossible=sequence.tools.contains("fimc_enable_flag") && sequence.tools.at("fimc_enable_flag");
                if(fimcPossible && (!parameters || !parameters->syntax.complete))throw std::runtime_error("Active PPS required for FIMC mode derivation");
                const bool fimcEnabled=fimcPossible && parameters->tools.contains("picture_fimc_enable_flag") && parameters->tools.at("picture_fimc_enable_flag");
                result.intraModeMap.emplace(picture.width,picture.height,privacyMap);
                result.intraModeMap->resolve(result.intraBlocks,fimcEnabled?&result.fimc:nullptr);
                const auto node=result.firstLeafPath.back().geometry;
                const auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
                bool pictureTs=false;for(const auto& field:picture.syntax.fields)if(field.name=="picture_ts_enable_flag")pictureTs=field.value!=0;
                if(!result.firstLeafLumaOnly && result.intraTools->dt.split) {
                    if(sequence.chromaFormat!=1)throw std::runtime_error("Combined DT requires 4:2:0");
                    result.chromaPrefix=readChromaIntraMode(*result.intraBlocks[0].resolvedMode,enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"));
                    result.firstLeafChromaPrefix=result.chromaPrefix;
                    result.lumaTransforms=readDtLumaCtp(node,result.intraTools->dt,adaptive);
                    readCombinedFlags(*result.chromaPrefix,true);
                    {
                        for(const auto& t:result.lumaTransforms) {
                            auto block=readBlock(t.width,t.height,t.coded,false,true,pictureTs,adaptive,bypass);
                            if(!result.firstCodedScanRegion && block.region) {
                                result.firstCodedScanRegion=block.region;result.firstCoefficientGroup=block.firstGroup;result.firstQuantizedCoefficients=block.firstLevels;
                            }
                            result.quantizedBlocks.push_back(std::move(block));
                        }
                        for(bool coded:{result.chromaPrefix->codedU,result.chromaPrefix->codedV})
                            result.chromaQuantized.push_back(readBlock(node.width/2,node.height/2,coded,true,true,pictureTs,adaptive,bypass));
                        
                            for(const auto& block:result.quantizedBlocks)result.dequantizedBlocks.push_back(dequantize(block.matrix,block.width,block.height,currentQp,sequence.bitDepth));
                        if(result.dequantizedBlocks.size()==result.lumaTransforms.size()) {
                            for(std::size_t i=0;i<result.lumaTransforms.size();++i) {
                                const auto& t=result.lumaTransforms[i];
                                const auto pb=std::find_if(result.intraBlocks.begin(),result.intraBlocks.end(),[&](const auto& b){return t.x>=b.x && t.y>=b.y && t.x+t.width<=b.x+b.width && t.y+t.height<=b.y+b.height;});
                                if(pb==result.intraBlocks.end())throw std::runtime_error("Combined DT transform has no prediction owner");
                                const unsigned mode=*pb->resolvedMode;const bool st=enabled("st_enable_flag");
                                const bool left=(t.x>node.x && (!privacyMap || privacyMap->allows(t.x-1,t.y))) || (result.decodedLuma && result.decodedLuma->sample(int(t.x)-1,int(t.y)).has_value());
                                const bool top=(t.y>node.y && (!privacyMap || privacyMap->allows(t.x,t.y-1))) || (result.decodedLuma && result.decodedLuma->sample(int(t.x),int(t.y)-1).has_value());
                                const bool horizontal=st && left && (mode<=2 || (mode>=13 && mode<=32) || mode>=44),vertical=st && top && (mode<=23 || (mode>=34 && mode<=57));
                                const auto& dq=result.dequantizedBlocks[i];
                                if(t.width==4 && t.height==4) {
                                    result.residualBlocks.push_back(inverseTransform4(dq,sequence.bitDepth,st,transformCalculationAt(result.transformCalculations,i,result.quantizedBlocks.at(i).codedBlockFlag)));
                                    result.secTransBlocks.push_back({});
                                } else if(horizontal || vertical) {
                                    const auto sec = inverseSecondary4(dq,t.width,t.height,horizontal,vertical,transformCalculationAt(result.transformCalculations,i,result.quantizedBlocks.at(i).codedBlockFlag));
                                    result.secTransBlocks.push_back(sec);
                                    result.residualBlocks.push_back(inverseDctSmall(sec,t.width,t.height,sequence.bitDepth,transformCalculationAt(result.transformCalculations,i,result.quantizedBlocks.at(i).codedBlockFlag)));
                                } else {
                                    result.secTransBlocks.push_back({});
                                    result.residualBlocks.push_back(inverseDctSmall(dq,t.width,t.height,sequence.bitDepth,transformCalculationAt(result.transformCalculations,i,result.quantizedBlocks.at(i).codedBlockFlag)));
                                }
                            }
                        }
                        constexpr unsigned chromaModes[5]={0,0,24,12,2};const auto cm=result.chromaPrefix->mode;const unsigned chromaMode=cm==0?*result.intraBlocks[0].resolvedMode:(cm<5?chromaModes[cm]:cm);
                        if(result.residualBlocks.size()==result.lumaTransforms.size() && chromaMode!=33 && std::all_of(result.intraBlocks.begin(),result.intraBlocks.end(),[](const auto& b){return b.resolvedMode && *b.resolvedMode!=33;})) {
                            if(!result.decodedLuma)result.decodedLuma.emplace(picture.width,picture.height,sequence.bitDepth,privacyMap,1);
                            if(!result.decodedU)result.decodedU.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                            if(!result.decodedV)result.decodedV.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                            auto yPlane=*result.decodedLuma;
                            auto uPlane=*result.decodedU,vPlane=*result.decodedV;
                            std::vector<unsigned> modes;for(const auto& t:result.lumaTransforms){const auto pb=std::find_if(result.intraBlocks.begin(),result.intraBlocks.end(),[&](const auto& b){return t.x>=b.x && t.y>=b.y && t.x+t.width<=b.x+b.width && t.y+t.height<=b.y+b.height;});modes.push_back(*pb->resolvedMode);}
                            auto ySamples=reconstructDcLeaf(yPlane,node,result.lumaTransforms,result.residualBlocks,modes,enabled("mipf_enable_flag"));
                            for(unsigned c=0;c<2;++c){auto& plane=c?vPlane:uPlane;const unsigned w=node.width/2,h=node.height/2;const auto qp=chromaQp(currentQp,c?picture.chromaDeltaCr:picture.chromaDeltaCb,sequence.bitDepth);result.chromaQps[c]=qp;const auto dq=dequantize(result.chromaQuantized[c].matrix,w,h,qp,sequence.bitDepth);result.chromaDequantized.push_back(dq);const bool st=enabled("st_enable_flag") && result.chromaPrefix->secondary;
                                std::vector<std::int32_t> secondary;if(st && !(w==4 && h==4))secondary=inverseSecondary4(dq,w,h,true,true,transformCalculationForCbf(result.chromaCalculations[c],result.chromaQuantized.at(c).codedBlockFlag));result.chromaSecTrans.push_back(secondary);
                                const auto residual=st && w==4 && h==4?inverseTransform4(dq,sequence.bitDepth,true,transformCalculationForCbf(result.chromaCalculations[c],result.chromaQuantized.at(c).codedBlockFlag)):inverseDctSmall(secondary.empty()?dq:secondary,w,h,sequence.bitDepth,transformCalculationForCbf(result.chromaCalculations[c],result.chromaQuantized.at(c).codedBlockFlag));result.chromaResidual.push_back(residual);
                                ReconstructedLeaf samples;if(cm>=5)samples.prediction=tscpmIntraPrediction(yPlane,plane,node.x,node.y,node.x/2,node.y/2,w,h,cm,sequence.bitDepth,false,samples.captureIntra());else samples.prediction=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,chromaMode,enabled("mipf_enable_flag"),false,true,samples.captureIntra());for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+residual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));plane.publish(node.x/2,node.y/2,w,h,samples.reconstructed);result.chromaSamples.push_back(std::move(samples));
                            }
                            *result.decodedLuma=std::move(yPlane);*result.decodedU=std::move(uPlane);*result.decodedV=std::move(vPlane);result.reconstructedLeaf=std::move(ySamples);
                        }
                    }
                }
                else if(!result.firstLeafLumaOnly && !result.intraTools->dt.split && result.intraBlocks[0].resolvedMode!=33) {
                    if(sequence.chromaFormat!=1)throw std::runtime_error("Combined chroma geometry requires 4:2:0");
                    result.chromaPrefix=readChromaIntraMode(*result.intraBlocks[0].resolvedMode,enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"));
                    result.firstLeafChromaPrefix=result.chromaPrefix;
                    result.nextResidualPrefix=readUnsplitLumaResidualPrefix(sequence,node,*result.intraBlocks[0].resolvedMode,pictureTs,adaptive);
                    result.firstLeafResidualPrefix=result.nextResidualPrefix;
                    readCombinedFlags(*result.chromaPrefix,!result.nextResidualPrefix->ipf && !result.nextResidualPrefix->iip);
                    {
                        auto qBlock=readBlock(node.width,node.height,result.nextResidualPrefix->coded,false,true,pictureTs,adaptive,bypass);
                        if(!result.firstCodedScanRegion && qBlock.region) {
                            result.firstCodedScanRegion=qBlock.region;result.firstCoefficientGroup=qBlock.firstGroup;result.firstQuantizedCoefficients=qBlock.firstLevels;
                        }
                        result.quantizedBlocks.push_back(std::move(qBlock));
                        result.nextTransformSelection=readTransformSelection(result.quantizedBlocks.front(),enabled("ist_enable_flag"),pictureTs,result.nextResidualPrefix->enhancedTs,adaptive);
                        for(bool coded:{result.chromaPrefix->codedU,result.chromaPrefix->codedV})
                            result.chromaQuantized.push_back(readBlock(node.width/2,node.height/2,coded,true,true,pictureTs,adaptive,bypass));
                        
                            result.dequantizedBlocks.push_back(dequantize(result.quantizedBlocks.front().matrix,node.width,node.height,currentQp,sequence.bitDepth));
                        const unsigned cm=result.chromaPrefix->mode;constexpr unsigned modes[5]={0,0,24,12,2};const unsigned chromaMode=cm==0?*result.intraBlocks[0].resolvedMode:(cm<5?modes[cm]:cm);
                        const auto lumaMode=*result.intraBlocks[0].resolvedMode;
                        const bool supportedLuma=lumaMode!=33;
                        if(!result.dequantizedBlocks.empty() && supportedLuma && chromaMode!=33) {
                            auto transform=[&](const std::vector<std::int32_t>& dq,unsigned w,unsigned h,bool st,unsigned ist,TransformCalculation* calculation,std::vector<std::int32_t>* retainedSecondary){
                                if(pictureTs && ist)return inverseTransformSkip(dq,w,h,sequence.bitDepth,ist==2,calculation);if(ist)return inverseDst7Small(dq,w,h,sequence.bitDepth,calculation);
                                if(st && w==4 && h==4)return inverseTransform4(dq,sequence.bitDepth,true,calculation);
                                if(st){auto secondary=inverseSecondary4(dq,w,h,true,true,calculation);*retainedSecondary=secondary;return inverseDctSmall(secondary,w,h,sequence.bitDepth,calculation);}
                                return inverseDctSmall(dq,w,h,sequence.bitDepth,calculation);
                            };
                            result.residualBlocks.push_back(transform(result.dequantizedBlocks.front(),node.width,node.height,enabled("st_enable_flag") && result.nextTransformSelection->est,result.nextTransformSelection->ist,transformCalculationAt(result.transformCalculations,0,result.quantizedBlocks.at(0).codedBlockFlag),&result.secTransBlocks.emplace_back()));
                            if(!result.decodedLuma)result.decodedLuma.emplace(picture.width,picture.height,sequence.bitDepth,privacyMap,1);
                            if(!result.decodedU)result.decodedU.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                            if(!result.decodedV)result.decodedV.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                            auto yPlane=*result.decodedLuma;
                            auto uPlane=*result.decodedU,vPlane=*result.decodedV;
                            auto reconstruct=[&](SamplePlane& plane,unsigned x,unsigned y,unsigned w,unsigned h,unsigned mode,bool chroma,bool ipf,bool iip,const std::vector<std::int32_t>& residual){
                                ReconstructedLeaf samples;
                                if(chroma && cm>=5)samples.prediction=tscpmIntraPrediction(yPlane,plane,x*2,y*2,x,y,w,h,cm,sequence.bitDepth,ipf,samples.captureIntra());
                                else if(iip)samples.prediction=mode==0?improvedDcIntraPrediction(plane,x,y,w,h,samples.captureIntra()):improvedAngularIntraPrediction(plane,x,y,w,h,mode,enabled("mipf_enable_flag"),samples.captureIntra());
                                else samples.prediction=ordinaryIntraPrediction(plane,x,y,w,h,mode,enabled("mipf_enable_flag"),ipf,chroma,samples.captureIntra());
                                for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+residual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));
                                plane.publish(x,y,w,h,samples.reconstructed);return samples;
                            };
                            auto ySamples=reconstruct(yPlane,node.x,node.y,node.width,node.height,lumaMode,false,result.nextResidualPrefix->ipf,result.nextResidualPrefix->iip,result.residualBlocks.front());
                            const bool chromaIpf=result.nextResidualPrefix->ipf && enabled("chroma_ipf_enable_flag");
                            for(unsigned c=0;c<2;++c){
                                const unsigned w=node.width/2,h=node.height/2;const auto qp=chromaQp(currentQp,c?picture.chromaDeltaCr:picture.chromaDeltaCb,sequence.bitDepth);result.chromaQps[c]=qp;
                                const auto dq=dequantize(result.chromaQuantized[c].matrix,w,h,qp,sequence.bitDepth);result.chromaDequantized.push_back(dq);
                                const auto residual=transform(dq,w,h,enabled("st_enable_flag") && result.chromaPrefix->secondary,false,transformCalculationForCbf(result.chromaCalculations[c],result.chromaQuantized.at(c).codedBlockFlag),&result.chromaSecTrans.emplace_back());result.chromaResidual.push_back(residual);
                                result.chromaSamples.push_back(reconstruct(c?vPlane:uPlane,node.x/2,node.y/2,w,h,chromaMode,true,chromaIpf,false,residual));
                            }
                            *result.decodedLuma=std::move(yPlane);*result.decodedU=std::move(uPlane);*result.decodedV=std::move(vPlane);
                            result.reconstructedLeaf=std::move(ySamples);
                        }
                    }
                }
                else if(!result.firstLeafLumaOnly && !result.intraTools->dt.split && *result.intraBlocks[0].resolvedMode==33) {
                    if(sequence.chromaFormat!=1)throw std::runtime_error("Combined chroma geometry requires 4:2:0");
                    result.chromaPrefix=readChromaIntraMode(33,enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"));
                    result.firstLeafChromaPrefix=result.chromaPrefix;
                    const unsigned cm=result.chromaPrefix->mode;
                    if(cm!=0)readCombinedFlags(*result.chromaPrefix,true);
                    const auto beforeTrm=engine.consumedBits();
                    const bool trm=engine.stuffing();
                    recordSymbol("aec_ipcm_stuffing_bit",unsigned(trm),std::nullopt,beforeTrm,engine.consumedBits());
                    if(!trm)throw std::runtime_error("IPCM termination bit mismatch");
                    const auto beforePcm=engine.consumedBits();
                    const auto ySamples=readIpcmPlaneSamples(node.width,node.height,sequence.bitDepth);
                    recordSymbol("pcm_coeff",0,std::nullopt,beforePcm,engine.consumedBits());
                    if(!result.decodedLuma)result.decodedLuma.emplace(picture.width,picture.height,sequence.bitDepth,privacyMap,1);
                    result.decodedLuma->publish(node.x,node.y,node.width,node.height,ySamples);
                    if(!result.decodedU)result.decodedU.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                    if(!result.decodedV)result.decodedV.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                    if(cm==0) {
                        const unsigned cw=node.width/2,ch=node.height/2;
                        const auto uBefore=engine.consumedBits();
                        const auto uSamples=readIpcmPlaneSamples(cw,ch,sequence.bitDepth);
                        recordSymbol("pcm_coeff",1,std::nullopt,uBefore,engine.consumedBits());
                        const auto vBefore=engine.consumedBits();
                        const auto vSamples=readIpcmPlaneSamples(cw,ch,sequence.bitDepth);
                        recordSymbol("pcm_coeff",2,std::nullopt,vBefore,engine.consumedBits());
                        engine.reinitEngine();
                        result.decodedU->publish(node.x/2,node.y/2,cw,ch,uSamples);
                        result.decodedV->publish(node.x/2,node.y/2,cw,ch,vSamples);
                        ReconstructedLeaf uLeaf,vLeaf;
                        uLeaf.prediction=uSamples;uLeaf.reconstructed=uSamples;
                        vLeaf.prediction=vSamples;vLeaf.reconstructed=vSamples;
                        result.chromaSamples.push_back(std::move(uLeaf));
                        result.chromaSamples.push_back(std::move(vLeaf));
                    } else {
                        engine.reinitEngine();
                        for(bool coded:{result.chromaPrefix->codedU,result.chromaPrefix->codedV})
                            result.chromaQuantized.push_back(readBlock(node.width/2,node.height/2,coded,true,true,pictureTs,adaptive,bypass));
                        const unsigned w=node.width/2,h=node.height/2;
                        constexpr unsigned modes[5]={0,0,24,12,2};const unsigned chromaMode=cm<5?modes[cm]:cm;
                        for(unsigned c=0;c<2;++c){
                            const auto qp=chromaQp(currentQp,c?picture.chromaDeltaCr:picture.chromaDeltaCb,sequence.bitDepth);result.chromaQps[c]=qp;
                            const auto dq=dequantize(result.chromaQuantized[c].matrix,w,h,qp,sequence.bitDepth);result.chromaDequantized.push_back(dq);
                            const bool st=enabled("st_enable_flag") && result.chromaPrefix->secondary;
                            std::vector<std::int32_t> sec;
                            if(st && !(w==4 && h==4))sec=inverseSecondary4(dq,w,h,true,true,transformCalculationForCbf(result.chromaCalculations[c],result.chromaQuantized.at(c).codedBlockFlag));
                            result.chromaSecTrans.push_back(sec);
                            const auto residual=st && w==4 && h==4?inverseTransform4(dq,sequence.bitDepth,true,transformCalculationForCbf(result.chromaCalculations[c],result.chromaQuantized.at(c).codedBlockFlag)):inverseDctSmall(sec.empty()?dq:sec,w,h,sequence.bitDepth,transformCalculationForCbf(result.chromaCalculations[c],result.chromaQuantized.at(c).codedBlockFlag));
                            result.chromaResidual.push_back(residual);
                            auto& plane=c?*result.decodedV:*result.decodedU;
                            ReconstructedLeaf samples;
                            if(cm>=5)samples.prediction=tscpmIntraPrediction(*result.decodedLuma,plane,node.x,node.y,node.x/2,node.y/2,w,h,cm,sequence.bitDepth,false,samples.captureIntra());
                            else samples.prediction=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,chromaMode,enabled("mipf_enable_flag"),false,true,samples.captureIntra());
                            for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+residual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));
                            plane.publish(node.x/2,node.y/2,w,h,samples.reconstructed);
                            result.chromaSamples.push_back(std::move(samples));
                        }
                    }
                    ReconstructedLeaf leafSamples;
                    leafSamples.prediction=ySamples;
                    leafSamples.reconstructed=ySamples;
                    result.reconstructedLeaf=std::move(leafSamples);
                }
                else if(result.firstLeafLumaOnly && result.intraTools->dt.split) {
                    result.lumaTransforms=readDtLumaCtp(node,result.intraTools->dt,adaptive);
                    {
                        for(const auto& t:result.lumaTransforms) {
                            auto block=readBlock(t.width,t.height,t.coded,false,true,pictureTs,adaptive,bypass);
                            if(!result.firstCodedScanRegion && block.region) {
                                result.firstCodedScanRegion=block.region;result.firstCoefficientGroup=block.firstGroup;result.firstQuantizedCoefficients=block.firstLevels;
                            }
                            result.quantizedBlocks.push_back(std::move(block));
                        }
                        
                            for(const auto& block:result.quantizedBlocks)result.dequantizedBlocks.push_back(dequantize(block.matrix,block.width,block.height,currentQp,sequence.bitDepth));
                        if(result.dequantizedBlocks.size()==result.lumaTransforms.size()) {
                            for(std::size_t i=0;i<result.lumaTransforms.size();++i) {
                                const auto& t=result.lumaTransforms[i];
                                const auto pb=std::find_if(result.intraBlocks.begin(),result.intraBlocks.end(),[&](const auto& b){return t.x>=b.x && t.y>=b.y && t.x+t.width<=b.x+b.width && t.y+t.height<=b.y+b.height;});
                                if(pb==result.intraBlocks.end())throw std::runtime_error("Luma DT transform has no prediction owner");
                                const unsigned mode=*pb->resolvedMode;const bool st=enabled("st_enable_flag");
                                const bool left=(t.x>node.x && (!privacyMap || privacyMap->allows(t.x-1,t.y))) || (result.decodedLuma && result.decodedLuma->sample(int(t.x)-1,int(t.y)).has_value());
                                const bool top=(t.y>node.y && (!privacyMap || privacyMap->allows(t.x,t.y-1))) || (result.decodedLuma && result.decodedLuma->sample(int(t.x),int(t.y)-1).has_value());
                                const bool horizontal=st && left && (mode<=2 || (mode>=13 && mode<=32) || mode>=44),vertical=st && top && (mode<=23 || (mode>=34 && mode<=57));
                                const auto& dq=result.dequantizedBlocks[i];
                                if(t.width==4 && t.height==4) {
                                    result.residualBlocks.push_back(inverseTransform4(dq,sequence.bitDepth,st,transformCalculationAt(result.transformCalculations,i,result.quantizedBlocks.at(i).codedBlockFlag)));
                                    result.secTransBlocks.push_back({});
                                } else if(horizontal || vertical) {
                                    const auto sec = inverseSecondary4(dq,t.width,t.height,horizontal,vertical,transformCalculationAt(result.transformCalculations,i,result.quantizedBlocks.at(i).codedBlockFlag));
                                    result.secTransBlocks.push_back(sec);
                                    result.residualBlocks.push_back(inverseDctSmall(sec,t.width,t.height,sequence.bitDepth,transformCalculationAt(result.transformCalculations,i,result.quantizedBlocks.at(i).codedBlockFlag)));
                                } else {
                                    result.secTransBlocks.push_back({});
                                    result.residualBlocks.push_back(inverseDctSmall(dq,t.width,t.height,sequence.bitDepth,transformCalculationAt(result.transformCalculations,i,result.quantizedBlocks.at(i).codedBlockFlag)));
                                }
                            }
                        }
                        if(result.residualBlocks.size()==result.lumaTransforms.size() && std::all_of(result.intraBlocks.begin(),result.intraBlocks.end(),[](const auto& b){return b.resolvedMode && *b.resolvedMode!=33;})) {
                            if(!result.decodedLuma)result.decodedLuma.emplace(picture.width,picture.height,sequence.bitDepth,privacyMap,1);
                            auto yPlane=*result.decodedLuma;
                            std::vector<unsigned> modes;for(const auto& t:result.lumaTransforms){const auto pb=std::find_if(result.intraBlocks.begin(),result.intraBlocks.end(),[&](const auto& b){return t.x>=b.x && t.y>=b.y && t.x+t.width<=b.x+b.width && t.y+t.height<=b.y+b.height;});modes.push_back(*pb->resolvedMode);}
                            auto ySamples=reconstructDcLeaf(yPlane,node,result.lumaTransforms,result.residualBlocks,modes,enabled("mipf_enable_flag"));
                            *result.decodedLuma=std::move(yPlane);
                            result.reconstructedLeaf=std::move(ySamples);
                        }
                    }
                }
                else if(result.firstLeafLumaOnly && !result.intraTools->dt.split && result.intraBlocks[0].resolvedMode!=33) {
                    result.nextResidualPrefix=readUnsplitLumaResidualPrefix(sequence,node,*result.intraBlocks[0].resolvedMode,pictureTs,adaptive);
                    result.firstLeafResidualPrefix=result.nextResidualPrefix;
                    {
                        auto qBlock=readBlock(node.width,node.height,result.nextResidualPrefix->coded,false,true,pictureTs,adaptive,bypass);
                        if(!result.firstCodedScanRegion && qBlock.region) {
                            result.firstCodedScanRegion=qBlock.region;result.firstCoefficientGroup=qBlock.firstGroup;result.firstQuantizedCoefficients=qBlock.firstLevels;
                        }
                        result.quantizedBlocks.push_back(std::move(qBlock));
                        result.nextTransformSelection=readTransformSelection(result.quantizedBlocks.front(),enabled("ist_enable_flag"),pictureTs,result.nextResidualPrefix->enhancedTs,adaptive);
                        
                            result.dequantizedBlocks.push_back(dequantize(result.quantizedBlocks.front().matrix,node.width,node.height,currentQp,sequence.bitDepth));
                        const auto lumaMode=*result.intraBlocks[0].resolvedMode;
                        const bool supportedLuma=lumaMode!=33;
                        if(!result.dequantizedBlocks.empty() && supportedLuma) {
                            auto transform=[&](const std::vector<std::int32_t>& dq,unsigned w,unsigned h,bool st,unsigned ist,TransformCalculation* calculation,std::vector<std::int32_t>* retainedSecondary){
                                if(pictureTs && ist)return inverseTransformSkip(dq,w,h,sequence.bitDepth,ist==2,calculation);if(ist)return inverseDst7Small(dq,w,h,sequence.bitDepth,calculation);
                                if(st && w==4 && h==4)return inverseTransform4(dq,sequence.bitDepth,true,calculation);
                                if(st){auto secondary=inverseSecondary4(dq,w,h,true,true,calculation);*retainedSecondary=secondary;return inverseDctSmall(secondary,w,h,sequence.bitDepth,calculation);}
                                return inverseDctSmall(dq,w,h,sequence.bitDepth,calculation);
                            };
                            result.residualBlocks.push_back(transform(result.dequantizedBlocks.front(),node.width,node.height,enabled("st_enable_flag") && result.nextTransformSelection->est,result.nextTransformSelection->ist,transformCalculationAt(result.transformCalculations,0,result.quantizedBlocks.at(0).codedBlockFlag),&result.secTransBlocks.emplace_back()));
                            if(!result.decodedLuma)result.decodedLuma.emplace(picture.width,picture.height,sequence.bitDepth,privacyMap,1);
                            auto yPlane=*result.decodedLuma;
                            auto reconstruct=[&](SamplePlane& plane,unsigned x,unsigned y,unsigned w,unsigned h,unsigned mode,bool chroma,bool ipf,bool iip,const std::vector<std::int32_t>& residual){
                                ReconstructedLeaf samples;
                                if(iip)samples.prediction=mode==0?improvedDcIntraPrediction(plane,x,y,w,h,samples.captureIntra()):improvedAngularIntraPrediction(plane,x,y,w,h,mode,enabled("mipf_enable_flag"),samples.captureIntra());
                                else samples.prediction=ordinaryIntraPrediction(plane,x,y,w,h,mode,enabled("mipf_enable_flag"),ipf,chroma,samples.captureIntra());
                                for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+residual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));
                                plane.publish(x,y,w,h,samples.reconstructed);return samples;
                            };
                            auto ySamples=reconstruct(yPlane,node.x,node.y,node.width,node.height,lumaMode,false,result.nextResidualPrefix->ipf,result.nextResidualPrefix->iip,result.residualBlocks.front());
                            *result.decodedLuma=std::move(yPlane);
                            result.reconstructedLeaf=std::move(ySamples);
                        }
                    }
                }
                else if(result.firstLeafLumaOnly && !result.intraTools->dt.split && *result.intraBlocks[0].resolvedMode==33) {
                    const auto beforeTrm=engine.consumedBits();
                    const bool trm=engine.stuffing();
                    recordSymbol("aec_ipcm_stuffing_bit",unsigned(trm),std::nullopt,beforeTrm,engine.consumedBits());
                    if(!trm)throw std::runtime_error("IPCM termination bit mismatch");
                    const auto beforePcm=engine.consumedBits();
                    const auto ySamples=readIpcmPlaneSamples(node.width,node.height,sequence.bitDepth);
                    recordSymbol("pcm_coeff",0,std::nullopt,beforePcm,engine.consumedBits());
                    if(!result.decodedLuma)result.decodedLuma.emplace(picture.width,picture.height,sequence.bitDepth,privacyMap,1);
                    result.decodedLuma->publish(node.x,node.y,node.width,node.height,ySamples);
                    engine.reinitEngine();
                    ReconstructedLeaf leafSamples;
                    leafSamples.prediction=ySamples;
                    leafSamples.reconstructed=ySamples;
                    result.reconstructedLeaf=std::move(leafSamples);
                }
            }
        }
        }
        auto decodeChroma=[&]() {
            finishCuQp();
            const auto node=result.tree->current().geometry;activeEntropyOwner=node;
            selectPrivacyLeaf(node,true);
            if(withholdPrivate(node,true)){result.tree->finishCurrent();return true;}
            result.chromaLeaves.emplace_back();auto& chroma=result.chromaLeaves.back();chroma.geometry=node;
            consumeMosaic(node,true);
            if(qpGroup)currentQp=qpGroup->at(node.x+node.width-4,node.y+node.height-4);
            // A chroma owner derives its own decoded luma mode/motion even
            // when mosaic level0 cannot use that region as a neighbor.
            const unsigned savedReadLevel=privacyMap?privacyMap->readLevel():2;
            if(mosaicOutput)privacyMap->select(2);
            const auto* lastLumaLeaf = result.codingMap ? result.codingMap->at(int(node.x+node.width-4), int(node.y+node.height-4)) : nullptr;
            const auto ownerMotion=result.spatialMotion?result.spatialMotion->at(int(node.x+node.width-4),int(node.y+node.height-4)):std::nullopt;
            const auto ownerMode=result.intraModeMap?result.intraModeMap->at(int(node.x+node.width-1),int(node.y+node.height-1)):std::nullopt;
            if(privacyMap)privacyMap->select(savedReadLevel);
            const bool isInter = lastLumaLeaf && lastLumaLeaf->prediction != PredictionClass::Intra;
            auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
            const unsigned w=node.width/2, h=node.height/2;

            if(isInter) {
                if(!reference) throw std::runtime_error("Inter chroma requires reference picture");
                const auto sample = ownerMotion;
                if(!sample) throw std::runtime_error("Inter chroma motion sample unavailable");
                auto interPred = predictBlockWithMotion(node, *sample, *reference);
                interPred.privacyReadLevel=privacyMap?privacyMap->readLevel():2;
                chroma.interPrediction=interPred;
                const bool cbfU = adaptive(151, "ctp_u");
                const bool cbfV = adaptive(152, "ctp_v");
                chroma.codedBlockFlags={cbfU,cbfV};
                const std::array<bool, 2> coded{{cbfU, cbfV}};

                std::vector<std::vector<std::int32_t>> residuals(2);
                for(unsigned c=0; c<2; ++c) {
                    chroma.chromaQuantized.push_back(readBlock(w, h, coded[c], true, false, false, adaptive, bypass));
                    const auto qp = chromaQp(currentQp, c ? picture.chromaDeltaCr : picture.chromaDeltaCb, sequence.bitDepth);
                    chroma.chromaQps[c] = qp;
                    chroma.chromaDequantized.push_back(dequantize(chroma.chromaQuantized.back().matrix, w, h, qp, sequence.bitDepth));
                    // The parsed CBF remains known even when the decoder bypasses
                    // inverse transform for this independently owned chroma TU.
                    transformCalculationForCbf(chroma.calculations[c],chroma.chromaQuantized.back().codedBlockFlag);
                    if(coded[c]) {
                        residuals[c] = inverseDctSmall(chroma.chromaDequantized.back(), w, h, sequence.bitDepth, transformCalculationForCbf(chroma.calculations[c],chroma.chromaQuantized.at(c).codedBlockFlag));
                    } else {
                        residuals[c].assign(std::size_t(w) * h, 0);
                    }
                    chroma.chromaResidual.push_back(residuals[c]);
                }

                if(!result.decodedU) result.decodedU.emplace(picture.width/2, picture.height/2, sequence.bitDepth,privacyMap,2);
                if(!result.decodedV) result.decodedV.emplace(picture.width/2, picture.height/2, sequence.bitDepth,privacyMap,2);

                for(unsigned c=0; c<2; ++c) {
                    auto& plane = c ? *result.decodedV : *result.decodedU;
                    const auto& pred = c ? interPred.v : interPred.u;
                    ReconstructedLeaf samples;
                    samples.prediction = pred;
                    for(std::size_t i=0; i<pred.size(); ++i) {
                        samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(pred[i]) + residuals[c][i], std::int64_t(0), (std::int64_t(1)<<sequence.bitDepth)-1)));
                    }
                    plane.publish(node.x/2, node.y/2, w, h, samples.reconstructed);
                    chroma.chromaSamples.push_back(std::move(samples));
                }
                result.tree->finishCurrent();
                return true;
            }

            const auto mode=ownerMode;
            if(!mode)throw std::runtime_error("Chroma-associated luma mode unavailable");
            chroma.chromaPrefix=readChromaIntraPrefix(*mode,enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"));
            if(*mode==33 && chroma.chromaPrefix->mode==0) {
                const auto beforeTrm=engine.consumedBits();
                const bool trm=engine.stuffing();
                recordSymbol("aec_ipcm_stuffing_bit",unsigned(trm),std::nullopt,beforeTrm,engine.consumedBits());
                if(!trm)throw std::runtime_error("IPCM termination bit mismatch");
                const unsigned w=node.width/2, h=node.height/2;
                const auto uBefore=engine.consumedBits();
                const auto uSamples=readIpcmPlaneSamples(w,h,sequence.bitDepth);
                recordSymbol("pcm_coeff",1,std::nullopt,uBefore,engine.consumedBits());
                const auto vBefore=engine.consumedBits();
                const auto vSamples=readIpcmPlaneSamples(w,h,sequence.bitDepth);
                recordSymbol("pcm_coeff",2,std::nullopt,vBefore,engine.consumedBits());
                engine.reinitEngine();
                if(!result.decodedU)result.decodedU.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                if(!result.decodedV)result.decodedV.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                result.decodedU->publish(node.x/2,node.y/2,w,h,uSamples);
                result.decodedV->publish(node.x/2,node.y/2,w,h,vSamples);
                ReconstructedLeaf uLeaf,vLeaf;
                uLeaf.prediction=uSamples;uLeaf.reconstructed=uSamples;
                vLeaf.prediction=vSamples;vLeaf.reconstructed=vSamples;
                chroma.chromaSamples.push_back(std::move(uLeaf));
                chroma.chromaSamples.push_back(std::move(vLeaf));
                result.tree->finishCurrent();
                return true;
            }
            chroma.codedBlockFlags={chroma.chromaPrefix->codedU,chroma.chromaPrefix->codedV};
            if(sequence.chromaFormat!=1)throw std::runtime_error("Chroma geometry requires 4:2:0");
            for(bool coded:{chroma.chromaPrefix->codedU,chroma.chromaPrefix->codedV})chroma.chromaQuantized.push_back(readBlock(node.width/2,node.height/2,coded,true,true,false,adaptive,bypass));
             {
                const unsigned w=node.width/2,h=node.height/2;
                for(unsigned c=0;c<2;++c) {
                    chroma.chromaQps[c]=chromaQp(currentQp,c?picture.chromaDeltaCr:picture.chromaDeltaCb,sequence.bitDepth);
                    chroma.chromaDequantized.push_back(dequantize(chroma.chromaQuantized[c].matrix,w,h,chroma.chromaQps[c],sequence.bitDepth));
                    if((w!=4 && w!=8 && w!=16 && w!=32) || (h!=4 && h!=8 && h!=16 && h!=32))break;
                    const bool st=enabled("st_enable_flag") && chroma.chromaPrefix->secondary;
                    const auto& dq=chroma.chromaDequantized.back();
                    std::vector<std::int32_t> secondary;
                    if(st && !(w==4 && h==4))secondary=inverseSecondary4(dq,w,h,true,true,transformCalculationForCbf(chroma.calculations[c],chroma.chromaQuantized.at(c).codedBlockFlag));
                    chroma.chromaSecTrans.push_back(secondary);
                    chroma.chromaResidual.push_back(st && w==4 && h==4?inverseTransform4(dq,sequence.bitDepth,true,transformCalculationForCbf(chroma.calculations[c],chroma.chromaQuantized.at(c).codedBlockFlag)):inverseDctSmall(secondary.empty()?dq:secondary,w,h,sequence.bitDepth,transformCalculationForCbf(chroma.calculations[c],chroma.chromaQuantized.at(c).codedBlockFlag)));
                }
                // Chroma sample planes persist across deferred owners.
                constexpr unsigned chromaToLuma[5]={0,0,24,12,2};const auto cm=chroma.chromaPrefix->mode;
                const unsigned predictionMode=cm==0?*mode:(cm<5?chromaToLuma[cm]:cm);
                if(chroma.chromaResidual.size()==2 && predictionMode!=33) {
                    if(!result.decodedU)result.decodedU.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);if(!result.decodedV)result.decodedV.emplace(picture.width/2,picture.height/2,sequence.bitDepth,privacyMap,2);
                    for(unsigned c=0;c<2;++c){auto& plane=c?*result.decodedV:*result.decodedU;ReconstructedLeaf samples;
                        if(cm>=5)samples.prediction=tscpmIntraPrediction(*result.decodedLuma,plane,node.x,node.y,node.x/2,node.y/2,w,h,cm,sequence.bitDepth,false,samples.captureIntra());
                        else samples.prediction=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,predictionMode,enabled("mipf_enable_flag"),false,true,samples.captureIntra());
                        for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+chroma.chromaResidual[c][i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));
                        plane.publish(node.x/2,node.y/2,w,h,samples.reconstructed);chroma.chromaSamples.push_back(std::move(samples));
                    }
                    result.tree->finishCurrent();return true;
                }
            }
            std::fprintf(stderr, "decodeChroma failed: node.w=%u node.h=%u w=%u h=%u res_size=%zu\n",
                node.width, node.height, node.width/2, node.height/2, chroma.chromaResidual.size());
            return false;
        };
        if((result.reconstructedLeaf || result.etmvpMotion || firstWithheld) && result.tree) {
            result.firstLeafTransform=result.nextTransformSelection;
            if(!result.codingMap)result.codingMap.emplace(picture.width,picture.height,privacyMap);
            if(!firstWithheld)result.codingMap->publish(result.firstLeafPath.back().geometry,*result.firstPrediction,result.skipTools && result.skipTools->rcm);
            result.tree->finishCurrent();
            if(result.reconstructedLeaf || firstWithheld) {
            result.firstLeafChromaSamples=result.chromaSamples;
            result.firstLeafChromaQuantized=result.chromaQuantized;
            result.firstLeafChromaDequantized=result.chromaDequantized;
            result.firstLeafChromaResidual=result.chromaResidual;
            result.firstLeafChromaSecTrans=result.chromaSecTrans;
            result.firstLeafChromaCalculations=result.chromaCalculations;
            for(unsigned c=0;c<2 && c<result.chromaDequantized.size();++c)result.firstLeafChromaQps[c]=result.chromaQps[c];
            auto decodeTreeLeaves=[&]() {
                for(unsigned leafCount=0;leafCount<65536 && !result.tree->empty();++leafCount) {
                    if(result.tree->current().chromaOnly){if(decodeChroma())continue;break;}
                    result.followingLeaves.emplace_back();auto& leaf=result.followingLeaves.back();
                    for(unsigned steps=0;steps<32 && !result.tree->empty() && !result.tree->current().chromaOnly;++steps) {
                        const auto task=result.tree->current();const auto& node=task.geometry;
                        activeEntropyOwner=node;
                        publicTree();
                        beginQpNode(node);
                        const auto* left=result.codingMap?result.codingMap->at(int(node.x)-1,int(node.y)):nullptr;
                        const auto* top=result.codingMap?result.codingMap->at(int(node.x),int(node.y)-1):nullptr;
                        const auto split=readSplit(allowedSplits(sequence,node,picture.width,picture.height,picture.codingType==1 || resampled),node,picture.codingType==1,left?left->geometry.height:0,top?top->geometry.width:0,adaptive);
                        if(std::getenv("SQA_SPLIT_DUMP") && picture.doi==5 && node.y<160 && node.x<256) {
                            std::cerr<<"SPLIT x="<<node.x<<" y="<<node.y<<" "<<node.width<<"x"<<node.height
                                <<" -> "<<splitName(split)
                                <<" leftH="<<(left?int(left->geometry.height):-1)
                                <<" topW="<<(top?int(top->geometry.width):-1)<<std::endl;
                        }
                        leaf.path.clear();
                        leaf.path.reserve(task.path.size()+1);
                        for(const auto& ancestor:task.path)leaf.path.push_back(CodingPathNode{ancestor.first,ancestor.second});
                        leaf.path.push_back(CodingPathNode{node,split});
                        if(split==SplitMode::None)break;
                        const auto area=node.width*node.height;
                        const bool eqt=split==SplitMode::EqtVertical || split==SplitMode::EqtHorizontal;
                        unsigned childConstraint=task.constraint;
                        if(!childConstraint && picture.codingType!=1 && ((split!=SplitMode::None && !eqt && area==64) || (eqt && area==128)))
                            childConstraint=adaptive(92,"root_cu_constraint")?1:2;
                        result.tree->expand(split,childConstraint,picture.codingType==1);
                    }
                    if(!leaf.path.empty() && leaf.path.back().split==SplitMode::None) {
                        const auto node=leaf.path.back().geometry;
                        activeEntropyOwner=node;
                        selectPrivacyLeaf(node);
                        consumeMosaic(node);
                        if(withholdPrivate(node)){
                            result.tree->finishCurrent();result.followingLeaves.pop_back();continue;
                        }
                        beginCuQp(node);
                        if((picture.codingType==2 || picture.codingType==3) && reference) {
                            PredictionNeighbors neighbors;
                            const auto* left=result.codingMap?result.codingMap->at(int(node.x)-1,int(node.y)):nullptr;
                            const auto* top=result.codingMap?result.codingMap->at(int(node.x),int(node.y)-1):nullptr;
                            if(left) {
                                neighbors.leftSkip=left->prediction==PredictionClass::Skip;
                                neighbors.leftIntra=left->prediction==PredictionClass::Intra;
                                neighbors.leftRcm=left->rcm;
                            }
                            if(top) {
                                neighbors.topSkip=top->prediction==PredictionClass::Skip;
                                neighbors.topIntra=top->prediction==PredictionClass::Intra;
                                neighbors.topRcm=top->rcm;
                            }
                            const auto predClass=readPredictionClass(node,picture.codingType,result.tree->current().constraint,neighbors,adaptive);
                            if(predClass!=PredictionClass::Intra) {
                                decodeInter(node,predClass,neighbors);
                                result.interLeaves.back().path=leaf.path;
                                const auto& inter=result.interLeaves.back();
                                leaf.reconstructed=ReconstructedLeaf{inter.prediction.y,inter.reconstruction.y};
                                result.codingMap->publish(node,predClass,inter.tools.rcm);
                                result.tree->finishCurrent();
                                continue;
                            }
                            if(!result.intraModeMap)result.intraModeMap.emplace(picture.width,picture.height,privacyMap);
                        }
                        leaf.tools=readIntraToolPrefix(sequence,node,adaptive);
                if(leaf.tools->sawp){
                    const auto leftMode=result.intraModeMap->at(int(node.x)-1,int(node.y)),topMode=result.intraModeMap->at(int(node.x),int(node.y)-1);leaf.sawp=readSawpModes(leftMode?int(*leftMode):-1,topMode?int(*topMode):-1,adaptive,bypass);
                    const auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
                    const bool refine=parameters && parameters->tools.contains("picture_awp_refine_index") && parameters->tools.at("picture_awp_refine_index");
                    leaf.sawpWeights=sawpWeights(node.width,node.height,leaf.sawp->partition,refine);
                    std::array<IntraPredictionTrace,2> sawpTraces;
                    const auto a=ordinaryIntraPrediction(*result.decodedLuma,node.x,node.y,node.width,node.height,leaf.sawp->modes[0],enabled("mipf_enable_flag"),false,false,&sawpTraces[0]),b=ordinaryIntraPrediction(*result.decodedLuma,node.x,node.y,node.width,node.height,leaf.sawp->modes[1],enabled("mipf_enable_flag"),false,false,&sawpTraces[1]);
                    for(std::size_t i=0;i<a.size();++i)leaf.sawpPrediction.push_back((a[i]*leaf.sawpWeights[i]+b[i]*(8-leaf.sawpWeights[i])+4)>>3);
                    const bool combined=!result.tree->current().lumaOnly;
                    if(combined)leaf.combinedChroma=readChromaIntraMode(leaf.sawp->modes[0],enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"),true);
                    {
                        const bool coded=adaptive(150,"ctp_y[0]");bool pictureTs=false;for(const auto& f:picture.syntax.fields)if(f.name=="picture_ts_enable_flag")pictureTs=f.value!=0;
                        const bool enhancedTs=coded && pictureTs && node.width<64 && node.height<64?adaptive(456,"enhanced_ts_flag"):false;
                        if(combined)readCombinedFlags(*leaf.combinedChroma,false);
                        leaf.quantized=readBlock(node.width,node.height,coded,false,true,pictureTs,adaptive,bypass);
                        leaf.transform=readTransformSelection(*leaf.quantized,enabled("ist_enable_flag"),pictureTs,enhancedTs,adaptive);
                        if(combined)for(bool chromaCoded:{leaf.combinedChroma->codedU,leaf.combinedChroma->codedV})leaf.combinedChromaQuantized.push_back(readBlock(node.width/2,node.height/2,chromaCoded,true,true,pictureTs,adaptive,bypass));
                        leaf.dequantized=dequantize(leaf.quantized->matrix,node.width,node.height,currentQp,sequence.bitDepth);
                        if(pictureTs && leaf.transform->ist)leaf.residual=inverseTransformSkip(leaf.dequantized,node.width,node.height,sequence.bitDepth,leaf.transform->ist==2,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt));
                        if(leaf.transform->ist==1 && !pictureTs && !leaf.dequantized.empty() && (node.width==4 || node.width==8 || node.width==16 || node.width==32) && (node.height==4 || node.height==8 || node.height==16 || node.height==32))leaf.residual=inverseDst7Small(leaf.dequantized,node.width,node.height,sequence.bitDepth,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt));
                        if(leaf.transform->ist==0 && !leaf.dequantized.empty() && node.width<=32 && node.height<=32){
                            const bool secondary=leaf.transform->est && enabled("st_enable_flag");
                            if(secondary) leaf.secTrans = inverseSecondary4(leaf.dequantized,node.width,node.height,true,true,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt));
                            leaf.residual=inverseDctSmall(secondary?leaf.secTrans:leaf.dequantized,node.width,node.height,sequence.bitDepth,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt));
                        }
                        if(!leaf.residual.empty()) {
                            ReconstructedLeaf samples;samples.prediction=leaf.sawpPrediction;
                            for(unsigned k=0;k<2;++k){sawpTraces[k].blendWeights=leaf.sawpWeights;if(k)for(auto& weight:sawpTraces[k].blendWeights)weight=8-weight;samples.intra.push_back(std::move(sawpTraces[k]));}
                            for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+leaf.residual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));
                            const auto modeWeights=sawpWeights(node.width,node.height,leaf.sawp->partition,false);
                            for(unsigned y=0;y<node.height;y+=4)for(unsigned x=0;x<node.width;x+=4)result.intraModeMap->publish({node.x+x,node.y+y,4,4,0,false,leaf.sawp->modes[modeWeights[(y+2)*node.width+x+2]>=4?0:1]});
                            result.decodedLuma->publish(node.x,node.y,node.width,node.height,samples.reconstructed);leaf.reconstructed=std::move(samples);
                            auto uPlane=result.decodedU,vPlane=result.decodedV;
                            if(combined) {
                                if(!uPlane)uPlane.emplace(picture.width/2,picture.height/2,sequence.bitDepth);if(!vPlane)vPlane.emplace(picture.width/2,picture.height/2,sequence.bitDepth);
                                constexpr unsigned chromaModes[5]={0,0,24,12,2};const auto cm=leaf.combinedChroma->mode;const unsigned w=node.width/2,h=node.height/2;
                                for(unsigned c=0;c<2;++c){auto& plane=c?*vPlane:*uPlane;ReconstructedLeaf chroma;
                                    if(cm>=5)chroma.prediction=tscpmIntraPrediction(*result.decodedLuma,plane,node.x,node.y,node.x/2,node.y/2,w,h,cm,sequence.bitDepth,false,chroma.captureIntra());
                                    else if(cm==0){const auto p0=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,leaf.sawp->modes[0],enabled("mipf_enable_flag"),false,true,chroma.captureIntra()),p1=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,leaf.sawp->modes[1],enabled("mipf_enable_flag"),false,true,chroma.captureIntra());for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){const auto weight=leaf.sawpWeights[(y*2)*node.width+x*2];chroma.intra[0].blendWeights.push_back(weight);chroma.intra[1].blendWeights.push_back(8-weight);chroma.prediction.push_back((p0[y*w+x]*weight+p1[y*w+x]*(8-weight)+4)>>3);}}
                                    else chroma.prediction=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,chromaModes[cm],enabled("mipf_enable_flag"),false,true,chroma.captureIntra());
                                    const auto qp=chromaQp(currentQp,c?picture.chromaDeltaCr:picture.chromaDeltaCb,sequence.bitDepth);leaf.combinedChromaQps[c]=qp;const auto dq=dequantize(leaf.combinedChromaQuantized[c].matrix,w,h,qp,sequence.bitDepth);const auto residual=inverseDctSmall(dq,w,h,sequence.bitDepth,transformCalculationForCbf(leaf.combinedChromaCalculations[c],leaf.combinedChromaQuantized.at(c).codedBlockFlag));
                                    for(std::size_t i=0;i<chroma.prediction.size();++i)chroma.reconstructed.push_back(unsigned(std::clamp(std::int64_t(chroma.prediction[i])+residual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));plane.publish(node.x/2,node.y/2,w,h,chroma.reconstructed);leaf.combinedChromaDequantized.push_back(dq);leaf.combinedChromaResidual.push_back(residual);leaf.combinedChromaSamples.push_back(std::move(chroma));
                                }
                                result.decodedU=std::move(uPlane);result.decodedV=std::move(vPlane);
                            }
                            result.codingMap->publish(node,PredictionClass::Intra);result.tree->finishCurrent();
                        }
                    }
                }
                if(leaf.tools->dtReached) {
                    leaf.blocks=readIntraPredictionIndices(node,leaf.tools->dt,adaptive);
                    const bool fimcEnabled=parameters && parameters->tools.contains("picture_fimc_enable_flag") && parameters->tools.at("picture_fimc_enable_flag");
                    result.intraModeMap->resolve(leaf.blocks,fimcEnabled?&result.fimc:nullptr);
                    if(!result.tree->current().lumaOnly && leaf.tools->dt.split) {
                        const auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
                        if(sequence.chromaFormat!=1)throw std::runtime_error("Combined DT requires 4:2:0");
                        leaf.combinedChroma=readChromaIntraMode(*leaf.blocks[0].resolvedMode,enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"));
                        leaf.transforms=readDtLumaCtp(node,leaf.tools->dt,adaptive);
                        readCombinedFlags(*leaf.combinedChroma,true);
                        bool pictureTs=false;for(const auto& f:picture.syntax.fields)if(f.name=="picture_ts_enable_flag")pictureTs=f.value!=0;
                        {
                            for(const auto& t:leaf.transforms)leaf.dtQuantized.push_back(readBlock(t.width,t.height,t.coded,false,true,pictureTs,adaptive,bypass));
                            for(bool coded:{leaf.combinedChroma->codedU,leaf.combinedChroma->codedV})leaf.combinedChromaQuantized.push_back(readBlock(node.width/2,node.height/2,coded,true,true,pictureTs,adaptive,bypass));
                            for(const auto& b:leaf.dtQuantized)leaf.dtDequantized.push_back(dequantize(b.matrix,b.width,b.height,currentQp,sequence.bitDepth));
                            if(leaf.dtDequantized.size()==leaf.transforms.size())for(std::size_t i=0;i<leaf.transforms.size();++i) {
                                const auto& t=leaf.transforms[i];
                                const auto pb=std::find_if(leaf.blocks.begin(),leaf.blocks.end(),[&](const auto& b){return t.x>=b.x && t.y>=b.y && t.x+t.width<=b.x+b.width && t.y+t.height<=b.y+b.height;});
                                if(pb==leaf.blocks.end())throw std::runtime_error("Combined DT transform has no prediction owner");
                                const unsigned mode=*pb->resolvedMode;const bool st=enabled("st_enable_flag");
                                const bool left=(t.x>node.x && (!privacyMap || privacyMap->allows(t.x-1,t.y))) || (result.decodedLuma && result.decodedLuma->sample(int(t.x)-1,int(t.y)).has_value());
                                const bool top=(t.y>node.y && (!privacyMap || privacyMap->allows(t.x,t.y-1))) || (result.decodedLuma && result.decodedLuma->sample(int(t.x),int(t.y)-1).has_value());
                                const bool horizontal=st && left && (mode<=2 || (mode>=13 && mode<=32) || mode>=44),vertical=st && top && (mode<=23 || (mode>=34 && mode<=57));
                                const auto& dq=leaf.dtDequantized[i];
                                if(t.width==4 && t.height==4){leaf.dtResidual.push_back(inverseTransform4(dq,sequence.bitDepth,st,transformCalculationAt(leaf.dtCalculations,i,leaf.dtQuantized.at(i).codedBlockFlag)));leaf.dtSecTrans.push_back({});}
                                else if(horizontal || vertical){const auto sec=inverseSecondary4(dq,t.width,t.height,horizontal,vertical,transformCalculationAt(leaf.dtCalculations,i,leaf.dtQuantized.at(i).codedBlockFlag));leaf.dtSecTrans.push_back(sec);leaf.dtResidual.push_back(inverseDctSmall(sec,t.width,t.height,sequence.bitDepth,transformCalculationAt(leaf.dtCalculations,i,leaf.dtQuantized.at(i).codedBlockFlag)));}
                                else{leaf.dtSecTrans.push_back({});leaf.dtResidual.push_back(inverseDctSmall(dq,t.width,t.height,sequence.bitDepth,transformCalculationAt(leaf.dtCalculations,i,leaf.dtQuantized.at(i).codedBlockFlag)));}
                            }
                            constexpr unsigned chromaModes[5]={0,0,24,12,2};const auto cm=leaf.combinedChroma->mode;const unsigned chromaMode=cm==0?*leaf.blocks[0].resolvedMode:(cm<5?chromaModes[cm]:cm);
                            if(leaf.dtResidual.size()==leaf.transforms.size() && chromaMode!=33 && std::all_of(leaf.blocks.begin(),leaf.blocks.end(),[](const auto& b){return b.resolvedMode && *b.resolvedMode!=33;})) {
                                auto yPlane=*result.decodedLuma;
                                auto uPlane=result.decodedU?*result.decodedU:SamplePlane(picture.width/2,picture.height/2,sequence.bitDepth),vPlane=result.decodedV?*result.decodedV:SamplePlane(picture.width/2,picture.height/2,sequence.bitDepth);
                                std::vector<unsigned> modes;for(const auto& t:leaf.transforms){const auto pb=std::find_if(leaf.blocks.begin(),leaf.blocks.end(),[&](const auto& b){return t.x>=b.x && t.y>=b.y && t.x+t.width<=b.x+b.width && t.y+t.height<=b.y+b.height;});modes.push_back(*pb->resolvedMode);}
                                auto ySamples=reconstructDcLeaf(yPlane,node,leaf.transforms,leaf.dtResidual,modes,enabled("mipf_enable_flag"));
                                for(unsigned c=0;c<2;++c){auto& plane=c?vPlane:uPlane;const unsigned w=node.width/2,h=node.height/2;const auto qp=chromaQp(currentQp,c?picture.chromaDeltaCr:picture.chromaDeltaCb,sequence.bitDepth);leaf.combinedChromaQps[c]=qp;const auto dq=dequantize(leaf.combinedChromaQuantized[c].matrix,w,h,qp,sequence.bitDepth);const bool st=enabled("st_enable_flag") && leaf.combinedChroma->secondary;
                                    std::vector<std::int32_t> sec;
                                    if(st && w>=4 && h>=4 && !(w==4 && h==4)) { try { sec=inverseSecondary4(dq,w,h,true,true,transformCalculationForCbf(leaf.combinedChromaCalculations[c],leaf.combinedChromaQuantized.at(c).codedBlockFlag)); } catch(...) {} }
                                    leaf.combinedChromaSecTrans.push_back(sec);
                                    const auto residual=st && w==4 && h==4?inverseTransform4(dq,sequence.bitDepth,true,transformCalculationForCbf(leaf.combinedChromaCalculations[c],leaf.combinedChromaQuantized.at(c).codedBlockFlag)):inverseDctSmall(st && !sec.empty()?sec:dq,w,h,sequence.bitDepth,transformCalculationForCbf(leaf.combinedChromaCalculations[c],leaf.combinedChromaQuantized.at(c).codedBlockFlag));
                                    if(node.x==64 && node.y==224) {
                                        std::fprintf(stderr,"TMPDBG c=%u qp=%d st=%d secondary=%d st_tool=%d w=%u h=%u\n",c,qp,int(st),int(leaf.combinedChroma->secondary),int(enabled("st_enable_flag")),w,h);
                                    }
                                    ReconstructedLeaf samples;if(cm>=5)samples.prediction=tscpmIntraPrediction(yPlane,plane,node.x,node.y,node.x/2,node.y/2,w,h,cm,sequence.bitDepth,false,samples.captureIntra());else samples.prediction=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,chromaMode,enabled("mipf_enable_flag"),false,true,samples.captureIntra());
                                    if(node.x==64 && node.y==224) {
                                        std::fprintf(stderr,"TMPDBG DTchroma node=(%u,%u) c=%u cm=%u chromaMode=%u w=%u h=%u mipf=%d\n",node.x,node.y,c,cm,chromaMode,w,h,int(enabled("mipf_enable_flag")));
                                        if(auto t=samples.captureIntra()){
                                            std::fprintf(stderr,"TMPDBG top(%zu):",t->references.top.size());
                                            for(auto v:t->references.top)std::fprintf(stderr," %u",v);
                                            std::fprintf(stderr,"\nTMPDBG left(%zu):",t->references.left.size());
                                            for(auto v:t->references.left)std::fprintf(stderr," %u",v);
                                            std::fprintf(stderr,"\nTMPDBG origTopAvail:");
                                            for(auto v:t->references.originalTop)std::fprintf(stderr," %s",v?"1":"0");
                                            std::fprintf(stderr,"\nTMPDBG origLeftAvail:");
                                            for(auto v:t->references.originalLeft)std::fprintf(stderr," %s",v?"1":"0");
                                            std::fprintf(stderr,"\nTMPDBG predRow0:");
                                            for(unsigned k=0;k<w;++k)std::fprintf(stderr," %u",samples.prediction[k]);
                                            std::fprintf(stderr,"\nTMPDBG resRow0:");
                                            for(unsigned k=0;k<w;++k)std::fprintf(stderr," %d",residual[k]);
                                            std::fprintf(stderr,"\nTMPDBG qmatrix(%zu):",leaf.combinedChromaQuantized[c].matrix.size());
                                            for(auto v:leaf.combinedChromaQuantized[c].matrix)std::fprintf(stderr," %d",v);
                                            std::fprintf(stderr,"\nTMPDBG dq(%zu):",dq.size());
                                            for(auto v:dq)std::fprintf(stderr," %d",v);
                                            std::fprintf(stderr,"\n");
                                        }
                                    }for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+residual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));plane.publish(node.x/2,node.y/2,w,h,samples.reconstructed);leaf.combinedChromaDequantized.push_back(dq);leaf.combinedChromaResidual.push_back(residual);leaf.combinedChromaSamples.push_back(std::move(samples));
                                }
                                result.codingMap->publish(node,PredictionClass::Intra);*result.decodedLuma=std::move(yPlane);result.decodedU=std::move(uPlane);result.decodedV=std::move(vPlane);leaf.reconstructed=std::move(ySamples);result.tree->finishCurrent();
                            }
                        }
                    }
                    if(!leaf.reconstructed && !result.tree->current().lumaOnly && !leaf.tools->dt.split && leaf.blocks[0].resolvedMode!=33) {
                        const auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
                        if(sequence.chromaFormat!=1)throw std::runtime_error("Combined chroma geometry requires 4:2:0");
                        leaf.combinedChroma=readChromaIntraMode(*leaf.blocks[0].resolvedMode,enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"));
                        bool pictureTs=false;for(const auto& f:picture.syntax.fields)if(f.name=="picture_ts_enable_flag")pictureTs=f.value!=0;
                        leaf.residualPrefix=readUnsplitLumaResidualPrefix(sequence,node,*leaf.blocks[0].resolvedMode,pictureTs,adaptive);
                        readCombinedFlags(*leaf.combinedChroma,!leaf.residualPrefix->ipf && !leaf.residualPrefix->iip);
                        {
                            leaf.quantized=readBlock(node.width,node.height,leaf.residualPrefix->coded,false,true,pictureTs,adaptive,bypass);
                            leaf.transform=readTransformSelection(*leaf.quantized,enabled("ist_enable_flag"),pictureTs,leaf.residualPrefix->enhancedTs,adaptive);
                            for(bool coded:{leaf.combinedChroma->codedU,leaf.combinedChroma->codedV})leaf.combinedChromaQuantized.push_back(readBlock(node.width/2,node.height/2,coded,true,true,pictureTs,adaptive,bypass));
                            leaf.dequantized=dequantize(leaf.quantized->matrix,node.width,node.height,currentQp,sequence.bitDepth);
                            const unsigned cm=leaf.combinedChroma->mode;constexpr unsigned modes[5]={0,0,24,12,2};const unsigned chromaMode=cm==0?*leaf.blocks[0].resolvedMode:(cm<5?modes[cm]:cm);
                            const auto lumaMode=*leaf.blocks[0].resolvedMode;const bool supportedLuma=lumaMode!=33;
                            if(!leaf.dequantized.empty() && node.width>=8 && node.height>=8 && node.width<=64 && node.height<=64 && supportedLuma && chromaMode!=33) {
                                const bool est = enabled("st_enable_flag") && leaf.transform->est;
                                if(est && leaf.transform->ist==0 && node.width>=4 && node.height>=4 && !(node.width==4 && node.height==4)) {
                                    try { leaf.secTrans = inverseSecondary4(leaf.dequantized, node.width, node.height, true, true,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt)); } catch(...) {}
                                }
                                auto transform=[&](const std::vector<std::int32_t>& dq,unsigned w,unsigned h,bool st,unsigned ist,TransformCalculation* calculation){if(pictureTs && ist)return inverseTransformSkip(dq,w,h,sequence.bitDepth,ist==2,calculation);if(ist)return inverseDst7Small(dq,w,h,sequence.bitDepth,calculation);if(st && w==4 && h==4)return inverseTransform4(dq,sequence.bitDepth,true,calculation);return inverseDctSmall(st?inverseSecondary4(dq,w,h,true,true,calculation):dq,w,h,sequence.bitDepth,calculation);};
                                leaf.residual=transform(leaf.dequantized,node.width,node.height,est,leaf.transform->ist,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt));
                                // Prepare all component writes on independent state, so a
                                // failed component cannot publish a partial combined CU.
                                auto yPlane=*result.decodedLuma;
                                auto uPlane=result.decodedU?*result.decodedU:SamplePlane(picture.width/2,picture.height/2,sequence.bitDepth);
                                auto vPlane=result.decodedV?*result.decodedV:SamplePlane(picture.width/2,picture.height/2,sequence.bitDepth);
                                auto reconstruct=[&](SamplePlane& plane,unsigned x,unsigned y,unsigned w,unsigned h,unsigned mode,bool chroma,bool ipf,bool iip,const std::vector<std::int32_t>& residual){ReconstructedLeaf samples;if(chroma && cm>=5)samples.prediction=tscpmIntraPrediction(yPlane,plane,x*2,y*2,x,y,w,h,cm,sequence.bitDepth,ipf,samples.captureIntra());else if(iip)samples.prediction=mode==0?improvedDcIntraPrediction(plane,x,y,w,h,samples.captureIntra()):improvedAngularIntraPrediction(plane,x,y,w,h,mode,enabled("mipf_enable_flag"),samples.captureIntra());else samples.prediction=ordinaryIntraPrediction(plane,x,y,w,h,mode,enabled("mipf_enable_flag"),ipf,chroma,samples.captureIntra());for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+residual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));plane.publish(x,y,w,h,samples.reconstructed);return samples;};
                                auto ySamples=reconstruct(yPlane,node.x,node.y,node.width,node.height,lumaMode,false,leaf.residualPrefix->ipf,leaf.residualPrefix->iip,leaf.residual);
                                const bool chromaIpf=leaf.residualPrefix->ipf && enabled("chroma_ipf_enable_flag");
                                for(unsigned c=0;c<2;++c){const unsigned w=node.width/2,h=node.height/2;const auto qp=chromaQp(currentQp,c?picture.chromaDeltaCr:picture.chromaDeltaCb,sequence.bitDepth);leaf.combinedChromaQps[c]=qp;const auto dq=dequantize(leaf.combinedChromaQuantized[c].matrix,w,h,qp,sequence.bitDepth);const bool chromaSt = enabled("st_enable_flag") && leaf.combinedChroma->secondary;
                                    std::vector<std::int32_t> sec;
                                    if(chromaSt && w>=4 && h>=4 && !(w==4 && h==4)) { try { sec=inverseSecondary4(dq,w,h,true,true,transformCalculationForCbf(leaf.combinedChromaCalculations[c],leaf.combinedChromaQuantized.at(c).codedBlockFlag)); } catch(...) {} }
                                    leaf.combinedChromaSecTrans.push_back(sec);
                                    const auto residual=transform(dq,w,h,chromaSt,false,transformCalculationForCbf(leaf.combinedChromaCalculations[c],leaf.combinedChromaQuantized.at(c).codedBlockFlag));leaf.combinedChromaDequantized.push_back(dq);leaf.combinedChromaResidual.push_back(residual);leaf.combinedChromaSamples.push_back(reconstruct(c?vPlane:uPlane,node.x/2,node.y/2,w,h,chromaMode,true,chromaIpf,false,residual));}
                                result.codingMap->publish(node,PredictionClass::Intra);*result.decodedLuma=std::move(yPlane);result.decodedU=std::move(uPlane);result.decodedV=std::move(vPlane);leaf.reconstructed=std::move(ySamples);result.tree->finishCurrent();
                            }
                        }
                    }
                    if(!leaf.reconstructed && !result.tree->current().lumaOnly && !leaf.tools->dt.split && *leaf.blocks[0].resolvedMode==33) {
                        const auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
                        if(sequence.chromaFormat!=1)throw std::runtime_error("Combined chroma geometry requires 4:2:0");
                        leaf.combinedChroma=readChromaIntraMode(33,enabled("tscpm_enable_flag") || enabled("pmc_enable_flag"),adaptive,bypass,enabled("enhance_tscpm_enable_flag"));
                        const unsigned cm=leaf.combinedChroma->mode;
                        if(cm!=0)readCombinedFlags(*leaf.combinedChroma,true);
                        const auto beforeTrm=engine.consumedBits();
                        const bool trm=engine.stuffing();
                        recordSymbol("aec_ipcm_stuffing_bit",unsigned(trm),std::nullopt,beforeTrm,engine.consumedBits());
                        if(!trm)throw std::runtime_error("IPCM termination bit mismatch");
                        const auto beforePcm=engine.consumedBits();
                        const auto ySamples=readIpcmPlaneSamples(node.width,node.height,sequence.bitDepth);
                        recordSymbol("pcm_coeff",0,std::nullopt,beforePcm,engine.consumedBits());
                        result.decodedLuma->publish(node.x,node.y,node.width,node.height,ySamples);
                        auto uPlane=result.decodedU?*result.decodedU:SamplePlane(picture.width/2,picture.height/2,sequence.bitDepth);
                        auto vPlane=result.decodedV?*result.decodedV:SamplePlane(picture.width/2,picture.height/2,sequence.bitDepth);
                        if(cm==0) {
                            const unsigned cw=node.width/2,ch=node.height/2;
                            const auto uBefore=engine.consumedBits();
                            const auto uSamples=readIpcmPlaneSamples(cw,ch,sequence.bitDepth);
                            recordSymbol("pcm_coeff",1,std::nullopt,uBefore,engine.consumedBits());
                            const auto vBefore=engine.consumedBits();
                            const auto vSamples=readIpcmPlaneSamples(cw,ch,sequence.bitDepth);
                            recordSymbol("pcm_coeff",2,std::nullopt,vBefore,engine.consumedBits());
                            engine.reinitEngine();
                            uPlane.publish(node.x/2,node.y/2,cw,ch,uSamples);
                            vPlane.publish(node.x/2,node.y/2,cw,ch,vSamples);
                            ReconstructedLeaf uLeaf,vLeaf;
                            uLeaf.prediction=uSamples;uLeaf.reconstructed=uSamples;
                            vLeaf.prediction=vSamples;vLeaf.reconstructed=vSamples;
                            leaf.combinedChromaSamples.push_back(std::move(uLeaf));
                            leaf.combinedChromaSamples.push_back(std::move(vLeaf));
                        } else {
                            engine.reinitEngine();
                            bool pictureTs=false;for(const auto& f:picture.syntax.fields)if(f.name=="picture_ts_enable_flag")pictureTs=f.value!=0;
                            for(bool coded:{leaf.combinedChroma->codedU,leaf.combinedChroma->codedV})
                                leaf.combinedChromaQuantized.push_back(readBlock(node.width/2,node.height/2,coded,true,true,pictureTs,adaptive,bypass));
                            const unsigned w=node.width/2,h=node.height/2;
                            constexpr unsigned chromaModes[5]={0,0,24,12,2};const unsigned chromaMode=cm<5?chromaModes[cm]:cm;
                            for(unsigned c=0;c<2;++c){
                                const auto qp=chromaQp(currentQp,c?picture.chromaDeltaCr:picture.chromaDeltaCb,sequence.bitDepth);leaf.combinedChromaQps[c]=qp;
                                const auto dq=dequantize(leaf.combinedChromaQuantized[c].matrix,w,h,qp,sequence.bitDepth);leaf.combinedChromaDequantized.push_back(dq);
                                const bool chromaSt=enabled("st_enable_flag") && leaf.combinedChroma->secondary;
                                std::vector<std::int32_t> sec;
                                if(chromaSt && w>=4 && h>=4 && !(w==4 && h==4)) { try { sec=inverseSecondary4(dq,w,h,true,true,transformCalculationForCbf(leaf.combinedChromaCalculations[c],leaf.combinedChromaQuantized.at(c).codedBlockFlag)); } catch(...) {} }
                                leaf.combinedChromaSecTrans.push_back(sec);
                                const auto residual=inverseDctSmall(chromaSt && !sec.empty()?sec:dq,w,h,sequence.bitDepth,transformCalculationForCbf(leaf.combinedChromaCalculations[c],leaf.combinedChromaQuantized.at(c).codedBlockFlag));
                                leaf.combinedChromaResidual.push_back(residual);
                                auto& plane=c?vPlane:uPlane;
                                ReconstructedLeaf samples;
                                if(cm>=5)samples.prediction=tscpmIntraPrediction(*result.decodedLuma,plane,node.x,node.y,node.x/2,node.y/2,w,h,cm,sequence.bitDepth,false,samples.captureIntra());
                                else samples.prediction=ordinaryIntraPrediction(plane,node.x/2,node.y/2,w,h,chromaMode,enabled("mipf_enable_flag"),false,true,samples.captureIntra());
                                for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+residual[i],std::int64_t(0),(std::int64_t(1)<<sequence.bitDepth)-1)));
                                plane.publish(node.x/2,node.y/2,w,h,samples.reconstructed);
                                leaf.combinedChromaSamples.push_back(std::move(samples));
                            }
                        }
                        result.decodedU=std::move(uPlane);result.decodedV=std::move(vPlane);
                        ReconstructedLeaf leafSamples;
                        leafSamples.prediction=ySamples;
                        leafSamples.reconstructed=ySamples;
                        leaf.reconstructed=std::move(leafSamples);
                        result.codingMap->publish(node,PredictionClass::Intra);
                        result.tree->finishCurrent();
                    }
                    if(!leaf.reconstructed && result.tree->current().lumaOnly && leaf.tools->dt.split) {
                        leaf.transforms=readDtLumaCtp(node,leaf.tools->dt,adaptive);
                        const auto enabled=[&](const char* key){return sequence.tools.contains(key) && sequence.tools.at(key);};
                        bool pictureTs=false;for(const auto& f:picture.syntax.fields)if(f.name=="picture_ts_enable_flag")pictureTs=f.value!=0;
                        for(const auto& t:leaf.transforms)leaf.dtQuantized.push_back(readBlock(t.width,t.height,t.coded,false,true,pictureTs,adaptive,bypass));
                        for(const auto& b:leaf.dtQuantized)leaf.dtDequantized.push_back(dequantize(b.matrix,b.width,b.height,currentQp,sequence.bitDepth));
                        if(leaf.dtDequantized.size()==leaf.transforms.size()) {
                            std::vector<unsigned> modes;
                            for(const auto& t:leaf.transforms){auto pb=std::find_if(leaf.blocks.begin(),leaf.blocks.end(),[&](const auto& b){return t.x>=b.x && t.y>=b.y && t.x+t.width<=b.x+b.width && t.y+t.height<=b.y+b.height;});if(pb==leaf.blocks.end())throw std::runtime_error("DT transform has no prediction owner");modes.push_back(*pb->resolvedMode);}
                            const bool st=enabled("st_enable_flag");
                            for(std::size_t i=0;i<leaf.transforms.size();++i) {
                                const auto& t=leaf.transforms[i];
                                const unsigned mode=modes[i];
                                const bool left=(t.x>node.x && (!privacyMap || privacyMap->allows(t.x-1,t.y))) || (result.decodedLuma && result.decodedLuma->sample(int(t.x)-1,int(t.y)).has_value());
                                const bool top=(t.y>node.y && (!privacyMap || privacyMap->allows(t.x,t.y-1))) || (result.decodedLuma && result.decodedLuma->sample(int(t.x),int(t.y)-1).has_value());
                                const bool horizontal=st && left && (mode<=2 || (mode>=13 && mode<=32) || mode>=44),vertical=st && top && (mode<=23 || (mode>=34 && mode<=57));
                                const auto& dq=leaf.dtDequantized[i];
                                if(t.width==4 && t.height==4){leaf.dtResidual.push_back(inverseTransform4(dq,sequence.bitDepth,st,transformCalculationAt(leaf.dtCalculations,i,leaf.dtQuantized.at(i).codedBlockFlag)));leaf.dtSecTrans.push_back({});}
                                else if(horizontal || vertical){const auto sec=inverseSecondary4(dq,t.width,t.height,horizontal,vertical,transformCalculationAt(leaf.dtCalculations,i,leaf.dtQuantized.at(i).codedBlockFlag));leaf.dtSecTrans.push_back(sec);leaf.dtResidual.push_back(inverseDctSmall(sec,t.width,t.height,sequence.bitDepth,transformCalculationAt(leaf.dtCalculations,i,leaf.dtQuantized.at(i).codedBlockFlag)));}
                                else{leaf.dtSecTrans.push_back({});leaf.dtResidual.push_back(inverseDctSmall(dq,t.width,t.height,sequence.bitDepth,transformCalculationAt(leaf.dtCalculations,i,leaf.dtQuantized.at(i).codedBlockFlag)));}
                            }
                            if(std::all_of(modes.begin(),modes.end(),[](unsigned m){return m!=33;})) {
                                leaf.reconstructed=reconstructDcLeaf(*result.decodedLuma,node,leaf.transforms,leaf.dtResidual,modes,enabled("mipf_enable_flag"));
                                result.codingMap->publish(node,PredictionClass::Intra);result.tree->finishCurrent();
                            }
                        }
                    }
                    if(!leaf.reconstructed && !leaf.tools->dt.split && result.tree->current().lumaOnly && leaf.blocks[0].resolvedMode!=33) {
                        bool pictureTs=false;for(const auto& field:picture.syntax.fields)if(field.name=="picture_ts_enable_flag")pictureTs=field.value!=0;
                        leaf.residualPrefix=readUnsplitLumaResidualPrefix(sequence,node,*leaf.blocks[0].resolvedMode,pictureTs,adaptive);
                        leaf.quantized=readBlock(node.width,node.height,leaf.residualPrefix->coded,false,true,pictureTs,adaptive,bypass);
                        if(leaf.quantized)leaf.transform=readTransformSelection(*leaf.quantized,sequence.tools.contains("ist_enable_flag") && sequence.tools.at("ist_enable_flag"),pictureTs,leaf.residualPrefix->enhancedTs,adaptive);
                        if(leaf.quantized)leaf.dequantized=dequantize(leaf.quantized->matrix,node.width,node.height,currentQp,sequence.bitDepth);
                        if(leaf.transform && !leaf.dequantized.empty() && (node.width==4 || node.width==8 || node.width==16 || node.width==32 || node.width==64) && (node.height==4 || node.height==8 || node.height==16 || node.height==32 || node.height==64)) {
                            const bool secondary=leaf.transform->est && sequence.tools.contains("st_enable_flag") && sequence.tools.at("st_enable_flag");
                            if(pictureTs && leaf.transform->ist)leaf.residual=inverseTransformSkip(leaf.dequantized,node.width,node.height,sequence.bitDepth,leaf.transform->ist==2,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt));
                            else if(leaf.transform->ist==1)leaf.residual=inverseDst7Small(leaf.dequantized,node.width,node.height,sequence.bitDepth,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt));
                            else if(secondary && node.width==4 && node.height==4)leaf.residual=inverseTransform4(leaf.dequantized,sequence.bitDepth,true,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt));
                            else {
                                const auto transformed=secondary?inverseSecondary4(leaf.dequantized,node.width,node.height,true,true,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt)):leaf.dequantized;
                                if(secondary) leaf.secTrans = transformed;
                                leaf.residual=inverseDctSmall(transformed,node.width,node.height,sequence.bitDepth,transformCalculationForCbf(leaf.calculation,leaf.quantized?leaf.quantized->codedBlockFlag:std::nullopt));
                            }
                            if(*leaf.blocks[0].resolvedMode==0 && !leaf.residualPrefix->ipf && !leaf.residualPrefix->iip) {
                                leaf.reconstructed=reconstructDcLeaf(*result.decodedLuma,node,{{node.x,node.y,node.width,node.height,leaf.residualPrefix->coded}},{leaf.residual});
                                result.codingMap->publish(node,PredictionClass::Intra);result.tree->finishCurrent();
                            } else if(*leaf.blocks[0].resolvedMode!=33) {
                                ReconstructedLeaf samples;
                                const bool mipf=sequence.tools.contains("mipf_enable_flag") && sequence.tools.at("mipf_enable_flag");
                                samples.prediction=leaf.residualPrefix->iip?(*leaf.blocks[0].resolvedMode==0?improvedDcIntraPrediction(*result.decodedLuma,node.x,node.y,node.width,node.height,samples.captureIntra()):improvedAngularIntraPrediction(*result.decodedLuma,node.x,node.y,node.width,node.height,*leaf.blocks[0].resolvedMode,mipf,samples.captureIntra())):ordinaryIntraPrediction(*result.decodedLuma,node.x,node.y,node.width,node.height,*leaf.blocks[0].resolvedMode,mipf,leaf.residualPrefix->ipf,false,samples.captureIntra());
                                const auto maximum=(std::int64_t(1)<<sequence.bitDepth)-1;
                                for(std::size_t i=0;i<samples.prediction.size();++i)samples.reconstructed.push_back(unsigned(std::clamp(std::int64_t(samples.prediction[i])+leaf.residual[i],std::int64_t(0),maximum)));
                                result.decodedLuma->publish(node.x,node.y,node.width,node.height,samples.reconstructed);
                                leaf.reconstructed=std::move(samples);result.codingMap->publish(node,PredictionClass::Intra);result.tree->finishCurrent();
                            }
                        }
                    }
                    if(!leaf.reconstructed && !leaf.tools->dt.split && result.tree->current().lumaOnly && *leaf.blocks[0].resolvedMode==33) {
                        const auto beforeTrm=engine.consumedBits();
                        const bool trm=engine.stuffing();
                        recordSymbol("aec_ipcm_stuffing_bit",unsigned(trm),std::nullopt,beforeTrm,engine.consumedBits());
                        if(!trm)throw std::runtime_error("IPCM termination bit mismatch");
                        const auto beforePcm=engine.consumedBits();
                        const auto ySamples=readIpcmPlaneSamples(node.width,node.height,sequence.bitDepth);
                        recordSymbol("pcm_coeff",0,std::nullopt,beforePcm,engine.consumedBits());
                        result.decodedLuma->publish(node.x,node.y,node.width,node.height,ySamples);
                        engine.reinitEngine();
                        ReconstructedLeaf leafSamples;
                        leafSamples.prediction=ySamples;
                        leafSamples.reconstructed=ySamples;
                        leaf.reconstructed=std::move(leafSamples);
                        result.codingMap->publish(node,PredictionClass::Intra);
                        result.tree->finishCurrent();
                    }
                }
            }
                if(!leaf.reconstructed)break;
            }
            };
            decodeTreeLeaves();

            const unsigned totalLcu = patchRegion.width * patchRegion.height;

            for(unsigned lcuIndex=0;lcuIndex<totalLcu;++lcuIndex) {
                publicTree();
                const auto publicTermBefore=engine.consumedBits();
                const bool term=engine.stuffing();
                recordSymbol("aec_lcu_stuffing_bit",unsigned(term),std::nullopt,publicTermBefore,engine.consumedBits());
                if(result.privacyEntropy){
                    engine.selectPrivate(true);
                    const auto before=engine.consumedBits();const bool privateTerm=engine.stuffing();
                    recordSymbol("aec_lcu_stuffing_bit",unsigned(privateTerm),std::nullopt,before,engine.consumedBits());
                    if(privateTerm!=term)throw std::runtime_error("Public/private CTU termination disagrees");
                    publicTree();
                }
                if(term){if(lcuIndex+1!=totalLcu)throw std::runtime_error("Patch entropy terminates before its SPS grid is complete");break;}
                if(lcuIndex+1>=totalLcu)throw std::runtime_error("Missing final patch entropy termination");

                const unsigned nextLcu=lcuIndex+1;
                const unsigned localX=nextLcu%patchRegion.width,localY=nextLcu/patchRegion.width;
                const unsigned lcuX=patchRegion.x+localX;
                const unsigned lcuY=patchRegion.y+localY;
                const unsigned lcuPelX=lcuX*lcuSize;
                const unsigned lcuPelY=lcuY*lcuSize;
                if(localX==0) hmvpTable.clear();

                readLcuQp();
                result.lcuQps.at(lcuY*picWidthInLcu+lcuX)=currentQp;
                const auto patchSao=readSaoLcuParameters(saoFlags,localX,localY,patchRegion.width,result.saoLcus,adaptive,bypass);
                result.saoLcus.push_back(patchSao);
                result.lcuAddresses.push_back(lcuY*picWidthInLcu+lcuX);
                result.lcuFilters.push_back(readLcuFilterControls(picture,adaptive,bypass));
                CodingNode lcuRoot{lcuPelX,lcuPelY,lcuSize,lcuSize,0,true};
                result.tree.emplace(lcuRoot,picture.width,picture.height);

                decodeTreeLeaves();
            }
            }
            if(!result.followingLeaves.empty()) {
                const auto& first=result.followingLeaves.front();
                result.nextLeafPath=first.path;
                result.nextIntraTools=first.tools;
                result.nextIntraBlocks=first.blocks;
                result.nextResidualPrefix=first.residualPrefix;
                result.nextQuantizedBlock=first.quantized;
                result.nextTransformSelection=first.transform;
                result.nextDequantized=first.dequantized;
                result.nextResidual=first.residual;
                result.nextReconstructed=first.reconstructed;
            }
        }
        if(!result.chromaLeaves.empty()){const auto& chroma=result.chromaLeaves.front();result.chromaPrefix=chroma.chromaPrefix;result.chromaQuantized=chroma.chromaQuantized;result.chromaQps=chroma.chromaQps;result.chromaDequantized=chroma.chromaDequantized;result.chromaResidual=chroma.chromaResidual;result.chromaSamples=chroma.chromaSamples;}
        finishCuQp();
        if(qpGroup)result.scuQps=std::move(qpGroup->scuQps);
        else if(parameters && parameters->cuDeltaQp){
            // A picture may mix fixed-QP and CU-DQP patches. Preserve the
            // fixed patch's actual spatial values when the grids are merged.
            const unsigned columns=(picture.width+3)/4,rows=(picture.height+3)/4;
            result.scuQps.assign(std::size_t(columns)*rows,-1);
            for(const auto address:result.lcuAddresses){
                const unsigned x0=(address%picWidthInLcu)*lcuSize,y0=(address/picWidthInLcu)*lcuSize;
                for(unsigned y=y0/4;y<(std::min(picture.height,y0+lcuSize)+3)/4;++y)
                    for(unsigned x=x0/4;x<(std::min(picture.width,x0+lcuSize)+3)/4;++x)
                        result.scuQps.at(std::size_t(y)*columns+x)=int(result.lcuQps.at(address));
            }
        }
        publicTree();
        result.consumedEntropyBits=result.entropy->consumedBits()+(result.privacyEntropy?result.privacyEntropy->consumedBits():0);
        const bool treeFinished = !result.tree || result.tree->empty();
        const bool lcusFinished = result.lcuAddresses.size() == (patchRegion.width * patchRegion.height);
        const unsigned px0 = patchRegion.x * lcuSize;
        const unsigned py0 = patchRegion.y * lcuSize;
        const unsigned px1 = std::min(picture.width, (patchRegion.x + patchRegion.width) * lcuSize);
        const unsigned py1 = std::min(picture.height, (patchRegion.y + patchRegion.height) * lcuSize);
        auto patchPlaneComplete = [](const std::optional<SamplePlane>& plane, unsigned x0, unsigned y0, unsigned x1, unsigned y1) {
            if(!plane) return false;
            for(unsigned y = y0; y < y1; ++y)
                for(unsigned x = x0; x < x1; ++x)
                    if(!plane->sample(int(x), int(y)).has_value()) return false;
            return true;
        };
        const bool patchPlanesComplete = patchPlaneComplete(result.decodedLuma, px0, py0, px1, py1) &&
                                        patchPlaneComplete(result.decodedU, px0/2, py0/2, px1/2, py1/2) &&
                                        patchPlaneComplete(result.decodedV, px0/2, py0/2, px1/2, py1/2);
        result.complete = treeFinished && lcusFinished && patchPlanesComplete;
    }catch(const std::exception& e){result.issues.push_back(e.what());}
    if(result.privacyMap)result.privacyMap->select(2);
    return result;
}
}

