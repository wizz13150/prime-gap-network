#pragma once
#include "ui/social_link_fetcher.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <memory>

// How Horizon asks a page or a picture for a link's preview: https only, nothing sent but the address asked (no
// cookie, no name, no earlier visit), nothing kept, no redirection followed here (the fetcher judges each one).
// What it gives back cuts the request: the fetcher calls it when the preview is given up (its time is over, previews
// were turned off, the chat is closed), so that nothing goes on being read from a site for nobody.
namespace pgn::ui {
inline SocialLinkFetcher::Ask linkNetwork(QNetworkAccessManager* manager){
    return [network=QPointer<QNetworkAccessManager>(manager)](QUrl url,qint64 most,std::function<void(LinkAnswer)> done)->SocialLinkFetcher::Cut{
        if(!network||url.scheme()!=QLatin1String("https")||most<=0){LinkAnswer none;none.failed=true;done(none);return {};}
        QNetworkRequest request(url);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute,QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,QNetworkRequest::AlwaysNetwork);
        request.setAttribute(QNetworkRequest::CacheSaveControlAttribute,false);
        request.setTransferTimeout(8000);
        request.setHeader(QNetworkRequest::UserAgentHeader,QStringLiteral("Mozilla/5.0 (compatible; HorizonLinkPreview/1.0)"));
        request.setRawHeader("Accept","text/html,application/xhtml+xml,image/*;q=0.9");
        request.setRawHeader("Accept-Language","en");
        auto* reply=network->get(request);
        struct State { QByteArray body;qsizetype looked{};bool cut{},answered{}; };const auto state=std::make_shared<State>();
        const auto answer=[reply,state,done]{
            if(state->answered)return;state->answered=true;LinkAnswer out;
            out.status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();out.failed=out.status==0;
            out.type=reply->header(QNetworkRequest::ContentTypeHeader).toString().trimmed().toLower();
            out.location=QString::fromLatin1(reply->rawHeader("Location")).trimmed();out.cut=state->cut;out.body=std::move(state->body);done(out);};
        const auto take=[reply,state,most]{
            if(state->cut)return;state->body+=reply->read(most+1-state->body.size());
            if(state->body.size()>most){state->body.truncate(most);state->cut=true;return;}
            // A page is read no further than the end of its head: the rest of it is not asked.
            if(reply->header(QNetworkRequest::ContentTypeHeader).toString().trimmed().startsWith(QLatin1String("text/html"),Qt::CaseInsensitive)){
                const qsizetype from=qMax<qsizetype>(0,state->looked-8);if(state->body.indexOf("</head>",from)>=0||state->body.indexOf("</HEAD>",from)>=0)state->cut=true;state->looked=state->body.size();}};
        QObject::connect(reply,&QNetworkReply::readyRead,reply,[reply,state,take,answer]{take();if(state->cut){answer();reply->abort();}});
        QObject::connect(reply,&QNetworkReply::finished,reply,[reply,take,answer]{take();answer();reply->deleteLater();});
        // Cut: nothing more is read and nobody is answered; aborting ends the reply, which then deletes itself above.
        return [cutting=QPointer<QNetworkReply>(reply),state]{if(!cutting||state->answered)return;state->cut=state->answered=true;cutting->abort();};
    };
}
}
