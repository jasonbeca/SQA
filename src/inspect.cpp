#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTextStream>
#include "core/lcu.h"
#include "core/reference_index.h"
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);QTextStream out(stdout),err(stderr);
    const bool headerSummary=app.arguments().size()==3 && app.arguments()[1]=="--header-summary";
    if(!headerSummary && app.arguments().size()!=2){err<<"Usage: sqa_inspect [--header-summary] bitstream\n";return 2;}
    QFile file(app.arguments()[headerSummary?2:1]);if(!file.open(QIODevice::ReadOnly)){err<<file.errorString()<<'\n';return 2;}
    const auto bytes=file.readAll();const auto nals=sqa::scanNals(std::span(reinterpret_cast<const std::uint8_t*>(bytes.constData()),std::size_t(bytes.size())));
    auto codingName=[](sqa::SyntaxCode code){switch(code){case sqa::SyntaxCode::FixedWidth:return QStringLiteral("fixed-width");case sqa::SyntaxCode::UnsignedExpGolomb:return QStringLiteral("ue");case sqa::SyntaxCode::SignedExpGolomb:return QStringLiteral("se");}return QStringLiteral("unknown");};
    auto fieldArray=[&](const auto& source){QJsonArray fields;for(const auto& f:source){QJsonArray offsets;for(auto b:f.fileBytes)offsets.append(qint64(b));fields.append(QJsonObject{{"name",QString::fromStdString(f.name)},{"value",qint64(f.value)},{"coding",codingName(f.code)},{"payloadBit",qint64(f.payloadBit)},{"bits",qint64(f.bitCount)},{"fileBytes",offsets}});}return fields;};
    auto syntaxFields=[&](const sqa::SyntaxReport& syntax){return fieldArray(syntax.fields);};
    QJsonArray list;bool failed=nals.empty();std::map<std::size_t,sqa::Sequence> sequences;
    for(std::size_t ni=0;ni<nals.size();++ni) {
        const auto& nal=nals[ni];
        QJsonObject n{{"offset",qint64(nal.offset)},{"bytes",qint64(nal.size)},{"type",int(nal.type)},{"name",sqa::nalName(nal.type)}};
        QJsonArray issues;for(const auto& issue:nal.issues)issues.append(QString::fromStdString(issue));
        if(!nal.issues.empty())failed=true;
        if(nal.type==7 && nal.completeHeader) {
            const auto sequence=sqa::parseSequence(nal);QJsonArray fields;
            sequences.emplace(ni,sequence);
            for(const auto& f:sequence.syntax.fields) {
                QJsonArray offsets;for(auto b:f.fileBytes)offsets.append(qint64(b));
                fields.append(QJsonObject{{"name",QString::fromStdString(f.name)},{"value",qint64(f.value)},{"coding",codingName(f.code)},{"payloadBit",qint64(f.payloadBit)},{"bits",qint64(f.bitCount)},{"fileBytes",offsets}});
            }
            for(const auto& issue:sequence.syntax.issues)issues.append(QString::fromStdString(issue));
            n["spsComplete"]=sequence.syntax.complete;n["fields"]=fields;
            if(!sequence.syntax.complete)failed=true;
        }
        if(nal.type==6 && nal.completeHeader) {
            const auto sei=sqa::parseSei(nal);
            QJsonArray messages;
            for(const auto& message:sei.messages) {
                QJsonArray fields;
                for(const auto& f:message.fields) {
                    QJsonArray offsets;for(auto b:f.fileBytes)offsets.append(qint64(b));
                    fields.append(QJsonObject{{"name",QString::fromStdString(f.name)},
                                              {"value",qint64(f.value)},
                                              {"coding",codingName(f.code)},
                                              {"payloadBit",qint64(f.payloadBit)},
                                              {"bits",qint64(f.bitCount)},
                                              {"fileBytes",offsets}});
                }
                messages.append(QJsonObject{{"payloadType",int(message.payloadType)},
                                            {"payloadSize",int(message.payloadSize)},
                                            {"payloadName",QString::fromStdString(message.payloadName)},
                                            {"payloadTypeFields",fieldArray(message.payloadTypeFields)},
                                            {"payloadSizeFields",fieldArray(message.payloadSizeFields)},
                                            {"fields",fields}});
            }
            QJsonArray seiIssues;for(const auto& issue:sei.syntax.issues)seiIssues.append(QString::fromStdString(issue));
            n["seiComplete"]=sei.complete;n["seiMessages"]=messages;n["seiIssues"]=seiIssues;
            if(!sei.complete)failed=true;
        }
        n["issues"]=issues;list.append(n);
    }
    const auto parameterIndex=sqa::indexPictureParameters(nals,sequences);
    const auto pictureIndex=sqa::indexPictures(nals,sequences);
    const auto referenceIndex=sqa::indexReferencePictures(nals,sequences,pictureIndex);
    if(headerSummary) {
        QJsonArray headers,patchHeaders,nalHeaders;
        std::vector<std::optional<std::int64_t>> motionDistances(pictureIndex.size());
        for(std::size_t i=0;i<pictureIndex.size();++i) {
            const auto& picture=pictureIndex[i];
            if(referenceIndex[i].logicalDoi && picture.sequenceNal && sequences.contains(*picture.sequenceNal) && picture.prefix.referencePrefixComplete)
                motionDistances[i]=2*(*referenceIndex[i].logicalDoi+picture.prefix.outputDelay-sequences.at(*picture.sequenceNal).outputReorderDelay);
        }
        for(std::size_t i=0;i<std::size_t(list.size());++i) {
            auto n=list[int(i)].toObject();
            const auto type=n.value("type").toInt();
            if(type==8 && parameterIndex.contains(i)) {
                const auto& parameters=parameterIndex.at(i);
                n["fields"]=fieldArray(parameters.syntax.fields);
                n["ppsComplete"]=parameters.syntax.complete;
                QJsonArray ppsIssues;
                for(const auto& issue:parameters.syntax.issues)ppsIssues.append(QString::fromStdString(issue));
                n["issues"]=ppsIssues;
            }
            if(type==6 || type==7 || type==8)nalHeaders.append(n);
        }
        for(std::size_t i=0;i<pictureIndex.size();++i) {
            const auto& p=pictureIndex[i].prefix;QJsonArray refs;
            for(const auto& l:referenceIndex[i].lists) {
                QJsonArray entries;
                for(const auto& r:l) {
                    const auto poc=r.picture && *r.picture<motionDistances.size()?sqa::displayPocFromMotionDistance(motionDistances[*r.picture]):std::nullopt;
                    entries.append(QJsonObject{{"active",r.active},{"library",r.library},{"libraryIndex",r.library?QJsonValue(int(r.libraryIndex)):QJsonValue()},{"targetDoi",r.library?QJsonValue():QJsonValue(qint64(r.logicalDoi))},{"indexedPicture",r.picture?QJsonValue(qint64(*r.picture)):QJsonValue()},{"displayPoc",poc?QJsonValue(qint64(*poc)):QJsonValue()},{"temporalCompatible",r.temporalCompatible?QJsonValue(*r.temporalCompatible):QJsonValue()}});
                }
                refs.append(entries);
            }
            QJsonArray issues;for(const auto& issue:p.syntax.issues)issues.append(QString::fromStdString(issue));
            headers.append(QJsonObject{{"index",qint64(i)},{"headerNal",qint64(pictureIndex[i].headerNal)},{"doi",int(p.doi)},{"type",int(p.codingType)},{"width",int(p.width)},{"height",int(p.height)},{"bitDepth",int(p.bitDepth)},{"syntaxComplete",p.syntax.complete},{"prefixComplete",p.prefixComplete},{"referencePrefixComplete",p.referencePrefixComplete},{"parametersReady",pictureIndex[i].parametersReady},{"qp",p.referencePrefixComplete?QJsonValue(int(p.qp)):QJsonValue()},{"issues",issues},{"syntaxFields",syntaxFields(p.syntax)},{"references",refs}});
            auto header=headers.last().toObject();
            const auto poc=sqa::displayPocFromMotionDistance(motionDistances[i]);
            header["displayPoc"]=poc?QJsonValue(qint64(*poc)):QJsonValue();
            header["motionDistance"]=motionDistances[i]?QJsonValue(qint64(*motionDistances[i])):QJsonValue();
            headers[headers.size()-1]=header;
        }
        for(const auto& entry:sqa::indexPatches(nals,sequences,parameterIndex,pictureIndex)) {
            const auto& p=entry.header;QJsonArray issues;
            for(const auto& issue:p.syntax.issues)issues.append(QString::fromStdString(issue));
            patchHeaders.append(QJsonObject{{"nal",qint64(entry.nal)},{"picture",entry.picture?QJsonValue(qint64(*entry.picture)):QJsonValue()},{"headerComplete",p.headerComplete},{"index",int(p.index)},{"qp",int(p.qp)},{"fixedQp",p.fixedQp},{"patchSao",QJsonArray{p.sao[0],p.sao[1],p.sao[2]}},{"entropyFileByte",p.entropyFileByte?QJsonValue(qint64(*p.entropyFileByte)):QJsonValue()},{"issues",issues},{"syntaxFields",syntaxFields(p.syntax)}});
        }
        out<<QJsonDocument(QJsonObject{{"bytes",qint64(bytes.size())},{"nals",nalHeaders},{"pictures",headers},{"patches",patchHeaders}}).toJson(QJsonDocument::Compact)<<'\n';
        return 0;
    }
    for(const auto& [index,p]:parameterIndex) {
        auto n=list[int(index)].toObject();QJsonArray fields,issues=n["issues"].toArray();
        for(const auto& f:p.syntax.fields) {
            QJsonArray offsets;for(auto b:f.fileBytes)offsets.append(qint64(b));
            fields.append(QJsonObject{{"name",QString::fromStdString(f.name)},{"value",qint64(f.value)},{"coding",codingName(f.code)},{"payloadBit",qint64(f.payloadBit)},{"bits",qint64(f.bitCount)},{"fileBytes",offsets}});
        }
        for(const auto& issue:p.syntax.issues)issues.append(QString::fromStdString(issue));
        n["ppsComplete"]=p.syntax.complete;n["fields"]=fields;n["issues"]=issues;list[int(index)]=n;
        if(!p.syntax.complete)failed=true;
    }
    QJsonArray frames;
    for(const auto& entry:pictureIndex) {
        const auto& p=entry.prefix;QJsonArray issues;for(const auto& i:p.syntax.issues)issues.append(QString::fromStdString(i));
        QJsonArray refs;
        for(unsigned list=0;list<2;++list) {
            QJsonArray entries;
            for(const auto& ref:p.references[list])entries.append(QJsonObject{{"library",ref.library},{"deltaDoi",qint64(ref.deltaDoi)},{"libraryIndex",int(ref.libraryIndex)}});
            refs.append(QJsonObject{{"fromSequence",p.referencesFromSequence[list]},{"setIndex",int(p.referenceSetIndex[list])},{"active",int(p.activeReferences[list])},{"entries",entries}});
        }
        frames.append(QJsonObject{{"headerNal",qint64(entry.headerNal)},{"prefixComplete",p.prefixComplete},{"referencePrefixComplete",p.referencePrefixComplete},{"qp",p.referencePrefixComplete?QJsonValue(int(p.qp)):QJsonValue()},{"referenceLists",refs},{"doi",int(p.doi)},{"type",int(p.codingType)},{"width",int(p.width)},{"height",int(p.height)},{"issues",issues},{"syntaxFields",syntaxFields(p.syntax)}});
        auto frame=frames.last().toObject();
        frame["sequenceNal"]=entry.sequenceNal?QJsonValue(qint64(*entry.sequenceNal)):QJsonValue();
        frame["parametersNal"]=entry.parametersNal?QJsonValue(qint64(*entry.parametersNal)):QJsonValue();
        frame["parametersReady"]=entry.parametersReady;
        frame["filterPrefixComplete"]=p.filterPrefixComplete;
        frame["esaoPrefixComplete"]=p.esaoPrefixComplete;
        QJsonArray esao;
        for(const auto& component:p.esao) {
            QJsonArray sets;
            for(const auto& set:component.sets) {
                QJsonArray coeff;for(auto value:set.coefficients)coeff.append(value);
                sets.append(QJsonObject{{"adaptive",int(set.adaptive)},{"lumaType",int(set.lumaType)},{"bandMode",set.bandMode},{"startBand",int(set.startBand)},{"coefficients",coeff}});
            }
            esao.append(QJsonObject{{"enabled",component.enabled},{"lcuControl",component.lcuControl},{"sets",sets}});
        }
        frame["esao"]=esao;
        frame["ccsaoPrefixComplete"]=p.ccsaoPrefixComplete;
        QJsonArray ccsao;
        for(const auto& component:p.ccsao) {
            QJsonArray sets;
            for(const auto& set:component.sets) {
                QJsonArray offsets;for(auto value:set.offsets)offsets.append(value);
                sets.append(QJsonObject{{"edgeMode",set.edgeMode},{"candidate",int(set.candidate)},{"lumaBands",int(set.lumaBands)},{"chromaBands",int(set.chromaBands)},{"edgeType",int(set.edgeType)},{"edgeBandIndex",int(set.edgeBandIndex)},{"edgeThreshold",int(set.edgeThreshold)},{"offsets",offsets}});
            }
            ccsao.append(QJsonObject{{"enabled",component.enabled},{"lcuControl",component.lcuControl},{"sets",sets}});
        }
        frame["ccsao"]=ccsao;
        frame["alfPrefixComplete"]=p.alfPrefixComplete;
        frame["headerComplete"]=p.syntax.complete;
        QJsonArray alfEnabled;for(bool enabled:p.alf.enabled)alfEnabled.append(enabled);
        frame["alfEnabled"]=alfEnabled;
        auto alfFilter=[](const sqa::AlfFilter& filter){QJsonArray coeff;for(auto value:filter.coefficients)coeff.append(value);return QJsonObject{{"shift",int(filter.shift)},{"coefficients",coeff}};};
        QJsonArray lumaFilters,chromaFilters,regionStarts;
        for(const auto& f:p.alf.luma)lumaFilters.append(alfFilter(f));
        for(const auto& f:p.alf.chroma)chromaFilters.append(alfFilter(f));
        for(auto region:p.alf.regionStarts)regionStarts.append(int(region));
        frame["alf"]=QJsonObject{{"enhanced",p.alf.enhanced},{"regionOrder",int(p.alf.regionOrder)},{"regionStarts",regionStarts},{"lumaFilters",lumaFilters},{"chromaFilters",chromaFilters}};
        QJsonArray contextIssues;for(const auto& issue:entry.contextIssues)contextIssues.append(QString::fromStdString(issue));frame["contextIssues"]=contextIssues;
        frames[frames.size()-1]=frame;
        if(!p.referencePrefixComplete || !p.syntax.issues.empty() || !entry.parametersReady)failed=true;
    }
    QJsonArray patches;bool anyPictureDecoded=false;
    for(std::size_t i=0;i<referenceIndex.size();++i){
        auto frame=frames[int(i)].toObject();const auto& refs=referenceIndex[i];
        frame["logicalDoi"]=refs.logicalDoi?QJsonValue(qint64(*refs.logicalDoi)):QJsonValue();
        QJsonArray lists;
        for(const auto& list:refs.lists){QJsonArray entries;for(const auto& r:list)entries.append(QJsonObject{{"library",r.library},{"active",r.active},{"targetDoi",r.library?QJsonValue():QJsonValue(qint64(r.logicalDoi))},{"libraryIndex",r.library?QJsonValue(int(r.libraryIndex)):QJsonValue()},{"indexedPicture",r.picture?QJsonValue(qint64(*r.picture)):QJsonValue()},{"referenceMarkedAssumingSuccessfulDecode",r.referenceMarked?QJsonValue(*r.referenceMarked):QJsonValue()},{"temporalCompatible",r.temporalCompatible?QJsonValue(*r.temporalCompatible):QJsonValue()}});lists.append(entries);}
        frame["indexedReferenceLists"]=lists;frames[int(i)]=frame;
    }
    for(const auto& entry:sqa::indexPatches(nals,sequences,parameterIndex,pictureIndex)) {
        const auto& p=entry.header;QJsonArray issues;for(const auto& issue:p.syntax.issues)issues.append(QString::fromStdString(issue));
        patches.append(QJsonObject{{"nal",qint64(entry.nal)},{"picture",entry.picture?QJsonValue(qint64(*entry.picture)):QJsonValue()},{"headerComplete",p.headerComplete},{"index",int(p.index)},{"qp",int(p.qp)},{"fixedQp",p.fixedQp},{"patchSaoY",p.sao[0]},{"patchSaoCb",p.sao[1]},{"patchSaoCr",p.sao[2]},{"entropyPayloadByte",qint64(p.entropyPayloadByte)},{"entropyFileByte",p.entropyFileByte?QJsonValue(qint64(*p.entropyFileByte)):QJsonValue()},{"issues",issues},{"syntaxFields",syntaxFields(p.syntax)}});
        if(!p.headerComplete)failed=true;
        if(p.headerComplete && entry.picture) {
            const auto& pic=pictureIndex[*entry.picture];
            if(pic.sequenceNal) {
                std::optional<sqa::ScaledTemporalMotionPlane> temporalMotion;
                if(pic.prefix.codingType==2 && *entry.picture<referenceIndex.size()) {
                    const auto& list0=referenceIndex[*entry.picture].lists[0];
                    const auto active=std::find_if(list0.begin(),list0.end(),[](const auto& r){return r.active && r.picture.has_value();});
                    if(active!=list0.end() && *active->picture<pictureIndex.size() && pictureIndex[*active->picture].prefix.codingType==1 && pictureIndex[*active->picture].prefix.width==pic.prefix.width && pictureIndex[*active->picture].prefix.height==pic.prefix.height)
                        temporalMotion.emplace(pic.prefix.width,pic.prefix.height);
                }
                const auto prefix=sqa::decodeFirstLcuPrefix(nals[entry.nal],p,sequences.at(*pic.sequenceNal),pic.prefix,pic.parametersReady?&parameterIndex.at(*pic.parametersNal):nullptr,temporalMotion?&*temporalMotion:nullptr);
                QJsonArray symbols,issues;
                for(const auto& s:prefix.symbols)symbols.append(QJsonObject{{"name",QString::fromStdString(s.name)},{"bin",int(s.value)},{"context",s.context?QJsonValue(int(*s.context)):QJsonValue()},{"readBitsBefore",qint64(s.readBitsBefore)},{"readBitsAfter",qint64(s.readBitsAfter)}});
                for(const auto& issue:prefix.issues)issues.append(QString::fromStdString(issue));
                auto object=patches.last().toObject();object["firstLcuFilterPrefix"]=QJsonObject{{"complete",prefix.complete},{"symbols",symbols},{"issues",issues},{"readEntropyBits",qint64(prefix.consumedEntropyBits)},{"blockDecoding",prefix.decodedLuma && prefix.decodedLuma->readyCount()>0}};patches[patches.size()-1]=object;
                if(prefix.rootSplit){object["firstRootSplit"]=sqa::splitName(*prefix.rootSplit);patches[patches.size()-1]=object;}
                QJsonArray path;
                for(const auto& node:prefix.firstLeafPath)path.append(QJsonObject{{"x",int(node.geometry.x)},{"y",int(node.geometry.y)},{"width",int(node.geometry.width)},{"height",int(node.geometry.height)},{"depth",int(node.geometry.depth)},{"cuDepth",int(node.geometry.cuDepth)},{"split",sqa::splitName(node.split)}});
                object["firstLeafPath"]=path;object["firstLeafReached"]=prefix.firstLeafReached;object["predictionConstraint"]=int(prefix.predictionConstraint);patches[patches.size()-1]=object;
                QJsonArray nextPath;for(const auto& n:prefix.nextLeafPath)nextPath.append(QJsonObject{{"x",int(n.geometry.x)},{"y",int(n.geometry.y)},{"width",int(n.geometry.width)},{"height",int(n.geometry.height)},{"depth",int(n.geometry.depth)},{"cuDepth",int(n.geometry.cuDepth)},{"split",sqa::splitName(n.split)}});
                object["nextLeafPath"]=nextPath;patches[patches.size()-1]=object;
                QJsonArray nextModes;for(const auto& b:prefix.nextIntraBlocks)nextModes.append(QJsonObject{{"x",int(b.x)},{"y",int(b.y)},{"width",int(b.width)},{"height",int(b.height)},{"modeIndex",int(b.modeIndex)},{"resolvedMode",b.resolvedMode?QJsonValue(int(*b.resolvedMode)):QJsonValue()}});
                object["nextIntraPredictionBlocks"]=nextModes;patches[patches.size()-1]=object;
                if(prefix.chromaPrefix){const auto& c=*prefix.chromaPrefix;QJsonArray matrices;for(const auto& b:prefix.chromaQuantized){QJsonArray m;for(auto v:b.matrix)m.append(v);matrices.append(m);}object["chroma"]=QJsonObject{{"lumaMode",int(c.lumaMode)},{"modeIndex",int(c.modeIndex)},{"mode",int(c.mode)},{"codedU",c.codedU},{"codedV",c.codedV},{"secondary",c.secondary},{"quantized",matrices}};}if(prefix.chromaPrefix){auto c=object["chroma"].toObject();QJsonArray qp,dq,residual,prediction,pixels;for(auto v:prefix.chromaQps)qp.append(int(v));for(const auto& b:prefix.chromaDequantized){QJsonArray a;for(auto v:b)a.append(v);dq.append(a);}for(const auto& b:prefix.chromaResidual){QJsonArray a;for(auto v:b)a.append(v);residual.append(a);}for(const auto& b:prefix.chromaSamples){QJsonArray a,p;for(auto v:b.prediction)a.append(int(v));for(auto v:b.reconstructed)p.append(int(v));prediction.append(a);pixels.append(p);}c["qp"]=qp;c["dequantized"]=dq;c["residual"]=residual;c["prediction"]=prediction;c["pixels"]=pixels;object["chroma"]=c;}QJsonArray chromaLeaves;for(const auto& leaf:prefix.chromaLeaves){QJsonObject c{{"x",int(leaf.geometry.x)},{"y",int(leaf.geometry.y)},{"width",int(leaf.geometry.width/2)},{"height",int(leaf.geometry.height/2)}};if(leaf.chromaPrefix)c["mode"]=int(leaf.chromaPrefix->mode);QJsonArray prediction,pixels,quantized,dequantized,residual,transformBlocks,qps,coded;for(std::size_t component=0;component<leaf.chromaQuantized.size();++component){const auto& block=leaf.chromaQuantized[component];QJsonArray matrix;for(auto v:block.matrix)matrix.append(v);quantized.append(matrix);transformBlocks.append(QJsonObject{{"component",int(component+1)},{"x",int(leaf.geometry.x/2)},{"y",int(leaf.geometry.y/2)},{"width",int(block.width)},{"height",int(block.height)}});if(component<leaf.chromaDequantized.size()){QJsonArray a;for(auto v:leaf.chromaDequantized[component])a.append(v);dequantized.append(a);}if(component<leaf.chromaResidual.size()){QJsonArray a;for(auto v:leaf.chromaResidual[component])a.append(v);residual.append(a);}if(component<leaf.chromaQps.size())qps.append(int(leaf.chromaQps[component]));if(component<leaf.codedBlockFlags.size() && leaf.codedBlockFlags[component])coded.append(*leaf.codedBlockFlags[component]);else coded.append(QJsonValue());}for(const auto& b:leaf.chromaSamples){QJsonArray a,p;for(auto v:b.prediction)a.append(int(v));for(auto v:b.reconstructed)p.append(int(v));prediction.append(a);pixels.append(p);}c["transformBlocks"]=transformBlocks;c["quantized"]=quantized;c["dequantized"]=dequantized;c["residual"]=residual;c["qp"]=qps;c["codedBlockFlags"]=coded;c["prediction"]=prediction;c["pixels"]=pixels;chromaLeaves.append(c);}object["chromaLeaves"]=chromaLeaves;QJsonArray firstLeafChromaStages;if(!prefix.firstLeafPath.empty()){const auto& g=prefix.firstLeafPath.back().geometry;for(std::size_t c=0;c<prefix.firstLeafChromaQuantized.size();++c){const auto& b=prefix.firstLeafChromaQuantized[c];QJsonArray q,dq,res;if(c<prefix.firstLeafChromaDequantized.size())for(auto v:prefix.firstLeafChromaDequantized[c])dq.append(v);if(c<prefix.firstLeafChromaResidual.size())for(auto v:prefix.firstLeafChromaResidual[c])res.append(v);for(auto v:b.matrix)q.append(v);firstLeafChromaStages.append(QJsonObject{{"component",int(c+1)},{"x",int(g.x/2)},{"y",int(g.y/2)},{"width",int(b.width)},{"height",int(b.height)},{"quantized",q},{"dequantized",dq},{"residual",res}});}}object["firstLeafChromaStages"]=firstLeafChromaStages;QJsonArray following;
                for(const auto& leaf:prefix.followingLeaves){QJsonObject item;if(!leaf.path.empty()){const auto& n=leaf.path.back().geometry;item["x"]=int(n.x);item["y"]=int(n.y);item["width"]=int(n.width);item["height"]=int(n.height);}QJsonArray modes,modeBlocks;for(const auto& b:leaf.blocks){modes.append(b.resolvedMode?QJsonValue(int(*b.resolvedMode)):QJsonValue());modeBlocks.append(QJsonObject{{"x",int(b.x)},{"y",int(b.y)},{"width",int(b.width)},{"height",int(b.height)},{"modeIndex",int(b.modeIndex)},{"extended",b.extended},{"resolvedMode",b.resolvedMode?QJsonValue(int(*b.resolvedMode)):QJsonValue()}});}item["modes"]=modes;item["modeBlocks"]=modeBlocks;item["reconstructed"]=leaf.reconstructed.has_value();if(leaf.transform){item["ist"]=int(leaf.transform->ist);item["est"]=leaf.transform->est;}if(leaf.reconstructed){QJsonArray prediction,pixels;for(auto v:leaf.reconstructed->prediction)prediction.append(int(v));for(auto v:leaf.reconstructed->reconstructed)pixels.append(int(v));item["prediction"]=prediction;item["pixels"]=pixels;}if(leaf.sawp){const auto& s=*leaf.sawp;item["sawp"]=QJsonObject{{"partition",int(s.partition)},{"index0",int(s.index0)},{"index1",int(s.index1)},{"mode0",int(s.modes[0])},{"mode1",int(s.modes[1])}};}if(leaf.sawp){QJsonArray p,w;for(auto v:leaf.sawpPrediction)p.append(int(v));for(auto v:leaf.sawpWeights)w.append(int(v));item["sawpPrediction"]=p;item["sawpWeights"]=w;}if(leaf.combinedChroma){const auto& c=*leaf.combinedChroma;QJsonArray q;for(const auto& b:leaf.combinedChromaQuantized){QJsonArray a;for(auto v:b.matrix)a.append(v);q.append(a);}item["combinedChroma"]=QJsonObject{{"mode",int(c.mode)},{"codedU",c.codedU},{"codedV",c.codedV},{"secondary",c.secondary},{"quantized",q}};}if(leaf.combinedChroma){auto c=item["combinedChroma"].toObject();QJsonArray prediction,pixels,transformBlocks,quantized,dequantized,residual;for(std::size_t component=0;component<leaf.combinedChromaQuantized.size();++component){const auto& b=leaf.combinedChromaQuantized[component];QJsonArray q,dq,r;for(auto v:b.matrix)q.append(v);if(component<leaf.combinedChromaDequantized.size())for(auto v:leaf.combinedChromaDequantized[component])dq.append(v);if(component<leaf.combinedChromaResidual.size())for(auto v:leaf.combinedChromaResidual[component])r.append(v);const unsigned x=item.value("x").toInt(),y=item.value("y").toInt();transformBlocks.append(QJsonObject{{"component",int(component+1)},{"x",int(x/2)},{"y",int(y/2)},{"width",int(b.width)},{"height",int(b.height)}});quantized.append(q);dequantized.append(dq);residual.append(r);}for(const auto& b:leaf.combinedChromaSamples){QJsonArray p,r;for(auto v:b.prediction)p.append(int(v));for(auto v:b.reconstructed)r.append(int(v));prediction.append(p);pixels.append(r);}c["transformBlocks"]=transformBlocks;c["quantized"]=quantized;c["dequantized"]=dequantized;c["residual"]=residual;c["prediction"]=prediction;c["pixels"]=pixels;item["combinedChroma"]=c;}QJsonArray dtQ,dtDq;for(const auto& b:leaf.dtQuantized){QJsonArray a;for(auto v:b.matrix)a.append(v);dtQ.append(a);}for(const auto& b:leaf.dtDequantized){QJsonArray a;for(auto v:b)a.append(v);dtDq.append(a);}item["dtQuantized"]=dtQ;item["dtDequantized"]=dtDq;QJsonArray dtR;for(const auto& b:leaf.dtResidual){QJsonArray a;for(auto v:b)a.append(v);dtR.append(a);}item["dtResidual"]=dtR;QJsonArray transformBlocks;for(const auto& t:leaf.transforms)transformBlocks.append(QJsonObject{{"x",int(t.x)},{"y",int(t.y)},{"width",int(t.width)},{"height",int(t.height)},{"hasNonzeroCoefficients",t.coded}});item["lumaTransformBlocks"]=transformBlocks;if(leaf.quantized){QJsonArray q;for(auto v:leaf.quantized->matrix)q.append(v);item["quantizedMatrix"]=q;item["quantizedWidth"]=int(leaf.quantized->width);item["quantizedHeight"]=int(leaf.quantized->height);}QJsonArray dtSec;for(const auto& b:leaf.dtSecTrans){QJsonArray a;for(auto v:b)a.append(v);dtSec.append(a);}item["dtSecTrans"]=dtSec;QJsonArray secTrans;for(auto v:leaf.secTrans)secTrans.append(v);item["secTrans"]=secTrans;QJsonArray dq,residual;for(auto v:leaf.dequantized)dq.append(v);for(auto v:leaf.residual)residual.append(v);item["dequantized"]=dq;item["residual"]=residual;following.append(item);}
                object["followingLeaves"]=following;object["intraTreeTraversalComplete"]=prefix.tree && prefix.tree->empty();if(prefix.tree && !prefix.tree->empty()){const auto& n=prefix.tree->current();object["currentTraversalNode"]=QJsonObject{{"x",int(n.geometry.x)},{"y",int(n.geometry.y)},{"width",int(n.geometry.width)},{"height",int(n.geometry.height)},{"chromaOnly",n.chromaOnly}};}QJsonObject planes;auto addPlane=[&](const char* name,const std::optional<sqa::SamplePlane>& plane){if(!plane)return;QJsonObject p{{"width",int(plane->width())},{"height",int(plane->height())},{"ready",qint64(plane->readyCount())},{"complete",plane->complete()}};if(plane->complete()){QJsonArray pixels;for(auto v:plane->samples())pixels.append(int(v));p["pixels"]=pixels;}planes[name]=p;};addPlane("Y",prefix.decodedLuma);addPlane("U",prefix.decodedU);addPlane("V",prefix.decodedV);object["decodedPlanes"]=planes;const bool pictureDecoded=prefix.decodedLuma && prefix.decodedLuma->complete() && prefix.decodedU && prefix.decodedU->complete() && prefix.decodedV && prefix.decodedV->complete() && prefix.tree && prefix.tree->empty();object["pictureDecodedBeforeFilters"]=pictureDecoded;anyPictureDecoded=anyPictureDecoded || pictureDecoded;patches[patches.size()-1]=object;
                if(prefix.nextResidualPrefix){const auto& p=*prefix.nextResidualPrefix;object["nextResidualPrefix"]=QJsonObject{{"ipf",p.ipf},{"iip",p.iip},{"coded",p.coded},{"enhancedTs",p.enhancedTs}};}
                if(prefix.nextQuantizedBlock){QJsonArray matrix;for(auto value:prefix.nextQuantizedBlock->matrix)matrix.append(value);object["nextQuantizedMatrix"]=matrix;}patches[patches.size()-1]=object;
                if(prefix.nextTransformSelection){const auto& t=*prefix.nextTransformSelection;object["nextTransformSelection"]=QJsonObject{{"ist",int(t.ist)},{"est",t.est}};patches[patches.size()-1]=object;}
                QJsonArray nextDq,nextRes;for(auto v:prefix.nextDequantized)nextDq.append(v);for(auto v:prefix.nextResidual)nextRes.append(v);object["nextDequantizedMatrix"]=nextDq;object["nextResidualMatrix"]=nextRes;
                if(prefix.nextReconstructed){QJsonArray pred,rec;for(auto v:prefix.nextReconstructed->prediction)pred.append(int(v));for(auto v:prefix.nextReconstructed->reconstructed)rec.append(int(v));object["nextLeafSamples"]=QJsonObject{{"prediction",pred},{"reconstructedBeforeFilters",rec}};}patches[patches.size()-1]=object;
                object["firstLeafComponent"]=prefix.firstLeafReached?QJsonValue(prefix.firstLeafLumaOnly?"LUMA":"LUMA_CHROMA"):QJsonValue();
                if(prefix.deferredChroma){const auto& c=*prefix.deferredChroma;object["deferredChroma"]=QJsonObject{{"x",int(c.x)},{"y",int(c.y)},{"width",int(c.width)},{"height",int(c.height)},{"decoded",false}};}
                patches[patches.size()-1]=object;
                if(prefix.firstPrediction){object["firstPredictionClass"]=sqa::predictionName(*prefix.firstPrediction);patches[patches.size()-1]=object;}
                if(prefix.skipTools){const auto& t=*prefix.skipTools;object["skipToolPrefix"]=QJsonObject{{"advanced",t.advanced},{"etmvp",t.etmvp},{"awp",t.awp},{"affine",t.affine},{"affineUmve",t.affineUmve},{"candidateIndexParsed",prefix.etmvpCandidate.has_value()}};patches[patches.size()-1]=object;}
                if(prefix.etmvpCandidate){
                    object["etmvpCandidateIndex"]=int(*prefix.etmvpCandidate);object["motionDerivationComplete"]=prefix.etmvpMotion.has_value();
                    if(prefix.etmvpMotion){const auto& m=*prefix.etmvpMotion;QJsonArray offsets,cells;for(auto offset:m.candidateOffsets)offsets.append(int(offset));for(unsigned y=0;y<m.heightInScu;++y)for(unsigned x=0;x<m.widthInScu;++x){const auto& s=m.at(x,y);cells.append(QJsonObject{{"x4",int(x)},{"y4",int(y)},{"ref0",s.refIndex[0]},{"mv0x",s.mv[0].x},{"mv0y",s.mv[0].y},{"ref1",s.refIndex[1]},{"mv1x",s.mv[1].x},{"mv1y",s.mv[1].y}});}object["etmvpMotion"]=QJsonObject{{"widthIn4",int(m.widthInScu)},{"heightIn4",int(m.heightInScu)},{"referenceX",int(m.referenceX)},{"referenceY",int(m.referenceY)},{"selectedOffset",int(m.selectedOffset)},{"candidateOffsets",offsets},{"cells",cells}};}
                    patches[patches.size()-1]=object;
                }
                if(prefix.intraTools){const auto& t=*prefix.intraTools;object["intraToolPrefix"]=QJsonObject{{"sawp",t.sawp},{"dtReached",t.dtReached},{"dtSplit",t.dt.split},{"dtHorizontal",t.dt.horizontal},{"dtQuarter",t.dt.quarter},{"dtAsymmetric",t.dt.asymmetric},{"predictionModesDecoded",!prefix.intraBlocks.empty() && std::all_of(prefix.intraBlocks.begin(),prefix.intraBlocks.end(),[](const auto& b){return b.resolvedMode.has_value();})}};patches[patches.size()-1]=object;}
                QJsonArray predictionBlocks;for(const auto& b:prefix.intraBlocks)predictionBlocks.append(QJsonObject{{"x",int(b.x)},{"y",int(b.y)},{"width",int(b.width)},{"height",int(b.height)},{"modeIndex",int(b.modeIndex)},{"extended",b.extended},{"resolvedMode",b.resolvedMode?QJsonValue(int(*b.resolvedMode)):QJsonValue()}});
                object["intraPredictionBlocks"]=predictionBlocks;patches[patches.size()-1]=object;
                QJsonArray transforms;for(const auto& b:prefix.lumaTransforms)transforms.append(QJsonObject{{"x",int(b.x)},{"y",int(b.y)},{"width",int(b.width)},{"height",int(b.height)},{"hasNonzeroCoefficients",b.coded},{"coefficientsDecoded",false}});
                object["lumaTransformBlocks"]=transforms;patches[patches.size()-1]=object;
                if(prefix.firstCodedScanRegion){const auto& r=*prefix.firstCodedScanRegion;object["firstCodedScanRegion"]=QJsonObject{{"right",int(r.x)},{"bottom",int(r.y)}};patches[patches.size()-1]=object;}
                QJsonArray significance;for(const auto& c:prefix.firstCoefficientGroup)significance.append(QJsonObject{{"x",int(c.x)},{"y",int(c.y)},{"significant",c.significant},{"inferred",c.inferred}});
                object["firstCoefficientGroup"]=significance;patches[patches.size()-1]=object;
                QJsonArray coefficients;for(const auto& c:prefix.firstQuantizedCoefficients)coefficients.append(QJsonObject{{"x",int(c.x)},{"y",int(c.y)},{"value",c.value}});
                object["firstGroupQuantizedCoefficients"]=coefficients;patches[patches.size()-1]=object;
                QJsonArray quantizedBlocks;
                for(std::size_t i=0;i<prefix.quantizedBlocks.size();++i){const auto& b=prefix.quantizedBlocks[i];QJsonArray matrix;for(auto value:b.matrix)matrix.append(value);quantizedBlocks.append(QJsonObject{{"transformIndex",int(i)},{"width",int(b.width)},{"height",int(b.height)},{"matrix",matrix},{"coefficientsDecoded",true}});}
                object["quantizedBlocks"]=quantizedBlocks;patches[patches.size()-1]=object;
                QJsonArray dequantized;for(const auto& block:prefix.dequantizedBlocks){QJsonArray matrix;for(auto value:block)matrix.append(value);dequantized.append(matrix);}
                object["dequantizedMatrices"]=dequantized;patches[patches.size()-1]=object;
                QJsonArray residuals;for(const auto& block:prefix.residualBlocks){QJsonArray matrix;for(auto value:block)matrix.append(value);residuals.append(matrix);}
                object["residualMatrices"]=residuals;patches[patches.size()-1]=object;
                if(prefix.reconstructedLeaf){QJsonArray prediction,reconstructed;for(auto v:prefix.reconstructedLeaf->prediction)prediction.append(int(v));for(auto v:prefix.reconstructedLeaf->reconstructed)reconstructed.append(int(v));object["firstLeafSamples"]=QJsonObject{{"prediction",prediction},{"reconstructedBeforeFilters",reconstructed}};patches[patches.size()-1]=object;}
                for(qsizetype i=0;i<transforms.size();++i){auto t=transforms[i].toObject();t["coefficientsDecoded"]=std::size_t(i)<prefix.quantizedBlocks.size();transforms[i]=t;}
                object["lumaTransformBlocks"]=transforms;patches[patches.size()-1]=object;
            }
        }
    }
    out<<QJsonDocument(QJsonObject{{"nals",list},{"frames",frames},{"patches",patches},{"bytes",qint64(bytes.size())},{"pictureDecoding",anyPictureDecoded}}).toJson();
    return failed?1:0;
}


