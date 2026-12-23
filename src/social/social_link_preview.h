#pragma once
#include "social/social_data.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <optional>

// A link's preview travels with the chat: the member who sends the link has their own Horizon read the page once,
// and the title, the description and a small picture are signed in a message that answers the one holding the link.
// Readers never contact the site, so their address is never shown to it; no server stands between (as Signal does it:
// the sender prepares the preview; unlike Matrix and Discord, where a server reads the page for everyone).
namespace pgn::social::preview {
constexpr int MaxUrl=600,MaxTitle=140,MaxDescription=280,MaxSite=60;
constexpr int MaxJpeg=2400;      // the picture's bytes: the whole preview fits in one message of 4000 characters
constexpr int MaxText=4000;

// Plain words on one line: no control character, no character that reorders the text, spaces folded, cut to `most`.
inline QString plain(const QString& text,int most){
    QString out;out.reserve(text.size());bool space=false;
    for(const auto ch:text){const auto c=ch.unicode();
        if(c<=0x20||c==0x7f||c==0xa0||c==0x200b||c==0xfeff||(c>=0x2028&&c<=0x202e)||(c>=0x2066&&c<=0x2069)){space=!out.isEmpty();continue;}
        if(space){out+=QChar(' ');space=false;}
        out+=ch;}
    if(out.size()>most){out.truncate(qMax(0,most-1));if(!out.isEmpty()&&out.back().isHighSurrogate())out.chop(1);while(out.endsWith(QChar(' ')))out.chop(1);out+=QChar(0x2026);}
    return out;
}
// A link a preview may be made for: https, a host name, the usual port, no name or password in it.
inline bool linkAllowed(const QString& url){
    if(url.size()>MaxUrl||!url.startsWith(QLatin1String("https://")))return false;
    for(const auto ch:url){const auto c=ch.unicode();if(c<=0x20||c==0x7f||c=='['||c==']'||c=='"'||c=='<'||c=='>'||c=='\\')return false;}
    const QUrl parsed(url,QUrl::StrictMode);
    return parsed.isValid()&&parsed.scheme()==QLatin1String("https")&&!parsed.host().isEmpty()&&parsed.host().contains(QChar('.'))&&parsed.userInfo().isEmpty()&&parsed.port(443)==443;
}
// The site a link leads to, as readers know it: "www.youtube.com" is "youtube.com".
inline QString host(const QString& url){auto name=QUrl(url).host().toLower();if(name.startsWith(QLatin1String("www.")))name.remove(0,4);return name;}
// The message that carries a preview: the mark, then base64 of one line of JSON, a line feed and the picture's bytes.
// Empty when the preview cannot be sent (link not allowed, no title).
inline QString encode(LinkPreview p){
    p.title=plain(p.title,MaxTitle);p.description=plain(p.description,MaxDescription);p.site=plain(p.site,MaxSite);
    if(!linkAllowed(p.url)||p.title.isEmpty())return {};
    if(p.jpeg.size()>MaxJpeg||!p.jpeg.startsWith("\xff\xd8\xff"))p.jpeg.clear();
    for(int round=0;round<4;++round){
        QJsonObject fields{{"u",p.url},{"t",p.title}};if(!p.description.isEmpty())fields.insert("d",p.description);if(!p.site.isEmpty())fields.insert("s",p.site);
        QByteArray bytes=QJsonDocument(fields).toJson(QJsonDocument::Compact);if(!p.jpeg.isEmpty()){bytes+='\n';bytes+=p.jpeg;}
        const QString text=chatPreviewMark()+QString::fromLatin1(bytes.toBase64());if(text.size()<=MaxText)return text;
        if(round==0)p.description=plain(p.description,100);else if(round==1)p.description.clear();else if(round==2)p.jpeg.clear();}
    return {};
}
// What a message that starts with the mark carries; nothing when any part of it is not as `encode` writes it.
inline std::optional<LinkPreview> decode(const QString& text){
    if(!text.startsWith(chatPreviewMark())||text.size()>MaxText)return std::nullopt;
    const auto unpacked=QByteArray::fromBase64Encoding(text.mid(chatPreviewMark().size()).toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
    if(unpacked.decodingStatus!=QByteArray::Base64DecodingStatus::Ok)return std::nullopt;
    const QByteArray bytes=unpacked.decoded;const auto cut=bytes.indexOf('\n');
    const auto document=QJsonDocument::fromJson(cut<0?bytes:bytes.left(cut));if(!document.isObject())return std::nullopt;
    const auto fields=document.object();LinkPreview p;
    p.url=fields.value("u").toString();p.title=fields.value("t").toString();p.description=fields.value("d").toString();p.site=fields.value("s").toString();
    if(!linkAllowed(p.url)||p.title.isEmpty()||p.title!=plain(p.title,MaxTitle)||p.description!=plain(p.description,MaxDescription)||p.site!=plain(p.site,MaxSite))return std::nullopt;
    if(cut>=0){p.jpeg=bytes.mid(cut+1);if(p.jpeg.isEmpty()||p.jpeg.size()>MaxJpeg||!p.jpeg.startsWith("\xff\xd8\xff"))return std::nullopt;}
    return p;
}
// Whether a message's text holds this link, whole: a preview never speaks for a link its message does not show.
inline bool holds(const QString& body,const QString& url){
    if(url.isEmpty())return false;
    for(qsizetype at=body.indexOf(url);at>=0;at=body.indexOf(url,at+1)){const auto end=at+url.size();
        const bool before=at==0||body.at(at-1).isSpace()||body.at(at-1)==QChar(']')||body.at(at-1)==QChar('=');
        const bool after=end==body.size()||body.at(end).isSpace()||body.at(end)==QChar('[')||body.at(end)==QChar(']');
        if(before&&after)return true;}
    return false;
}
// The first link of a text a preview may be made for; empty when there is none.
inline QString firstLink(const QString& body){
    for(qsizetype at=body.indexOf(QLatin1String("https://"));at>=0;at=body.indexOf(QLatin1String("https://"),at+1)){
        if(at>0&&!body.at(at-1).isSpace()&&body.at(at-1)!=QChar(']')&&body.at(at-1)!=QChar('='))continue;
        qsizetype end=at;while(end<body.size()&&!body.at(end).isSpace()&&body.at(end)!=QChar('[')&&body.at(end)!=QChar(']'))++end;
        const QString url=body.mid(at,end-at);if(linkAllowed(url))return url;}
    return {};
}
}
