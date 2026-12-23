#pragma once
#include "ui/social_link_page.h"
#include <QCoreApplication>
#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <functional>
#include <optional>

// Prepares the preview of a link the member is about to send: asks the page, reads its words away from the
// interface, asks its picture and makes it small. Only for the listed sites (social_link_page.h), redirections
// included; a few seconds at most. How a page is asked is handed in (social_link_network.h asks the network).
namespace pgn::ui {
// What a site answered: its status, the bytes read (never more than was allowed: `cut` says there were more),
// what they are, and where it sends the reader when it redirects. `failed`: the site did not answer.
struct LinkAnswer { int status{};QByteArray body;QString type,location;bool cut{},failed{}; };
class SocialLinkFetcher final : public QObject {
public:
    // Asks one address and answers once, with `most` bytes at most. Never follows a redirection by itself.
    using Get=std::function<void(QUrl,qint64,std::function<void(LinkAnswer)>)>;
    using Done=std::function<void(std::optional<social::LinkPreview>)>;
    static constexpr int MaxHops=3,DeadlineMs=12000;
    // A page is read to the end of its head, where its words for a preview are; some sites write a long head
    // (the title of a YouTube page stood 830 000 bytes in, 23 Dec 2026).
    static constexpr qint64 MaxPage=1536*1024,MaxPicture=3*1024*1024;
    explicit SocialLinkFetcher(Get get,int deadlineMs=DeadlineMs,QObject* parent=nullptr):QObject(parent),get_(std::move(get)){
        deadline_.setSingleShot(true);deadline_.setInterval(deadlineMs);connect(&deadline_,&QTimer::timeout,this,[this]{finish(turn_);});}
    ~SocialLinkFetcher()override{++turn_;}
    // Answers once, always: the preview, or nothing when the link is not of a listed site or its page tells nothing.
    // A new request ends the one before it, which then answers what it had.
    void fetch(const QString& url,Done done){
        finish(turn_);if(!done)return;
        if(!get_||!link_page::trusted(url)){done(std::nullopt);return;}
        done_=std::move(done);found_={};found_.url=url;hasPage_=false;deadline_.start();page(turn_,QUrl(url),0);}
    bool busy()const{return bool(done_);}
private:
    static bool redirects(const LinkAnswer& answer){return (answer.status==301||answer.status==302||answer.status==303||answer.status==307||answer.status==308)&&!answer.location.isEmpty();}
    void page(int turn,const QUrl& url,int hop){
        const QPointer<SocialLinkFetcher> self(this);
        get_(url,MaxPage,[self,turn,url,hop](LinkAnswer answer){
            if(!self||self->turn_!=turn)return;
            if(redirects(answer)){const QString next=url.resolved(QUrl(answer.location)).toString(QUrl::FullyEncoded);
                if(hop<MaxHops&&link_page::trusted(next))self->page(turn,QUrl(next),hop+1);else self->finish(turn);return;}
            const bool html=answer.type.isEmpty()||answer.type.startsWith(QLatin1String("text/html"))||answer.type.startsWith(QLatin1String("application/xhtml"));
            if(answer.failed||answer.status!=200||answer.body.isEmpty()||!html){self->finish(turn);return;}
            QThreadPool::globalInstance()->start([self,turn,url,body=std::move(answer.body)]{
                auto told=link_page::read(body,url);auto* app=QCoreApplication::instance();if(!app)return;
                QMetaObject::invokeMethod(app,[self,turn,url,told=std::move(told)]{if(self&&self->turn_==turn)self->read(turn,told,url);},Qt::QueuedConnection);});
        });}
    void read(int turn,const link_page::Told& told,const QUrl& from){
        // A page that only asks for a consent or a sign-in is not the page of the link.
        const QString name=from.host().toLower();
        if(told.title.isEmpty()||name.startsWith(QLatin1String("consent."))||name.startsWith(QLatin1String("accounts."))){finish(turn);return;}
        // A title that is only the site's name tells nothing of the link: a waiting page, or the site's front page.
        if(!told.site.isEmpty()&&told.title.compare(told.site,Qt::CaseInsensitive)==0&&told.description.isEmpty()){finish(turn);return;}
        found_.title=told.title;found_.description=told.description;found_.site=told.site.isEmpty()?social::preview::host(from.toString()):told.site;hasPage_=true;
        if(told.image.isEmpty()||!link_page::pictureTrusted(told.image)){finish(turn);return;}
        picture(turn,QUrl(told.image),0);}
    void picture(int turn,const QUrl& url,int hop){
        const QPointer<SocialLinkFetcher> self(this);
        get_(url,MaxPicture,[self,turn,url,hop](LinkAnswer answer){
            if(!self||self->turn_!=turn)return;
            if(redirects(answer)){const QString next=url.resolved(QUrl(answer.location)).toString(QUrl::FullyEncoded);
                if(hop<MaxHops&&link_page::pictureTrusted(next))self->picture(turn,QUrl(next),hop+1);else self->finish(turn);return;}
            if(answer.failed||answer.cut||answer.status!=200||answer.body.isEmpty()){self->finish(turn);return;}
            QThreadPool::globalInstance()->start([self,turn,body=std::move(answer.body)]{
                auto jpeg=link_page::small(body);auto* app=QCoreApplication::instance();if(!app)return;
                QMetaObject::invokeMethod(app,[self,turn,jpeg=std::move(jpeg)]{if(self&&self->turn_==turn){self->found_.jpeg=jpeg;self->finish(turn);}},Qt::QueuedConnection);});
        });}
    // Answers with what is known: the page's words, with or without its picture, or nothing.
    void finish(int turn){
        if(turn!=turn_)return;++turn_;deadline_.stop();if(!done_)return;
        auto done=std::move(done_);done_=nullptr;if(hasPage_)done(found_);else done(std::nullopt);}
    Get get_;Done done_;QTimer deadline_;int turn_{};social::LinkPreview found_;bool hasPage_{};
};
}
