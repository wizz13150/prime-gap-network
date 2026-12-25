#undef NDEBUG
// Profile pictures of the chat: what a picture is made of, and everything that must never be decoded or shown.
#include "social/social_faces.h"
#include <QGuiApplication>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>
using namespace pgn::social;
namespace {
int checks=0;
void expect(bool good,const char* why){++checks;if(!good){std::fprintf(stderr,"FAILED after %d checks: %s\n",checks,why);std::fflush(stderr);std::exit(1);}}
QImage drawn(int w,int h,bool rich=false){QImage image(w,h,QImage::Format_ARGB32);for(int y=0;y<h;++y)for(int x=0;x<w;++x)image.setPixel(x,y,rich?qRgba((x*37+y*91)%256,(x*x+y*17)%256,(x*y+9)%256,255):qRgba((x*3)%256,(y*2)%256,(x+y)%256,255));return image;}
QByteArray bytesOf(const QImage& image,const char* format,int quality=-1){QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);image.save(&buffer,format,quality);return bytes;}
}
int main(int argc,char** argv){
    QGuiApplication app(argc,argv);QTemporaryDir temp;expect(temp.isValid(),"No temporary folder");
    // From a member's file to the picture that travels.
    expect(drawn(1920,1080).save(temp.filePath("wide.png"))&&drawn(700,2000,true).save(temp.filePath("tall.jpg"),"jpeg",95)&&drawn(40,40).save(temp.filePath("small.png"))&&drawn(8,8).save(temp.filePath("tiny.png")),"The trial files could not be written");
    QString error;
    for(const auto* name:{"wide.png","tall.jpg","small.png","tiny.png"}){
        const auto made=faces::prepare(temp.filePath(name),&error);
        expect(!made.isEmpty()&&made.size()<=faces::MaxBytes&&faces::checked(made).size()==QSize(faces::Side,faces::Side),"A photo is not made into a small square picture");
        const auto texts=faces::encode(made,"0123456789abcdef");
        expect(!texts.isEmpty()&&texts.size()<=faces::MaxParts,"A picture takes more messages than allowed");
        QVector<QByteArray> chunks;for(int i=0;i<texts.size();++i){expect(texts[i].size()<=4000,"A piece of a picture is longer than a message");const auto part=faces::decode(texts[i]);
            expect(part&&part->id=="0123456789abcdef"&&part->index==i&&part->count==texts.size(),"A piece of a picture is not read back");chunks<<part->chunk;}
        expect(faces::join(chunks)==made,"A picture is not the same after its journey");
    }
    // The picture is cut around its centre: a wide photo keeps its middle, not its left edge.
    {QImage flag(300,100,QImage::Format_RGB32);flag.fill(Qt::red);for(int y=0;y<100;++y)for(int x=100;x<200;++x)flag.setPixel(x,y,qRgb(0,0,255));expect(flag.save(temp.filePath("flag.png")),"No flag");
     const auto image=faces::checked(faces::prepare(temp.filePath("flag.png")));const auto middle=image.pixelColor(48,48),edge=image.pixelColor(3,48);
     expect(middle.blue()>180&&middle.red()<80&&edge.blue()>180,"A wide photo is not cut around its centre");}
    // Transparent parts take the chat's background instead of turning black or white at random.
    {QImage clear(200,200,QImage::Format_ARGB32);clear.fill(Qt::transparent);expect(clear.save(temp.filePath("clear.png")),"No transparent file");
     const auto colour=faces::checked(faces::prepare(temp.filePath("clear.png"))).pixelColor(48,48);expect(qAbs(colour.red()-6)<12&&qAbs(colour.green()-27)<12&&qAbs(colour.blue()-34)<12,"A transparent picture does not take the chat's background");}
    // What is not a picture, or not one Horizon accepts, is refused with a reason.
    {QFile junk(temp.filePath("junk.png"));expect(junk.open(QIODevice::WriteOnly)&&junk.write(QByteArray(5000,'x'))>0,"No junk file");}
    {QFile empty(temp.filePath("empty.png"));expect(empty.open(QIODevice::WriteOnly),"No empty file");}
    for(const auto* name:{"junk.png","empty.png","missing.png"}){error.clear();expect(faces::prepare(temp.filePath(name),&error).isEmpty()&&!error.isEmpty(),"A file that is not a usable picture was accepted, or refused without a reason");}
    expect(faces::prepare(temp.path(),&error).isEmpty(),"A folder was accepted as a picture");
    // Two one-pixel frames, red then blue. The wire image must use the first frame.
    {
        QFile gif(temp.filePath("two-frames.gif"));
        const auto bytes=QByteArray::fromHex(
            "47494638396101000100800000ff00000000ff"
            "21f90400010000002c0000000001000100000202440100"
            "21f90400010000002c00000000010001000002024c01003b");
        expect(gif.open(QIODevice::WriteOnly)&&gif.write(bytes)==bytes.size(),"No animated fixture");
        gif.close();
        const auto image=faces::checked(faces::prepare(gif.fileName(),&error));
        expect(!image.isNull()&&image.pixelColor(48,48).red()>200&&image.pixelColor(48,48).blue()<40,
               "An animated image must use its first frame");
    }
    {
        QFile huge(temp.filePath("huge.png"));
        expect(huge.open(QIODevice::WriteOnly)&&huge.resize(faces::MaxFileBytes+1),"No large-file fixture");
        huge.close();
        error.clear();
        expect(faces::readSource(huge.fileName(),&error).isNull()&&error.contains("30 MB"),"The file limit must be checked before decoding");
    }
    // Bytes from the network: only a JPEG of exactly the expected size is decoded.
    const auto good=bytesOf(drawn(faces::Side,faces::Side),"jpeg",80);
    expect(!faces::checked(good).isNull(),"A well-formed picture is refused");
    expect(faces::checked(bytesOf(drawn(faces::Side,faces::Side),"png")).isNull(),"A PNG is decoded as a profile picture");
    expect(faces::checked(bytesOf(drawn(faces::Side+1,faces::Side),"jpeg",80)).isNull()&&faces::checked(bytesOf(drawn(64,64),"jpeg",80)).isNull()&&faces::checked(bytesOf(drawn(1200,1200),"jpeg",1).left(faces::MaxBytes)).isNull(),"A picture of another size is decoded");
    expect(faces::checked({}).isNull()&&faces::checked(QByteArray(200,'\xff')).isNull()&&faces::checked(good.left(good.size()/2)).isNull()&&faces::checked(good+QByteArray(faces::MaxBytes,'0')).isNull(),"Empty, cut or oversized bytes are decoded");
    // Messages: one "none", pieces in order, and nothing else.
    {const auto none=faces::encode({},"00000000000000aa");expect(none.size()==1,"Removing a picture is not one message");const auto part=faces::decode(none.first());expect(part&&part->count==0&&part->chunk.isEmpty(),"The message that removes a picture is not read back");}
    expect(faces::encode(QByteArray(faces::MaxBytes+1,'a'),"00000000000000aa").isEmpty(),"A picture over the limit is cut into messages");
    const auto piece=faces::encode(good,"00000000000000aa").first();
    for(const QString& bad:{QString("hello"),QString("{}"),QString("[1,2]"),QString(piece).replace("\"v\":1","\"v\":2"),QString(piece).replace("00000000000000aa","00000000000000AA"),QString(piece).replace("00000000000000aa","short"),
                            QString(piece).replace("\"i\":0","\"i\":7"),QString(piece).replace("\"i\":0","\"i\":-1"),QString(piece).replace("\"n\":","\"x\":1,\"n\":"),QString(piece).replace("\"d\":\"","\"d\":\"*"),
                            QString("{\"d\":\"\",\"i\":0,\"id\":\"00000000000000aa\",\"n\":1,\"v\":1}"),QString("{\"d\":\"AAAA\",\"i\":0,\"id\":\"00000000000000aa\",\"n\":0,\"v\":1}"),
                            QString("{\"d\":\"AAAA\",\"i\":0,\"id\":\"00000000000000aa\",\"n\":99,\"v\":1}"),QString("{\"d\":\"%1\",\"i\":0,\"id\":\"00000000000000aa\",\"n\":1,\"v\":1}").arg(QString(faces::ChunkChars+4,'A'))})
        expect(!faces::decode(bad),"A malformed piece of a picture is read");
    expect(faces::join({"AAAA","!!!!"}).isEmpty()&&faces::join({}).isEmpty(),"Pieces that are not a picture are joined");
    std::printf("social faces: %d checks passed\n",checks);return 0;
}
