#pragma once
#include "social/social_link_preview.h"
#include <QBuffer>
#include <QColorSpace>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

// What Horizon reads on a page to prepare a link's preview, and the small picture it makes of the page's image.
// Nothing here touches the network: the bytes are handed in (social_link_fetcher.h fetches them).
namespace pgn::ui::link_page {
// The sites whose pages Horizon reads when the member writes a link to them. A page is read only for these: a link
// to any other site is sent as it is, without a preview, and Horizon contacts nothing. Each one was asked for real
// on 23 Dec 2026 and gave the words of its page; Reddit, Imgur and mersenneforum.org did not (they answer a reader
// that is no browser with a waiting page or a refusal), so they are not here.
inline const QStringList& sites(){
    static const QStringList list{"youtube.com","youtu.be","github.com","wikipedia.org","arxiv.org","oeis.org"};
    return list;
}
// Where these sites keep the pictures of their pages: a picture is fetched from one of them or from a listed site.
inline const QStringList& pictureSites(){
    static const QStringList list{"ytimg.com","githubassets.com","githubusercontent.com","wikimedia.org"};
    return list;
}
inline bool listed(const QString& url,const QStringList& names){
    if(!social::preview::linkAllowed(url))return false;
    const QString name=QUrl(url).host().toLower();
    for(const auto& site:names)if(name==site||name.endsWith(QChar('.')+site))return true;
    return false;
}
inline bool trusted(const QString& url){return listed(url,sites());}
inline bool pictureTrusted(const QString& url){return listed(url,sites())||listed(url,pictureSites());}
struct Told { QString title,description,site,image; };
// The few named characters pages use in a title, and the numbered ones.
inline QString unescaped(QString text){
    static const QRegularExpression numbered(QStringLiteral("&#(x[0-9a-fA-F]{1,6}|[0-9]{1,7});"));
    QString out;qsizetype from=0;
    for(auto it=numbered.globalMatch(text);it.hasNext();){const auto found=it.next();out+=text.mid(from,found.capturedStart()-from);from=found.capturedEnd();
        const QString digits=found.captured(1);bool good=false;const uint code=digits.startsWith(QChar('x'))?digits.mid(1).toUInt(&good,16):digits.toUInt(&good,10);
        if(good&&code<0x20)out+=QChar(' ');
        else if(good&&code<=0x10ffff&&!(code>=0xd800&&code<=0xdfff)){const char32_t one=code;out+=QString::fromUcs4(&one,1);}}
    out+=text.mid(from);
    out.replace(QLatin1String("&quot;"),QLatin1String("\""));out.replace(QLatin1String("&apos;"),QLatin1String("'"));out.replace(QLatin1String("&lt;"),QLatin1String("<"));out.replace(QLatin1String("&gt;"),QLatin1String(">"));
    out.replace(QLatin1String("&nbsp;"),QLatin1String(" "));out.replace(QLatin1String("&amp;"),QLatin1String("&"));
    return out;
}
// The Open Graph words of a page (ogp.me): og:title, og:description, og:site_name, og:image; without them, the
// page's own title and description. Only the head of the page is looked at.
inline Told read(const QByteArray& html,const QUrl& page){
    // Only the head is searched: the words for a preview stand there, and the body of a page is never matched.
    QByteArray head=html.left(1600000);{qsizetype end=head.indexOf("</head>");if(end<0)end=head.indexOf("</HEAD>");if(end>=0)head.truncate(end);}
    const QString text=QString::fromUtf8(head);Told out;
    static const QRegularExpression meta(QStringLiteral("<meta\\s+([^>]{1,4000})>"),QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression pair(QStringLiteral("([a-zA-Z:_-]+)\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s\"'>]+))"));
    static const QRegularExpression heading(QStringLiteral("<title[^>]{0,200}>([^<]{1,1000})</title>"),QRegularExpression::CaseInsensitiveOption);
    QString plainTitle,plainDescription;int seen=0;
    for(auto it=meta.globalMatch(text);it.hasNext()&&seen<600;++seen){const QString inside=it.next().captured(1);QString key,value;
        for(auto each=pair.globalMatch(inside);each.hasNext();){const auto found=each.next();const QString name=found.captured(1).toLower();
            const QString said=!found.captured(2).isNull()&&found.capturedStart(2)>=0?found.captured(2):found.capturedStart(3)>=0?found.captured(3):found.captured(4);
            if(name==QLatin1String("property")||name==QLatin1String("name"))key=said.trimmed().toLower();else if(name==QLatin1String("content"))value=said;}
        if(key.isEmpty()||value.trimmed().isEmpty())continue;value=unescaped(value);
        if(key==QLatin1String("og:title")&&out.title.isEmpty())out.title=value;
        else if(key==QLatin1String("og:description")&&out.description.isEmpty())out.description=value;
        else if(key==QLatin1String("og:site_name")&&out.site.isEmpty())out.site=value;
        else if((key==QLatin1String("og:image")||key==QLatin1String("og:image:secure_url")||key==QLatin1String("og:image:url"))&&out.image.isEmpty())out.image=value.trimmed();
        else if(key==QLatin1String("description")&&plainDescription.isEmpty())plainDescription=value;
        else if(key==QLatin1String("twitter:title")&&plainTitle.isEmpty())plainTitle=value;}
    if(out.title.isEmpty())out.title=plainTitle;
    if(out.title.isEmpty())if(const auto found=heading.match(text);found.hasMatch())out.title=unescaped(found.captured(1));
    if(out.description.isEmpty())out.description=plainDescription;
    out.title=social::preview::plain(out.title,social::preview::MaxTitle);out.description=social::preview::plain(out.description,social::preview::MaxDescription);out.site=social::preview::plain(out.site,social::preview::MaxSite);
    // The picture's address, made whole against the page's; kept only when a preview may be made for it (https).
    if(!out.image.isEmpty()){const QString whole=page.resolved(QUrl(out.image)).toString(QUrl::FullyEncoded);out.image=social::preview::linkAllowed(whole)?whole:QString{};}
    return out;
}
// The small picture that travels with a preview: the page's image reduced to fit 160 x 90, a JPEG of at most
// preview::MaxJpeg bytes. Empty when the bytes are no picture or when no small enough JPEG can be made of it.
// Only the four kinds of picture pages use (JPEG, PNG, WebP, GIF), told by the bytes themselves, and none of more
// than 16 million points: no other reader of pictures is handed bytes that come from a site.
inline QByteArray small(const QByteArray& bytes){
    if(bytes.isEmpty()||bytes.size()>4*1024*1024)return {};
    QBuffer in;in.setData(bytes);in.open(QIODevice::ReadOnly);QImageReader reader(&in);reader.setDecideFormatFromContent(true);reader.setAutoTransform(true);
    {const QByteArray kind=reader.format().toLower();if(kind!="jpeg"&&kind!="jpg"&&kind!="png"&&kind!="webp"&&kind!="gif")return {};}
    const QSize size=reader.size();if(!size.isValid()||size.width()<16||size.height()<16||size.width()>8000||size.height()>8000||qint64(size.width())*size.height()>16000000)return {};
    reader.setScaledSize(size.scaled(320,180,Qt::KeepAspectRatio).expandedTo(QSize(1,1)));   // read reduced: a large picture never fills the memory
    QImage image=reader.read();if(image.isNull())return {};
    // Plain colours on a white ground, and nothing else: a picture's colour profile and notes would travel with it
    // (the portrait on a Wikipedia page carried more of them than a whole preview may weigh).
    image=image.convertToFormat(image.hasAlphaChannel()?QImage::Format_ARGB32:QImage::Format_RGB32);
    if(image.colorSpace().isValid()&&image.colorSpace()!=QColorSpace(QColorSpace::SRgb))image.convertToColorSpace(QColorSpace(QColorSpace::SRgb));
    {QImage flat(image.size(),QImage::Format_RGB32);flat.fill(Qt::white);QPainter painter(&flat);painter.drawImage(0,0,image);painter.end();image=flat;}
    for(const QSize& fit:{QSize(160,90),QSize(128,72),QSize(96,54)}){
        const QImage reduced=image.scaled(image.size().scaled(fit,Qt::KeepAspectRatio).expandedTo(QSize(1,1)),Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
        for(int quality=72;quality>=24;quality-=8){QByteArray out;QBuffer to(&out);to.open(QIODevice::WriteOnly);
            if(reduced.save(&to,"JPEG",quality)&&out.size()<=social::preview::MaxJpeg&&out.startsWith("\xff\xd8\xff"))return out;}}
    return {};
}
}
