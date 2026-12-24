#pragma once
#include "ui/social_link_page.h"
#include <QCoreApplication>
#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <functional>
#include <memory>
#include <optional>

// Prepares the preview of a link the member has just sent: asks the page, reads its words away from the
// interface, asks its picture and makes it small. Only for the listed sites (social_link_page.h), redirections
// included; a few seconds at most, after which whatever is still being asked is cut, not left to run. How a page
// is asked is handed in (social_link_network.h asks the network).
namespace pgn::ui {
// What a site answered: its status, the bytes read (never more than was allowed: `cut` says there were more),
// what they are, and where it sends the reader when it redirects. `failed`: the site did not answer.
struct LinkAnswer { int status{};QByteArray body;QString type,location;bool cut{},failed{}; };
class SocialLinkFetcher final : public QObject {
public:
    // Asks one address and answers once, with `most` bytes at most. Never follows a redirection by itself.
    using Get=std::function<void(QUrl,qint64,std::function<void(LinkAnswer)>)>;
    // The same, and gives back the way to cut the request while it runs (it may give back nothing when there is
    // nothing to cut). A request that is cut answers nobody.
    using Cut=std::function<void()>;using Ask=std::function<Cut(QUrl,qint64,std::function<void(LinkAnswer)>)>;
    using Done=std::function<void(std::optional<social::LinkPreview>)>;
    // DeadlineMs: the one limit for a whole preview, redirections and picture included. When it is reached the
    // request still running is cut and the preview answers with what it has.
    static constexpr int MaxHops=3,DeadlineMs=12000,MaxAtOnce=4;
    // A page is read to the end of its head, where its words for a preview are; some sites write a long head
    // (the title of a YouTube page stood 830 000 bytes in, 23 Dec 2026).
    static constexpr qint64 MaxPage=1536*1024,MaxPicture=3*1024*1024;
    explicit SocialLinkFetcher(Ask ask,int deadlineMs=DeadlineMs,QObject* parent=nullptr):QObject(parent),ask_(std::move(ask)),deadlineMs_(deadlineMs){}
    // With a way of asking that cannot be cut (the tests' own sites): giving up then only stops listening.
    explicit SocialLinkFetcher(Get get,int deadlineMs=DeadlineMs,QObject* parent=nullptr):QObject(parent),deadlineMs_(deadlineMs){
        if(get)ask_=[get=std::move(get)](QUrl url,qint64 most,std::function<void(LinkAnswer)> done){get(std::move(url),most,std::move(done));return Cut{};};}
    // Gone with its owner: what was still being asked is cut, and nobody is answered.
    ~SocialLinkFetcher()override{const auto left=std::move(jobs_);jobs_.clear();for(const auto& job:left){job->done=nullptr;cut(job);}}
    // Answers once, always: the preview, or nothing when the link is not of a listed site or its page tells nothing.
    // Each request is its own: a link written while the page of the one just sent is still being read takes nothing
    // from it. More at once than a person writes: the oldest answers with what it has.
    void fetch(const QString& url,Done done){
        if(!done)return;
        if(!ask_||!link_page::trusted(url)){done(std::nullopt);return;}
        while(jobs_.size()>=MaxAtOnce)finish(jobs_.first());
        const auto job=std::make_shared<Job>();job->done=std::move(done);job->found.url=url;jobs_.append(job);
        QTimer::singleShot(deadlineMs_,this,[this,owed=Owed(job)]{finish(owed.lock());});
        page(job,QUrl(url),0);}
    bool busy()const{return !jobs_.isEmpty();}
    // Gives up every preview being prepared (previews turned off, the chat closed): the requests still running are
    // cut, and each preview answers with nothing, even one whose words were already read.
    void stop(){while(!jobs_.isEmpty()){const auto job=jobs_.first();job->hasPage=false;finish(job);}}
private:
    // `cut` stops the request now running for this preview, `turn` counts its requests: an answer that comes for an
    // earlier one, or after the preview was given up, is not listened to.
    struct Job { Done done;social::LinkPreview found;bool hasPage{};Cut cut;int turn{}; };
    using Ref=std::shared_ptr<Job>;using Owed=std::weak_ptr<Job>;   // a request lives as long as its answer is owed, and no longer
    static bool redirects(const LinkAnswer& answer){return (answer.status==301||answer.status==302||answer.status==303||answer.status==307||answer.status==308)&&!answer.location.isEmpty();}
    // Asks one address for a preview and keeps the way to cut that request for as long as the site has not answered.
    // Some ways of asking answer before they return: what they give back then is no longer wanted.
    void ask(const Ref& job,const QUrl& url,qint64 most,std::function<void(LinkAnswer)> answered){
        const int turn=++job->turn;
        auto way=ask_(url,most,[owed=Owed(job),turn,answered=std::move(answered)](LinkAnswer answer){
            const auto job=owed.lock();if(!job||job->turn!=turn)return;
            ++job->turn;job->cut=nullptr;answered(std::move(answer));});
        if(job->turn==turn)job->cut=std::move(way);}
    // Cuts the request still running for a preview, if there is one; its answer, should it still come, is not heard.
    void cut(const Ref& job){++job->turn;const Cut way=std::move(job->cut);job->cut=nullptr;if(way)way();}
    void page(const Ref& job,const QUrl& url,int hop){
        const QPointer<SocialLinkFetcher> self(this);
        ask(job,url,MaxPage,[self,owed=Owed(job),url,hop](LinkAnswer answer){
            const auto job=owed.lock();if(!self||!job)return;
            if(redirects(answer)){const QString next=url.resolved(QUrl(answer.location)).toString(QUrl::FullyEncoded);
                if(hop<MaxHops&&link_page::trusted(next))self->page(job,QUrl(next),hop+1);else self->finish(job);return;}
            const bool html=answer.type.isEmpty()||answer.type.startsWith(QLatin1String("text/html"))||answer.type.startsWith(QLatin1String("application/xhtml"));
            if(answer.failed||answer.status!=200||answer.body.isEmpty()||!html){self->finish(job);return;}
            QThreadPool::globalInstance()->start([self,owed,url,body=std::move(answer.body)]{
                auto told=link_page::read(body,url);auto* app=QCoreApplication::instance();if(!app)return;
                QMetaObject::invokeMethod(app,[self,owed,url,told=std::move(told)]{if(const auto job=owed.lock();self&&job)self->read(job,told,url);},Qt::QueuedConnection);});
        });}
    void read(const Ref& job,const link_page::Told& told,const QUrl& from){
        // A page that only asks for a consent or a sign-in is not the page of the link.
        const QString name=from.host().toLower();
        if(told.title.isEmpty()||name.startsWith(QLatin1String("consent."))||name.startsWith(QLatin1String("accounts."))){finish(job);return;}
        // A title that is only the site's name tells nothing of the link: a waiting page, or the site's front page.
        if(!told.site.isEmpty()&&told.title.compare(told.site,Qt::CaseInsensitive)==0&&told.description.isEmpty()){finish(job);return;}
        // The site signed with a preview is the name the link really leads to, never the page's own words for itself.
        job->found.title=told.title;job->found.description=told.description;job->found.site=social::preview::plain(social::preview::host(job->found.url),social::preview::MaxSite);job->hasPage=true;
        if(told.image.isEmpty()||!link_page::pictureTrusted(told.image)){finish(job);return;}
        picture(job,QUrl(told.image),0);}
    void picture(const Ref& job,const QUrl& url,int hop){
        const QPointer<SocialLinkFetcher> self(this);
        ask(job,url,MaxPicture,[self,owed=Owed(job),url,hop](LinkAnswer answer){
            const auto job=owed.lock();if(!self||!job)return;
            if(redirects(answer)){const QString next=url.resolved(QUrl(answer.location)).toString(QUrl::FullyEncoded);
                if(hop<MaxHops&&link_page::pictureTrusted(next))self->picture(job,QUrl(next),hop+1);else self->finish(job);return;}
            // Only what the site itself calls a picture is handed to the reader of pictures.
            if(answer.failed||answer.cut||answer.status!=200||answer.body.isEmpty()||!answer.type.startsWith(QLatin1String("image/"))){self->finish(job);return;}
            QThreadPool::globalInstance()->start([self,owed,body=std::move(answer.body)]{
                auto jpeg=link_page::small(body);auto* app=QCoreApplication::instance();if(!app)return;
                QMetaObject::invokeMethod(app,[self,owed,jpeg=std::move(jpeg)]{if(const auto job=owed.lock();self&&job){job->found.jpeg=jpeg;self->finish(job);}},Qt::QueuedConnection);});
        });}
    // Answers with what is known: the page's words, with or without its picture, or nothing. Once: the request then
    // leaves the list, what was still being asked of a site for it is cut, and whatever still comes finds nobody.
    void finish(Ref job){
        if(!job||!jobs_.removeOne(job))return;
        cut(job);
        const auto done=std::move(job->done);job->done=nullptr;if(!done)return;
        if(job->hasPage)done(job->found);else done(std::nullopt);}
    Ask ask_;int deadlineMs_{};QVector<Ref> jobs_;
};
}
