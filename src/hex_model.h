#pragma once

#include <QAbstractTableModel>
#include <QByteArray>
#include <QString>

class HexModel final : public QAbstractTableModel {
public:
    QByteArray bytes;
    using QAbstractTableModel::QAbstractTableModel;
    int rowCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : int((bytes.size()+15)/16); }
    int columnCount(const QModelIndex& = {}) const override { return 18; }
    QVariant headerData(int section, Qt::Orientation o, int role) const override {
        if(role != Qt::DisplayRole || o != Qt::Horizontal) return {};
        if(section==0) return "Offset";
        if(section==17) return "ASCII";
        return QString::number(section-1,16).toUpper();
    }
    QVariant data(const QModelIndex& i, int role) const override {
        if(!i.isValid() || role!=Qt::DisplayRole) return {};
        const auto base=qsizetype(i.row())*16;
        if(i.column()==0) return QString("%1").arg(base,8,16,QChar('0')).toUpper();
        if(i.column()==17) {
            QString ascii;
            for(auto p=base;p<qMin(base+16,bytes.size());++p) {
                const auto c=static_cast<unsigned char>(bytes[p]);
                ascii+=c>=32 && c<127 ? QChar(c) : QChar('.');
            }
            return ascii;
        }
        const auto p=base+i.column()-1;
        return p<bytes.size() ? QString("%1").arg(static_cast<unsigned char>(bytes[p]),2,16,QChar('0')).toUpper() : QString();
    }
    void replace(QByteArray data) { beginResetModel();bytes=std::move(data);endResetModel(); }
};
