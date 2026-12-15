#pragma once
#include <QtWidgets>
#include <cmath>
#include <optional>
#include "core/angular_tables.h"

namespace prediction_ui {
inline const QColor intra(85,175,85),chroma(48,108,48),inter(70,180,180);
inline const QColor l0(245,140,30),l1(185,80,230),selection(220,40,220);
inline QString numeral(int value,bool hex){return hex?(value<0?"-"+QString::number(-qint64(value),16):QString::number(value,16)):QString::number(value);}
inline QString modeLabel(unsigned mode,bool hex){
    QString name;
    switch(mode){
        case 0:name="DC";break;
        case 1:name="Plane";break;
        case 2:name="Bilinear";break;
        case 12:name="Vert";break;
        case 24:name="Horiz";break;
        case 33:name="PCM";break;
        default:if(mode>=3 && mode<66)name="Angular";break;
    }
    return numeral(int(mode),hex)+(name.isEmpty()?QString():": "+name);
}
inline QString chromaModeLabel(unsigned mode,unsigned lumaMode,bool hex=false){
    switch(mode){
        case 0:return numeral(int(lumaMode),hex)+(lumaMode==33?QStringLiteral(" (PCM)"):QStringLiteral(" (DM)"));
        case 1:return modeLabel(0,hex);
        case 2:return modeLabel(24,hex);
        case 3:return modeLabel(12,hex);
        case 4:return modeLabel(2,hex);
        case 5:return numeral(5,hex)+": TSCPM";
        case 6:return numeral(6,hex)+": TSCPM-LT";
        case 7:return numeral(7,hex)+": TSCPM-L";
        case 8:return numeral(8,hex)+": TSCPM-T";
        default:return "Unavailable";
    }
}
inline QString fitting(const QFontMetrics& metrics,double width,QStringList choices){
    for(const auto& text:choices)if(metrics.horizontalAdvance(text)<=width)return text;
    return {};
}
// Propagation from reference samples into the PB, derived from the same
// SVAC direction slopes as intraPrediction; no HEVC angular numbering.
inline std::optional<QPointF> direction(unsigned mode){
    if(mode==12)return QPointF(0,1);
    if(mode==24)return QPointF(1,0);
    if(mode<3 || mode>=66 || mode==33)return {};
    const auto& d=sqa::angularDirections[mode];
    QPointF v=d[0]==0?QPointF(d[1]*std::ldexp(double(d[2]),-d[3]),1):QPointF(1,d[1]*std::ldexp(double(d[4]),-d[5]));
    return v/std::hypot(v.x(),v.y());
}
inline void arrow(QPainter& painter,QPointF from,QPointF to){
    const auto delta=to-from;const auto length=std::hypot(delta.x(),delta.y());
    if(length<1){painter.drawPoint(from);return;}
    painter.drawLine(from,to);const auto unit=delta/length;const QPointF side(-unit.y(),unit.x());
    const double head=qMin(5.,length/3.);painter.drawLine(to,to-unit*head+side*head*.5);painter.drawLine(to,to-unit*head-side*head*.5);
}
inline void intraLabel(QPainter& painter,QRectF r,unsigned mode,bool hex){
    if(r.width()<10 || r.height()<10) return;
    const auto fm=painter.fontMetrics();
    const auto v=direction(mode);
    const bool textFits=r.height()>=fm.height()+(v?10:2);
    QString name;
    switch(mode){
        case 0:name="DC";break;case 1:name="Plane";break;case 2:name="Bilinear";break;
        case 12:name="Vert";break;case 24:name="Horiz";break;case 33:name="PCM";break;default:if(mode>=3 && mode<66)name="Angular";break;
    }
    const QString fullText = numeral(int(mode), hex) + (name.isEmpty() ? QString() : ": " + name);
    const QString midText = numeral(int(mode), hex) + (name.isEmpty() ? QString() : ":" + name);
    const QString compactText = numeral(int(mode), hex);
    const QStringList choices = mode == 33
        ? QStringList{fullText, midText, QStringLiteral("PCM"), compactText}
        : QStringList{fullText, midText, compactText};
    const auto text=textFits?fitting(fm,r.width()-4,choices):QString();
    painter.save();painter.setClipRect(r.adjusted(1,1,-1,-1),Qt::IntersectClip);painter.setPen(intra);
    painter.drawText(r.adjusted(2,2,-2,-2),Qt::AlignHCenter|Qt::AlignTop,text);
    if(r.height()>8 && r.width()>8 && v){
        const QRectF area=r.adjusted(2,text.isEmpty()?2:fm.height()+2,-2,-2);
        const double extent=qMin(area.width()/qMax(.01,std::abs(v->x())),area.height()/qMax(.01,std::abs(v->y())))*.35;
        painter.setPen(QPen(chroma,1));arrow(painter,area.center()-*v*extent,area.center()+*v*extent);
    }
    painter.restore();
}
inline void internalEdges(QPainter& painter,QRectF part,QRectF owner,QColor color){
    painter.setPen(QPen(color,1));
    if(part.left()>owner.left()+.1)painter.drawLine(part.topLeft(),part.bottomLeft());
    if(part.top()>owner.top()+.1)painter.drawLine(part.topLeft(),part.topRight());
    if(part.right()<owner.right()-.1)painter.drawLine(part.topRight(),part.bottomRight());
    if(part.bottom()<owner.bottom()-.1)painter.drawLine(part.bottomLeft(),part.bottomRight());
}
}
