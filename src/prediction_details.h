#pragma once
#include "detail_scene.h"
#include "prediction_ui.h"
#include "core/intra_analysis.h"

struct IntraDetailsLayout { double right{};QString note; };
inline IntraDetailsLayout appendIntraDetails(DetailScene& scene,const std::vector<sqa::IntraPredictionTrace>& all,
    QPoint point,QRect region,QPointF origin,const QString& name) {
    IntraDetailsLayout result{origin.x()+qMax(240.,region.width()*DetailScene::cell),
        (name=="Y"?"Luma":"Chroma "+name)+" intra predictions"};
    QVector<const sqa::IntraPredictionTrace*> traces;
    for(const auto& t:all)if(QRect(t.x,t.y,t.width,t.height).contains(point))traces.append(&t);
    if(traces.isEmpty())result.note+="\nReference stages not decoded";
    double nextY=origin.y()+region.height()*DetailScene::cell+160;
    auto append=[&](QString label,QRect geometry,QPointF position,const std::vector<std::int32_t>& values,QString note={}) -> DetailMatrix& {
        DetailMatrix m;m.label=label+QString(" (%1, %2)").arg(geometry.x()).arg(geometry.y());
        m.block=geometry;m.position=position;m.color=prediction_ui::intra;m.gridColor=QColor(93,93,157);m.fillMode=DetailMatrix::FillMode::Prediction;m.note=note;
        for(auto v:values)m.values.append(v);
        scene.matrices.append(std::move(m));return scene.matrices.back();
    };
    for(qsizetype predictor=0;predictor<traces.size();++predictor){
        const auto& t=*traces[predictor];const QRect tb(t.x,t.y,t.width,t.height);
        const QString prefix=name+(traces.size()>1?QString(" predictor %1").arg(predictor):QString());
        const QString mode=t.tscpm?QStringList{"TSCPM","TSCPM LT","TSCPM L","TSCPM T"}.value(int(t.mode)-5,"TSCPM"):prediction_ui::modeLabel(t.mode,false);
        if(!predictor){
            result.note+="\n"+mode+(t.iip?" IIP":t.ipf?" IPF":"");
            if(tb!=region)result.note+=QString("\nReferences: TB (%1, %2) %3x%4").arg(tb.x()).arg(tb.y()).arg(tb.width()).arg(tb.height());
        }
        const QPointF refsOrigin=predictor?QPointF(origin.x(),nextY+120):origin;
        const auto& refs=t.references;
        auto referenceSet=[&](bool substituted){
            const auto& top=refs.originalTop;const auto& left=refs.originalLeft;
            if(substituted && (refs.top.empty() || refs.left.empty()))return;
            const int topCount=int(substituted?refs.top.size():top.size())-1,leftCount=int(substituted?refs.left.size():left.size())-1;
            if(topCount<1 || leftCount<1)return;
            const double distance=substituted?45:90;
            const QString label=prefix+(substituted?" substituted":" original");
            auto add=[&](QString side,QRect geometry,QPointF position,const QVector<std::optional<qint32>>& values){
                auto& m=append(label+" "+side,geometry,position,{});m.values=values;m.showLabel=false;
                m.missingText="X";m.missingColor=QColor(200,70,70);
            };
            QVector<std::optional<qint32>> topValues,leftValues,corner;
            for(int i=1;i<=topCount;++i)topValues.append(substituted?std::optional<qint32>(refs.top[i]):top[i]?std::optional<qint32>(*top[i]):std::nullopt);
            for(int i=1;i<=leftCount;++i)leftValues.append(substituted?std::optional<qint32>(refs.left[i]):left[i]?std::optional<qint32>(*left[i]):std::nullopt);
            corner.append(substituted?std::optional<qint32>(refs.top[0]):top[0]?std::optional<qint32>(*top[0]):std::nullopt);
            add("top",QRect(tb.x(),tb.y()-1,topCount,1),refsOrigin-QPointF(0,distance),topValues);
            add("left",QRect(tb.x()-1,tb.y(),1,leftCount),refsOrigin-QPointF(distance,0),leftValues);
            add("corner",QRect(tb.x()-1,tb.y()-1,1,1),refsOrigin-QPointF(distance,distance),corner);
            result.right=qMax(result.right,refsOrigin.x()+qMax(240.,topCount*DetailScene::cell));
            nextY=qMax(nextY,refsOrigin.y()+leftCount*DetailScene::cell+100);
        };
        referenceSet(false);referenceSet(true);
        auto stage=[&](QString label,const std::vector<std::int32_t>& data,QString note={}){
            append(prefix+" "+label,tb,QPointF(origin.x(),nextY),data,note);
            nextY+=tb.height()*DetailScene::cell+150;
            result.right=qMax(result.right,origin.x()+qMax(360.,tb.width()*DetailScene::cell));
        };
        if(t.tscpm){
            const auto& model=*t.tscpm;
            auto& pairs=append(prefix+" TSCPM reference pairs",QRect(0,0,2,4),QPointF(origin.x(),nextY),{},
                QString("Luma / chroma; a=%1, b=%2, shift=%3").arg(model.a).arg(model.b).arg(model.shift));
            for(unsigned i=0;i<4;++i){pairs.values.append(model.lumaReferences[i]);pairs.values.append(model.chromaReferences[i]);}
            nextY+=280;
            append(prefix+" TSCPM linear prediction",QRect(tb.x()*2,tb.y()*2,tb.width()*2,tb.height()*2),QPointF(origin.x(),nextY),model.linearPrediction,"Before chroma downsampling");
            nextY+=tb.height()*2*DetailScene::cell+150;
            result.right=qMax(result.right,origin.x()+qMax(360.,tb.width()*2*DetailScene::cell));
        }
        if(t.ipf || t.iip){
            stage(t.iip?"IIP initial prediction":"Before IPF",t.beforeRefinement);
            stage(t.iip?"After IIP, before clipping":"After IPF, before clipping",t.beforeClip);
        }
        if(!t.blendWeights.empty()){
            auto predictorSamples=t.beforeClip;
            for(auto& value:predictorSamples)value=std::clamp(value,0,int((1u<<t.bitDepth)-1));
            stage("SAWP prediction",predictorSamples,mode);
            stage("SAWP weights",std::vector<std::int32_t>(t.blendWeights.begin(),t.blendWeights.end()),"Contribution in eighths; combined prediction above");
        }
    }
    return result;
}
