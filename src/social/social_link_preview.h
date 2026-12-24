#pragma once
#include "social/social_data.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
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

// Plain words on one line: no control character, no character that is not seen or that reorders the text (all of
// Unicode's "control" and "format" characters, but the two joiners emoji and some scripts are written with), no
// half of a character, spaces folded, cut to `most`.
inline QString plain(const QString& text,int most){
    QString out;out.reserve(text.size());bool space=false;
    for(qsizetype i=0;i<text.size();++i){
        char32_t c=text.at(i).unicode();int units=1;
        if(text.at(i).isHighSurrogate()&&i+1<text.size()&&text.at(i+1).isLowSurrogate()){c=QChar::surrogateToUcs4(text.at(i),text.at(i+1));units=2;}
        const auto kind=QChar::category(c);
        const bool unseen=c<=0x20||c==0x7f||c==0xa0||kind==QChar::Other_Control||kind==QChar::Other_Surrogate||kind==QChar::Separator_Line||kind==QChar::Separator_Paragraph
            ||(kind==QChar::Other_Format&&c!=0x200c&&c!=0x200d);
        if(unseen){space=!out.isEmpty();continue;}
        if(space){out+=QChar(' ');space=false;}
        out+=text.mid(i,units);i+=units-1;}
    if(out.size()>most){out.truncate(qMax(0,most-1));if(!out.isEmpty()&&out.back().isHighSurrogate())out.chop(1);while(out.endsWith(QChar(' ')))out.chop(1);out+=QChar(0x2026);}
    return out;
}
// A link a preview may be made for: https, a host name, the usual port, no name or password in it, and written in
// plain ASCII only (a name in another alphabet is then in its "xn--" form: a letter that only looks like a Latin one
// cannot pass for it, and nothing unseen hides in the address).
inline bool linkAllowed(const QString& url){
    if(url.size()>MaxUrl||!url.startsWith(QLatin1String("https://")))return false;
    for(const auto ch:url){const auto c=ch.unicode();if(c<=0x20||c>=0x7f||c=='['||c==']'||c=='"'||c=='<'||c=='>'||c=='\\')return false;}
    const QUrl parsed(url,QUrl::StrictMode);
    return parsed.isValid()&&parsed.scheme()==QLatin1String("https")&&!parsed.host().isEmpty()&&parsed.host().contains(QChar('.'))&&parsed.userInfo().isEmpty()&&parsed.port(443)==443;
}
// The site a link leads to, as readers know it: "www.youtube.com" is "youtube.com". Always the name the link really
// leads to, in ASCII: this is what a card shows as its site, never words the sender chose.
inline QString host(const QString& url){auto name=QString::fromLatin1(QUrl::toAce(QUrl(url).host())).toLower();if(name.startsWith(QLatin1String("www.")))name.remove(0,4);return name;}
// The site a card names. A sender's own words for it ("YouTube") are shown only when their letters are found in the
// name the link really leads to; anything else ("PayPal" on a link to another site) shows that real name instead.
inline QString shownSite(const LinkPreview& p){
    const QString real=host(p.url);
    const auto letters=[](const QString& text){QString out;for(const auto ch:text)if(ch.unicode()<0x7f&&ch.isLetterOrNumber())out+=ch.toLower();else if(ch.unicode()>=0x7f)return QString{};return out;};
    const QString said=letters(p.site);
    return said.size()>=3&&letters(real).contains(said)?p.site:real;
}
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
// Where the addresses of a text stand (http and https), each as a start and a length. The one cutter: what the
// conversation underlines, what a click opens and what a preview speaks for are the same letters. An address runs to
// the next space, angle or square bracket or quote; a closing parenthesis belongs to it only when it closes one opened
// inside it ("https://en.wikipedia.org/wiki/Gap_(mathematics)" is whole, "(see https://oeis.org/A005250)" stops before
// the parenthesis); the punctuation that ends a sentence is left out.
inline QVector<QPair<qsizetype,qsizetype>> linkSpans(const QString& body,int most=200){
    QVector<QPair<qsizetype,qsizetype>> out;qsizetype at=0;
    while(out.size()<most){
        const qsizetype secure=body.indexOf(QLatin1String("https://"),at),open=body.indexOf(QLatin1String("http://"),at);
        const qsizetype from=secure<0?open:open<0?secure:qMin(secure,open);if(from<0)break;
        qsizetype end=from;int depth=0;
        for(;end<body.size();++end){const QChar c=body.at(end);
            if(c.isSpace()||c==QChar('<')||c==QChar('>')||c==QChar('[')||c==QChar(']')||c==QChar('"'))break;
            if(c==QChar('('))++depth;else if(c==QChar(')')){if(depth==0)break;--depth;}}
        qsizetype length=end-from;
        for(bool again=true;again&&length>0;){again=false;const QChar last=body.at(from+length-1);
            if(QStringLiteral(".,;:!?'").contains(last)){--length;again=true;}
            else if(last==QChar('(')){--length;again=true;}}   // an opening one left open at the end is the sentence's
        const qsizetype head=body.at(from+4)==QChar('s')?8:7;
        if(length>head)out.append({from,length});
        at=qMax(end,from+head);}
    return out;
}
// The https links of a text, in the order they stand.
inline QStringList links(const QString& body){
    QStringList out;for(const auto& span:linkSpans(body)){if(out.size()>=20)break;const QString url=body.mid(span.first,span.second);if(url.startsWith(QLatin1String("https://")))out<<url;}
    return out;
}
// Whether a message's text shows this link: a preview never speaks for a link its message does not show.
inline bool holds(const QString& body,const QString& url){return !url.isEmpty()&&links(body).contains(url);}
// The first link of a text a preview may be made for; empty when there is none.
inline QString firstLink(const QString& body){for(const auto& url:links(body))if(linkAllowed(url))return url;return {};}
}
