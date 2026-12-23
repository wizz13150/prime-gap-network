#undef NDEBUG
// A link's preview on the sender's side: which sites are asked, what is read on a page, the small picture made of
// the page's image, and every way a site may answer. No network here: the answers are written in the test.
#include "ui/social_link_fetcher.h"
#include <QColorSpace>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QHash>
#include <QThread>
#include <cstdio>
using namespace pgn;
using namespace pgn::ui;
namespace {
int checks=0;
void expect(bool good,const char* why){++checks;if(!good){std::fprintf(stderr,"FAILED after %d checks: %s\n",checks,why);std::fflush(stderr);std::exit(1);}}
QByteArray bytesOf(const QImage& image,const char* format,int quality=-1){QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);image.save(&buffer,format,quality);return bytes;}
QImage drawn(int w,int h,bool clear=false){QImage image(w,h,QImage::Format_ARGB32);for(int y=0;y<h;++y)for(int x=0;x<w;++x)image.setPixel(x,y,qRgba((x*37+y*91)%256,(x*x+y*17)%256,(x*y+9)%256,clear&&x<w/2?0:255));return image;}
template<class F>bool waitFor(F done,int ms=4000){QElapsedTimer clock;clock.start();while(!done()&&clock.elapsed()<ms){QCoreApplication::processEvents();QThread::msleep(5);}return done();}
LinkAnswer page(const QByteArray& html){LinkAnswer a;a.status=200;a.type="text/html; charset=utf-8";a.body=html;return a;}
LinkAnswer moved(const QString& where,int status=302){LinkAnswer a;a.status=status;a.location=where;return a;}
LinkAnswer image(const QByteArray& bytes){LinkAnswer a;a.status=200;a.type="image/png";a.body=bytes;return a;}
// A site in the test: what each address answers; an address that is not listed never answers.
struct Sites {
    QHash<QString,LinkAnswer> answers;QStringList asked;
    SocialLinkFetcher::Get get(){return [this](QUrl url,qint64 most,std::function<void(LinkAnswer)> done){
        const QString key=url.toString(QUrl::FullyEncoded);asked<<key;const auto found=answers.constFind(key);if(found==answers.cend())return;
        LinkAnswer answer=*found;if(answer.body.size()>most){answer.body.truncate(most);answer.cut=true;}done(answer);};}
};
struct Got { bool answered{};std::optional<social::LinkPreview> preview; };
SocialLinkFetcher::Done into(Got& got){return [&got](std::optional<social::LinkPreview> found){expect(!got.answered,"A request answered twice");got.answered=true;got.preview=std::move(found);};}
}
int main(int argc,char** argv){
    QGuiApplication app(argc,argv);
    // Which sites are asked.
    expect(link_page::trusted("https://www.youtube.com/watch?v=1")&&link_page::trusted("https://youtu.be/abc")&&link_page::trusted("https://en.wikipedia.org/wiki/Prime_gap")&&link_page::trusted("https://github.com/a/b"),"A listed site is not asked");
    expect(!link_page::trusted("https://evil.example/youtube.com")&&!link_page::trusted("https://youtube.com.evil.example/")&&!link_page::trusted("https://notyoutube.com/")&&!link_page::trusted("https://example.org/"),"A site that is not listed is asked");
    expect(!link_page::trusted("http://www.youtube.com/watch?v=1")&&!link_page::trusted("https://user@youtube.com/")&&!link_page::trusted("https://youtube.com:8443/")&&!link_page::trusted("ftp://youtube.com/")&&!link_page::trusted("https://youtube.com/a b"),"A link that is not plain https is asked");
    expect(link_page::pictureTrusted("https://i.ytimg.com/vi/abc/hq.jpg")&&link_page::pictureTrusted("https://upload.wikimedia.org/x.png")&&!link_page::pictureTrusted("https://tracker.example/p.png")&&!link_page::pictureTrusted("http://i.ytimg.com/vi/abc/hq.jpg"),"Pictures are asked of the wrong sites");
    // What is read on a page.
    {const QByteArray html="<html><head><title>Plain &amp; simple</title>\n<meta property=\"og:title\" content=\"A record &quot;prime gap&quot; &#8211; merit 41 &#x1F389;\">"
        "<meta content='How it was found &amp; checked' property='og:description'><meta property=og:site_name content=YouTube>"
        "<meta property=\"og:image\" content=\"/vi/abc/hq.jpg\"><meta name=\"description\" content=\"not this one\"></head><body>x</body></html>";
     const auto told=link_page::read(html,QUrl("https://www.youtube.com/watch?v=abc"));
     expect(told.title==QString::fromUtf8("A record \"prime gap\" \u2013 merit 41 \U0001F389"),"The title of a page is not read as written");
     expect(told.description=="How it was found & checked"&&told.site=="YouTube","The description or the site of a page is not read");
     expect(told.image=="https://www.youtube.com/vi/abc/hq.jpg","The address of a page's picture is not made whole");}
    {const auto told=link_page::read("<head><TITLE>Prime gap - Wikipedia</TITLE><meta name=\"description\" content=\"A prime gap is the difference between two successive primes.\"><meta property=\"og:image\" content=\"http://upload.wikimedia.org/x.png\"></head>",QUrl("https://en.wikipedia.org/wiki/Prime_gap"));
     expect(told.title=="Prime gap - Wikipedia"&&told.description.startsWith("A prime gap is")&&told.site.isEmpty()&&told.image.isEmpty(),"A page without Open Graph words is not read from its title, or a picture that is not https is kept");}
    {const auto told=link_page::read(QByteArray("<meta property=\"og:title\" content=\"")+QByteArray(900,'t')+"\"><meta property=\"og:description\" content=\"line one\n\tline&#10;two \xE2\x80\xAE reversed\">",QUrl("https://github.com/a/b"));
     expect(told.title.size()==social::preview::MaxTitle&&told.description=="line one line two reversed","Long words are not cut, or characters that break or reorder the line are kept");}
    expect(link_page::read("",QUrl("https://github.com/")).title.isEmpty()&&link_page::read("<html><body>no head at all</body></html>",QUrl("https://github.com/")).title.isEmpty()&&link_page::read(QByteArray(200000,'<'),QUrl("https://github.com/")).title.isEmpty(),"Words are read on a page that has none");
    // The small picture.
    {const QByteArray big=bytesOf(drawn(1280,720),"PNG"),small=link_page::small(big);const QImage back=QImage::fromData(small,"JPEG");
     expect(!small.isEmpty()&&small.size()<=social::preview::MaxJpeg&&small.startsWith("\xff\xd8\xff")&&!back.isNull()&&back.width()<=160&&back.height()<=90&&back.width()>=90,"A page's picture is not made small enough to travel");
     const QByteArray clear=link_page::small(bytesOf(drawn(400,300,true),"PNG"));const QImage flat=QImage::fromData(clear,"JPEG");
     expect(!flat.isNull()&&qRed(flat.pixel(2,flat.height()/2))>200&&qGreen(flat.pixel(2,flat.height()/2))>200,"A picture with a clear part does not get a white ground");
     {QImage noted=drawn(640,360);noted.setColorSpace(QColorSpace(QColorSpace::AdobeRgb));noted.setText("Description",QString(6000,'x'));const QByteArray carried=bytesOf(noted,"PNG");
      const QByteArray light=link_page::small(carried);expect(carried.size()>6000&&!light.isEmpty()&&light.size()<=social::preview::MaxJpeg&&!light.contains("xxxxxxxx"),"A picture's notes or colour profile travel with a preview, or keep it from being made");}
     expect(link_page::small("not a picture at all").isEmpty()&&link_page::small({}).isEmpty()&&link_page::small(big.left(big.size()/3)).isEmpty()&&link_page::small(bytesOf(drawn(8,8),"PNG")).isEmpty(),"Bytes that are no usable picture make a picture");}
    // The whole way, as sites may answer.
    const QByteArray html="<head><meta property=\"og:title\" content=\"A record prime gap\"><meta property=\"og:description\" content=\"How it was found\"><meta property=\"og:site_name\" content=\"YouTube\"><meta property=\"og:image\" content=\"https://i.ytimg.com/vi/abc/hq.jpg\"></head>";
    const QByteArray picture=bytesOf(drawn(640,360),"PNG");const QString link="https://www.youtube.com/watch?v=abc",shot="https://i.ytimg.com/vi/abc/hq.jpg";
    {Sites sites;sites.answers.insert(link,page(html));sites.answers.insert(shot,image(picture));SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch(link,into(got));
     expect(fetcher.busy()&&waitFor([&]{return got.answered;})&&!fetcher.busy(),"A preview is never ready");
     expect(got.preview&&got.preview->url==link&&got.preview->title=="A record prime gap"&&got.preview->description=="How it was found"&&got.preview->site=="YouTube"&&!got.preview->jpeg.isEmpty()&&got.preview->jpeg.size()<=social::preview::MaxJpeg,"The preview of a page is not what the page tells");
     expect(sites.asked==QStringList({link,shot}),"Something else than the page and its picture was asked");
     const auto back=social::preview::decode(social::preview::encode(*got.preview));expect(back&&back->title==got.preview->title&&back->jpeg==got.preview->jpeg,"A prepared preview does not travel");}
    {Sites sites;SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch("https://example.org/page",into(got));expect(got.answered&&!got.preview&&sites.asked.isEmpty(),"A site that is not listed was contacted");
     Got plain;fetcher.fetch("http://www.youtube.com/watch?v=abc",into(plain));expect(plain.answered&&!plain.preview&&sites.asked.isEmpty(),"A link that is not https was contacted");}
    {Sites sites;sites.answers.insert("https://youtu.be/abc",moved(link,301));sites.answers.insert(link,page(html));sites.answers.insert(shot,image(picture));SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch("https://youtu.be/abc",into(got));
     expect(waitFor([&]{return got.answered;})&&got.preview&&got.preview->url=="https://youtu.be/abc"&&got.preview->title=="A record prime gap","A listed site that sends to another listed site gives no preview, or the preview names another link than the one written");}
    {Sites sites;sites.answers.insert(link,moved("https://evil.example/landing"));SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch(link,into(got));
     expect(got.answered&&!got.preview&&sites.asked==QStringList{link},"A redirection to a site that is not listed was followed");}
    {Sites sites;sites.answers.insert(link,moved("https://consent.youtube.com/m?continue=x"));sites.answers.insert("https://consent.youtube.com/m?continue=x",page("<title>Before you continue to YouTube</title>"));SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch(link,into(got));
     expect(waitFor([&]{return got.answered;})&&!got.preview,"A page that only asks for a consent is taken for the page of the link");}
    {Sites sites;sites.answers.insert(link,page("<head><title>YouTube</title><meta property=\"og:title\" content=\"YouTube\"><meta property=\"og:site_name\" content=\"YouTube\"></head>"));SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch(link,into(got));
     expect(waitFor([&]{return got.answered;})&&!got.preview,"A page that only names its site gives a preview");}
    {Sites sites;for(int n=0;n<6;++n)sites.answers.insert(QString("https://github.com/hop%1").arg(n),moved(QString("/hop%1").arg(n+1)));SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch("https://github.com/hop0",into(got));
     expect(got.answered&&!got.preview&&sites.asked.size()==SocialLinkFetcher::MaxHops+1,"Redirections are followed without end");}
    {Sites sites;auto gone=page("<title>Not found</title>");gone.status=404;sites.answers.insert(link,gone);SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch(link,into(got));expect(got.answered&&!got.preview,"A page that was not found gives a preview");
     LinkAnswer silent;silent.failed=true;sites.answers.insert(link,silent);Got none;fetcher.fetch(link,into(none));expect(none.answered&&!none.preview,"A site that does not answer gives a preview");
     auto file=page(html);file.type="application/pdf";sites.answers.insert(link,file);Got other;fetcher.fetch(link,into(other));expect(other.answered&&!other.preview,"Something that is no page gives a preview");}
    {Sites sites;QByteArray elsewhere=html;elsewhere.replace("https://i.ytimg.com/vi/abc/hq.jpg","https://tracker.example/pixel.png");sites.answers.insert(link,page(elsewhere));SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch(link,into(got));
     expect(waitFor([&]{return got.answered;})&&got.preview&&got.preview->jpeg.isEmpty()&&sites.asked==QStringList{link},"A picture was asked of a site that is not listed");}
    {Sites sites;sites.answers.insert(link,page(html));auto gone=image("x");gone.status=404;sites.answers.insert(shot,gone);SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch(link,into(got));
     expect(waitFor([&]{return got.answered;})&&got.preview&&got.preview->jpeg.isEmpty()&&got.preview->title=="A record prime gap","A page whose picture is missing gives no preview");
     sites.answers.insert(shot,image(QByteArray(int(SocialLinkFetcher::MaxPicture)+10,'x')));Got heavy;fetcher.fetch(link,into(heavy));expect(waitFor([&]{return heavy.answered;})&&heavy.preview&&heavy.preview->jpeg.isEmpty(),"A picture far too heavy is kept");
     sites.answers.insert(shot,image("not a picture"));Got broken;fetcher.fetch(link,into(broken));expect(waitFor([&]{return broken.answered;})&&broken.preview&&broken.preview->jpeg.isEmpty(),"Bytes that are no picture travel with a preview");}
    {Sites sites;sites.answers.insert(shot,image(picture));sites.answers.insert(link,page(QByteArray(int(SocialLinkFetcher::MaxPage),' ')+html));SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch(link,into(got));
     expect(waitFor([&]{return got.answered;})&&!got.preview,"Words are read beyond the part of a page that is kept");
     sites.answers.insert(link,page(html+QByteArray(int(SocialLinkFetcher::MaxPage),' ')));Got head;fetcher.fetch(link,into(head));expect(waitFor([&]{return head.answered;})&&head.preview&&head.preview->title=="A record prime gap","A long page whose head tells everything gives no preview");}
    // A site that never answers: a few seconds at most, and what is known then is what is answered.
    {Sites sites;SocialLinkFetcher fetcher(sites.get(),250);Got got;QElapsedTimer clock;clock.start();fetcher.fetch(link,into(got));
     expect(waitFor([&]{return got.answered;},3000)&&!got.preview&&clock.elapsed()>=200,"A site that never answers keeps the member waiting, or is given up at once");
     sites.answers.insert(link,page(html));Got words;fetcher.fetch(link,into(words));expect(waitFor([&]{return words.answered;},3000)&&words.preview&&words.preview->jpeg.isEmpty(),"A picture that never comes keeps the words of the page from being sent");}
    // A new link ends the reading of the one before; an answer that comes late changes nothing.
    {Sites sites;std::function<void(LinkAnswer)> late;SocialLinkFetcher fetcher([&](QUrl url,qint64 most,std::function<void(LinkAnswer)> done){if(url.host()=="github.com"){late=std::move(done);return;}sites.get()(url,most,std::move(done));});
     sites.answers.insert(link,page(html));sites.answers.insert(shot,image(picture));Got first,second;fetcher.fetch("https://github.com/a/b",into(first));expect(!first.answered&&bool(late),"The first page was not asked");
     fetcher.fetch(link,into(second));expect(first.answered&&!first.preview,"A request replaced by another never answers");
     late(page("<title>Late</title>"));expect(waitFor([&]{return second.answered;})&&second.preview&&second.preview->title=="A record prime gap","A late answer for another link changed the preview");}
    {Got got;{Sites sites;SocialLinkFetcher fetcher(sites.get());fetcher.fetch(link,into(got));}for(int n=0;n<20;++n){QCoreApplication::processEvents();QThread::msleep(2);}expect(!got.answered,"A fetcher that is gone still answers");}
    std::printf("social link: %d checks passed\n",checks);return 0;
}
