#pragma once
// Profile pictures of the chat. A member's picture is a small square image, signed by their chat identity like any
// message and carried by the same relays, in a reserved channel no conversation shows. Every Horizon keeps the
// pictures it received on its own disk and reads them from there: a picture travels when it is chosen or changed,
// not with each message. The same identity on several computers shows the same picture on all of them, the latest
// one winning.
//
// What is read from the network is a stranger's bytes: only a JPEG of exactly Side x Side pixels and at most
// MaxBytes is ever decoded, and never on the thread that draws the window (prepare() and checked() are called from
// the service's worker).
#include <QBuffer>
#include <QByteArray>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QStringList>
#include <optional>

namespace pgn::social::faces {
inline const QString& channelId(){static const QString id=QStringLiteral("sys/face-1");return id;}
constexpr int Side=96;              // pixels: sharp at twice the largest size it is drawn at
constexpr int MaxBytes=11000;       // the whole picture
constexpr int ChunkChars=3600;      // base64 characters per message; a message carries 4000 characters at most
constexpr int MaxParts=5;
constexpr qint64 MaxFileBytes=30*1024*1024;

// One message of the channel: a piece of a picture, or (count 0) "I have no picture any more".
struct Part{QString id;int index{},count{};QByteArray chunk;bool operator==(const Part&)const=default;};

inline bool pictureId(const QString& id){static const QRegularExpression shape("^[0-9a-f]{16}$");return shape.match(id).hasMatch();}
// The messages that carry a picture, in order; one message saying "none" when the picture is empty.
inline QStringList encode(const QByteArray& jpeg,const QString& id){
    const auto text=[&](int index,int count,const QByteArray& chunk){
        return QString::fromUtf8(QJsonDocument(QJsonObject{{"v",1},{"id",id},{"i",index},{"n",count},{"d",QString::fromLatin1(chunk)}}).toJson(QJsonDocument::Compact));};
    if(jpeg.isEmpty())return {text(0,0,{})};
    const auto base=jpeg.toBase64();QStringList out;const int count=int((base.size()+ChunkChars-1)/ChunkChars);
    if(jpeg.size()>MaxBytes||count>MaxParts)return {};
    for(int i=0;i<count;++i)out<<text(i,count,base.mid(qsizetype(i)*ChunkChars,ChunkChars));
    return out;
}
inline std::optional<Part> decode(const QString& text){
    if(text.size()>4000||!text.startsWith('{'))return {};
    QJsonParseError error;const auto document=QJsonDocument::fromJson(text.toUtf8(),&error);
    if(error.error!=QJsonParseError::NoError||!document.isObject())return {};
    const auto o=document.object();
    if(o.size()!=5||o.value("v").toInt()!=1||!o.value("id").isString()||!pictureId(o.value("id").toString())||!o.value("i").isDouble()||!o.value("n").isDouble()||!o.value("d").isString())return {};
    Part part;part.id=o.value("id").toString();part.index=o.value("i").toInt(-1);part.count=o.value("n").toInt(-1);
    const auto data=o.value("d").toString();
    if(part.count<0||part.count>MaxParts||part.index<0||(part.count==0?part.index!=0||!data.isEmpty():part.index>=part.count||data.isEmpty())||data.size()>ChunkChars)return {};
    static const QRegularExpression base64("^[A-Za-z0-9+/]*={0,2}$");
    if(!base64.match(data).hasMatch())return {};
    part.chunk=data.toLatin1();return part;
}
// The picture back from its pieces, or nothing when they do not make one.
inline QByteArray join(const QVector<QByteArray>& chunks){
    QByteArray base;for(const auto& chunk:chunks)base+=chunk;
    const auto bytes=QByteArray::fromBase64(base,QByteArray::AbortOnBase64DecodingErrors);
    return bytes.isEmpty()||bytes.size()>MaxBytes||bytes.toBase64()!=base?QByteArray{}:bytes;
}
// A stranger's bytes: decoded only when they are a JPEG of exactly the expected size. Null otherwise.
inline QImage checked(const QByteArray& bytes){
    // From its first marker to its last: a picture cut short would be decoded with its missing part filled in.
    if(bytes.isEmpty()||bytes.size()>MaxBytes||!bytes.startsWith("\xff\xd8\xff")||!bytes.endsWith("\xff\xd9"))return {};
    QBuffer buffer;buffer.setData(bytes);if(!buffer.open(QIODevice::ReadOnly))return {};
    QImageReader reader(&buffer,"jpeg");reader.setDecideFormatFromContent(false);
    if(!reader.canRead()||reader.size()!=QSize(Side,Side))return {};
    QImage image;if(!reader.read(&image)||image.size()!=QSize(Side,Side))return {};
    return image.convertToFormat(QImage::Format_RGB32);
}
inline QImage readSource(const QString& file, QString* error = nullptr) {
    const auto fail=[&](const char* reason){if(error)*error=QString::fromLatin1(reason);return QImage{};};
    const QFileInfo info(file);
    if(!info.isFile()||info.size()<=0)return fail("This file cannot be read.");
    if(info.size()>MaxFileBytes)return fail("Choose an image under 30 MB.");
    QImageReader reader(file);
    reader.setAutoTransform(true);
    reader.setDecideFormatFromContent(true);
    const auto format=reader.format();
    const auto size=reader.size();
    if((format!="jpeg"&&format!="png"&&format!="gif")||!reader.canRead()||size.isEmpty())
        return fail("Choose a readable JPEG, PNG or GIF.");
    if(qint64(size.width())*size.height()>64000000)return fail("Choose an image under 64 million pixels.");
    constexpr int maxSourceSide=Side*16;
    if(qMax(size.width(),size.height())>maxSourceSide) {
        const auto scaled=size.scaled(maxSourceSide,maxSourceSide,Qt::KeepAspectRatio);
        reader.setScaledSize({qMax(1,scaled.width()),qMax(1,scaled.height())});
    }
    // Read the first frame. The network stores a still JPEG.
    QImage image;
    if(!reader.read(&image)||image.isNull())return fail("This picture could not be read.");
    image.setDevicePixelRatio(1);
    return image;
}

inline QByteArray encodeCrop(const QImage& image, const QRectF& source, QString* error = nullptr) {
    const auto fail=[&](const char* reason){if(error)*error=QString::fromLatin1(reason);return QByteArray{};};
    if(image.isNull()||source.isEmpty())return fail("Choose an image first.");
    QImage flat(Side,Side,QImage::Format_RGB32);
    flat.fill(QColor("#061b22"));
    {
        QPainter painter(&flat);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRectF(0,0,Side,Side),image,source);
    }
    for(int quality=86;quality>=30;quality-=8){
        QByteArray bytes;
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::WriteOnly);
        if(!flat.save(&buffer,"jpeg",quality))return fail("This picture could not be prepared.");
        if(bytes.size()<=MaxBytes&&!checked(bytes).isNull())return bytes;
    }
    return fail("This picture could not be made small enough.");
}

inline QByteArray prepare(const QString& file,QString* error=nullptr){
    const auto image=readSource(file,error);
    if(image.isNull())return {};
    const int side=qMin(image.width(),image.height());
    return encodeCrop(image,QRectF((image.width()-side)/2.,(image.height()-side)/2.,side,side),error);
}} // namespace pgn::social::faces
