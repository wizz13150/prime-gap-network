#pragma once
// The profile pictures of the chat, for whatever draws a member: the conversation, the members column, the profile
// button at the top of the window. The service has already checked each picture away from the interface; here one
// is turned into a round image the first time it is drawn, and only then (a few on screen, never the whole list).
// Interface thread only.
#include "social/social_data.h"
#include "social/social_governance.h"
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QVector>
#include <QWidget>
#include <memory>

namespace pgn::ui {
class SocialFaces {
public:
    static SocialFaces& shared(){static SocialFaces all;return all;}
    // Who the profile button stands for.
    void setSelf(const QString& id){if(id==self_)return;self_=id;refresh();}
    const QString& self()const{return self_;}
    // What the chat knows now, and its rules: a banned member's picture, or one a moderator took down, is not drawn.
    void set(std::shared_ptr<const QHash<QString,social::Face>> faces,std::shared_ptr<const social::gov::State> rules){
        if(faces==faces_&&rules==rules_)return;
        faces_=std::move(faces);rules_=std::move(rules);cache_.clear();refresh();
    }
    bool has(const QString& id)const{
        if(!faces_||id.isEmpty())return false;const auto face=faces_->constFind(id);
        return face!=faces_->cend()&&!face->jpeg.isEmpty()&&(!rules_||rules_->faceShown(id,face->time));
    }
    // The member's picture as a disc `side` wide; null when they have none.
    QPixmap round(const QString& id,int side,qreal ratio=1){
        if(side<=0||!has(id))return {};
        const int pixels=qMax(1,qRound(side*qMax<qreal>(1,ratio)));const auto key=id+QChar('/')+QString::number(pixels);
        if(const auto known=cache_.constFind(key);known!=cache_.cend())return *known;
        QImage image;QPixmap made;
        if(image.loadFromData(faces_->value(id).jpeg,"jpeg")&&!image.isNull()){
            QImage out(pixels,pixels,QImage::Format_ARGB32_Premultiplied);out.fill(Qt::transparent);
            {QPainter painter(&out);painter.setRenderHint(QPainter::Antialiasing);painter.setRenderHint(QPainter::SmoothPixmapTransform);
             QPainterPath disc;disc.addEllipse(0,0,pixels,pixels);painter.setClipPath(disc);painter.drawImage(QRect(0,0,pixels,pixels),image);}
            made=QPixmap::fromImage(out);made.setDevicePixelRatio(qreal(pixels)/side);
        }
        if(cache_.size()>600)cache_.clear();
        cache_.insert(key,made);return made;
    }
    // Drawn again when a picture changes.
    void watch(QWidget* widget){if(widget)watchers_<<QPointer<QWidget>(widget);}
private:
    void refresh(){for(auto it=watchers_.begin();it!=watchers_.end();){if(!*it)it=watchers_.erase(it);else{(*it)->update();++it;}}}
    std::shared_ptr<const QHash<QString,social::Face>> faces_;std::shared_ptr<const social::gov::State> rules_;
    QHash<QString,QPixmap> cache_;QVector<QPointer<QWidget>> watchers_;QString self_;
};
// Draws the member's picture in `disc`. False when they have none: the caller draws the coloured initials.
inline bool SocialDrawFace(QPainter* painter,const QRect& disc,const QString& id){
    const auto ratio=painter->device()?painter->device()->devicePixelRatioF():1.0;
    const auto face=SocialFaces::shared().round(id,disc.width(),ratio);
    if(face.isNull())return false;
    painter->drawPixmap(disc,face);return true;
}
}
