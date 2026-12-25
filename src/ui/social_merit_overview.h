#pragma once
#include "social/social_merit_records.h"
#include "ui/social_face_cache.h"
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QVBoxLayout>
#include <functional>

namespace pgn::ui {
class SocialMeritOverview final : public QWidget {
public:
    explicit SocialMeritOverview(std::function<void(int)> open,QWidget* parent=nullptr):QWidget(parent){
        setObjectName("pgn-social-merit-overview");
        auto* columns=new QHBoxLayout(this);
        columns->setContentsMargins(0,0,0,0);
        for(int i=0;i<int(tiles_.size());++i){
            auto& tile=tiles_[i];
            auto* frame=new QFrame(this);
            frame->setProperty("surface",true);
            auto* box=new QVBoxLayout(frame);
            auto* link=new QPushButton(social::meritPeriodLabel(social::MeritWindows[i]),frame);
            link->setObjectName("pgn-social-merit-open-"+QString::number(i));
            connect(link,&QPushButton::clicked,this,[open,i]{open(i);});
            box->addWidget(link);
            auto* identity=new QHBoxLayout;
            tile.face=new SocialFaceBadge(28,frame);
            identity->addWidget(tile.face);
            tile.name=new QLabel(frame);
            tile.name->setTextFormat(Qt::PlainText);
            tile.name->setMinimumWidth(0);
            tile.name->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
            identity->addWidget(tile.name,1);
            box->addLayout(identity);
            tile.detail=new QLabel(frame);
            tile.detail->setTextFormat(Qt::PlainText);
            tile.detail->setWordWrap(true);
            tile.detail->setAlignment(Qt::AlignTop|Qt::AlignLeft);
            box->addWidget(tile.detail,1);
            columns->addWidget(frame,1);
        }
    }

    static QString interval(const social::MeritPeriod& period){
        if(!period.end)return {};
        const auto local=[](qint64 seconds){
            return QLocale().toString(QDateTime::fromSecsSinceEpoch(seconds).toLocalTime(),
                                      QStringLiteral("ddd d MMM HH:mm t"));
        };
        return QString("%1 – %2").arg(local(period.start),local(*period.end));
    }

    void setPeriods(const std::array<social::MeritPeriod,3>& periods,bool available,
                    const QHash<QString,QPair<QString,QString>>& names){
        for(size_t i=0;i<tiles_.size();++i){
            const auto& period=periods[i];
            auto& tile=tiles_[i];
            const auto& gold=period.holder?period.holder:period.previous;
            tile.face->setVisible(available&&gold.has_value());
            tile.name->setVisible(available&&gold.has_value());
            const auto span=interval(period);
            QStringList details;
            if(!available)details.append("Local chain index unavailable.");
            else if(!period.holder)details.append(gold?"No Gold yet · previous holder":"No Gold yet");
            if(available&&gold){
                const auto name=SocialDisplayName(gold->owner,names.value(gold->owner).second);
                tile.face->setSubject(gold->owner,name);
                tile.name->setText(name);
                tile.name->setToolTip(name);
                details.append(QString("Merit %1\nGap %2").arg(QLocale().toString(gold->merit,'f',2),
                    gold->gap>0?QLocale().toString(gold->gap):QStringLiteral("unavailable")));
                details.append(QString("Block %1\nSince %2").arg(QLocale().toString(gold->height),
                    QLocale().toString(QDateTime::fromSecsSinceEpoch(gold->time).toLocalTime(),"d MMM HH:mm t")));
                tile.detail->setToolTip(gold->block);
            }else tile.detail->setToolTip({});
            if(!span.isEmpty())details.append(span);
            tile.detail->setText(details.join('\n'));
        }
    }
private:
    struct Tile { SocialFaceBadge* face{};QLabel* name{};QLabel* detail{}; };
    std::array<Tile,3> tiles_;
};
}
