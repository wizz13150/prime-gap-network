#pragma once
#include "social/social_data.h"
#include "social/social_governance.h"
#include "ui/social_presentation.h"
#include <QIcon>
#include <QIconEngine>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QWidget>
#include <memory>

namespace pgn::ui {
// One GUI-thread cache, with the current snapshot's verified presentation aliases.
class SocialFaces {
public:
    static SocialFaces& shared(){static SocialFaces all;return all;}
    void setSelf(const QString& id){if(id==self_)return;self_=id;refresh();}
    const QString& self()const{return self_;}
    void set(std::shared_ptr<const QHash<QString,social::Face>> faces,
             std::shared_ptr<const social::gov::State> rules,QHash<QString,QString> aliases={}){
        if(faces==faces_&&rules==rules_&&aliases==aliases_)return;
        faces_=std::move(faces);
        rules_=std::move(rules);
        aliases_=std::move(aliases);
        SocialPersons()=aliases_;
        portrait_.clear();
        cache_.clear();
        if(faces_)for(auto it=faces_->cbegin();it!=faces_->cend();++it){
            const auto group=aliases_.value(it.key(),it.key());
            const auto current=portrait_.constFind(group);
            if(current!=portrait_.cend()){
                const auto time=faces_->value(*current).time;
                if(it->time<time||(it->time==time&&it.key()>=*current))continue;
            }
            portrait_.insert(group,it.key());
        }
        refresh();
    }
    bool hasDirect(const QString& id)const{
        if(!faces_||id.isEmpty())return false;
        const auto face=faces_->constFind(id);
        return face!=faces_->cend()&&!face->jpeg.isEmpty()&&(!rules_||rules_->faceShown(id,face->time));
    }
    QString portraitSigner(const QString& id)const{
        if(id.isEmpty()||(rules_&&rules_->banned(id)))return {};
        const auto signer=portrait_.value(aliases_.value(id,id));
        if(!hasDirect(signer))return {};
        if(rules_&&!rules_->faceShown(id,faces_->value(signer).time))return {};
        return signer;
    }
    bool has(const QString& id)const{return !portraitSigner(id).isEmpty();}
    void replaceFaces(std::shared_ptr<const QHash<QString,social::Face>> faces){
        set(std::move(faces),rules_,aliases_);
    }
    qint64 directPortraitTime(const QString& signer)const{
        if(!faces_)return 0;
        const auto face=faces_->constFind(signer);
        return face==faces_->cend()?0:face->time;
    }
    QImage image(const QString& id)const{
        const auto signer=portraitSigner(id);
        return signer.isEmpty()?QImage{}:QImage::fromData(faces_->value(signer).jpeg,"jpeg");
    }
    QPixmap round(const QString& id,int side,qreal ratio=1){
        if(side<=0)return {};
        const auto signer=portraitSigner(id);
        if(signer.isEmpty())return {};
        const int pixels=qMax(1,qRound(side*qMax<qreal>(1,ratio)));
        const auto key=signer+QLatin1Char('/')+QString::number(side)+QLatin1Char('/')+QString::number(pixels);
        if(const auto known=cache_.constFind(key);known!=cache_.cend())return *known;
        const auto decoded=QImage::fromData(faces_->value(signer).jpeg,"jpeg");
        QPixmap made;
        if(!decoded.isNull()){
            QImage out(pixels,pixels,QImage::Format_ARGB32_Premultiplied);
            out.fill(Qt::transparent);
            {
                QPainter painter(&out);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                QPainterPath disc;
                disc.addEllipse(0,0,pixels,pixels);
                painter.setClipPath(disc);
                painter.drawImage(QRect(0,0,pixels,pixels),decoded);
            }
            made=QPixmap::fromImage(out);
            made.setDevicePixelRatio(qreal(pixels)/side);
        }
        if(cache_.size()>=600)cache_.clear();
        cache_.insert(key,made);
        return made;
    }
    void watch(QWidget* widget){if(widget)watchers_.append(QPointer<QWidget>(widget));}
private:
    void refresh(){
        for(auto it=watchers_.begin();it!=watchers_.end();){
            if(!*it)it=watchers_.erase(it);
            else{(*it)->update();++it;}
        }
    }
    std::shared_ptr<const QHash<QString,social::Face>> faces_;
    std::shared_ptr<const social::gov::State> rules_;
    QHash<QString,QString> aliases_,portrait_;
    QHash<QString,QPixmap> cache_;
    QVector<QPointer<QWidget>> watchers_;
    QString self_;
};

inline bool SocialDrawFace(QPainter* painter,const QRect& disc,const QString& id){
    const auto ratio=painter->device()?painter->device()->devicePixelRatioF():1.0;
    const auto face=SocialFaces::shared().round(id,disc.width(),ratio);
    if(face.isNull())return false;
    painter->drawPixmap(disc,face);
    return true;
}
inline void SocialDrawFaceOrInitials(QPainter& painter,const QRect& disc,const QString& id,const QString& name){
    if(SocialDrawFace(&painter,disc,id))return;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(SocialAvatarColor(id.isEmpty()?name:id));
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(disc);
    QFont font=painter.font();
    font.setPixelSize(qMax(9,qRound(disc.width()*.34)));
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    painter.setPen(QColor("#143639"));
    painter.drawText(disc,Qt::AlignCenter,SocialAvatarInitials(id,name));
    painter.restore();
}
class SocialFaceIconEngine final : public QIconEngine {
public:
    SocialFaceIconEngine(QString id,QString name):id_(std::move(id)),name_(std::move(name)){}
    QIconEngine* clone() const override{return new SocialFaceIconEngine(id_,name_);}
    void paint(QPainter* painter,const QRect& rect,QIcon::Mode,QIcon::State) override{
        const int side=qMin(rect.width(),rect.height());
        SocialDrawFaceOrInitials(*painter,QRect(QPoint(rect.center().x()-(side-1)/2,rect.center().y()-(side-1)/2),QSize(side,side)),id_,name_);
    }
    QPixmap pixmap(const QSize& size,QIcon::Mode mode,QIcon::State state) override{
        QPixmap icon(size);
        icon.fill(Qt::transparent);
        QPainter painter(&icon);
        paint(&painter,icon.rect(),mode,state);
        painter.end();
        return icon;
    }
private:
    QString id_,name_;
};

inline QIcon SocialFaceIcon(const QString& id,const QString& name){
    return QIcon(new SocialFaceIconEngine(id,name));
}

class SocialFaceBadge final : public QWidget {
public:
    explicit SocialFaceBadge(int side,QWidget* parent=nullptr):QWidget(parent){
        setFixedSize(side,side);
        SocialFaces::shared().watch(this);
    }
    void setSubject(QString id,QString name){
        id_=std::move(id);
        name_=std::move(name);
        setVisible(!id_.isEmpty());
        update();
    }
protected:
    void paintEvent(QPaintEvent*) override{
        QPainter painter(this);
        SocialDrawFaceOrInitials(painter,rect(),id_,name_);
    }
private:
    QString id_,name_;
};
}
