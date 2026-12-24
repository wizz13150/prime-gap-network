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
    // Only the head is searched: words written after it are not the page's words for a preview.
    {const auto told=link_page::read("<head><title>The head</title></head><body><meta property=\"og:title\" content=\"Written in the body\"><meta property=\"og:image\" content=\"https://i.ytimg.com/x.jpg\"></body>",QUrl("https://github.com/a"));
     expect(told.title=="The head"&&told.image.isEmpty(),"Words written in the body of a page are taken for its own");}
    // Pages written to cost time: each is read in a moment (the bound is wide: the machine may be busy).
    {QElapsedTimer clock;clock.start();
     QByteArray tags;for(int n=0;n<40000;++n)tags+="<meta property=\"og:title\" content=\"\"><title ";
     expect(link_page::read(tags,QUrl("https://github.com/")).title.isEmpty(),"A page of empty words gives a title");
     expect(link_page::read(QByteArray("<title")+QByteArray(1500000,' '),QUrl("https://github.com/")).title.isEmpty(),"A title that never closes is read");
     expect(link_page::read(QByteArray("<meta ")+QByteArray(1500000,'a'),QUrl("https://github.com/")).title.isEmpty()&&link_page::read(QByteArray(1500000,'='),QUrl("https://github.com/")).title.isEmpty(),"A page of one endless word gives a title");
     expect(clock.elapsed()<8000,"A page written to cost time keeps Horizon reading");}
    // Characters nobody sees leave the words; the joiners emoji are written with stay.
    {using social::preview::plain;const QString family=QString::fromUtf8("\U0001F468\u200D\U0001F469\u200D\U0001F467");
     expect(plain(QString::fromUtf8("pay\u00ADpal \u2060safe\u200E \U000E0041x"),80)=="pay pal safe x","Characters that are not seen stay in the words of a preview");
     expect(plain(family,80)==family&&plain(QString(QChar(0xD83D))+"a",80)=="a"&&plain(QString::fromUtf8("a\u2028b")+QChar(0x85)+"c",80)=="a b c","Emoji written with joiners are broken, or half a character or a line break stays");}
    // The addresses of a text: one cutter for what is underlined, opened and previewed.
    {using social::preview::links;using social::preview::linkSpans;
     expect(links("See https://en.wikipedia.org/wiki/Gap_(mathematics) now")==QStringList{"https://en.wikipedia.org/wiki/Gap_(mathematics)"},"A link that holds parentheses is cut at them");
     expect(links("(see https://oeis.org/A005250) and (https://oeis.org/A002386).")==QStringList({"https://oeis.org/A005250","https://oeis.org/A002386"}),"The parenthesis of a sentence is taken into its link");
     expect(links("https://en.wikipedia.org/wiki/A_(b)_(c), https://github.com/a/b( https://github.com/x?y=(1")==QStringList({"https://en.wikipedia.org/wiki/A_(b)_(c)","https://github.com/a/b","https://github.com/x?y=(1"}),"Parentheses inside a link are not counted");
     expect(links("https://github.com/a.\nhttps://github.com/b\u00a0c https://github.com/d\u2029https://github.com/e!?")==QStringList({"https://github.com/a","https://github.com/b","https://github.com/d","https://github.com/e"}),"A link is not cut at every kind of space");
     expect(links("https:// https://. http://github.com/plain https://[x] <https://github.com/in>")==QStringList{"https://github.com/in"}&&linkSpans("go http://github.com/plain now")==QVector<QPair<qsizetype,qsizetype>>{{3,23}},"Something that is no https link is listed, or a plain http address is not found");
     QString many;for(int n=0;n<400;++n)many+=QString("https://github.com/%1 ").arg(n);expect(links(many).size()==20&&linkSpans(many).size()==200&&linkSpans(QString(100000,'h')+"ttps://").isEmpty(),"Links are listed without end");}
    // An address is plain ASCII, and the site shown is the name it really leads to.
    {using namespace social;using namespace social::preview;LinkPreview told;told.url=QString::fromUtf8("https://\u0430pple.com/");told.title="A title";told.site="Apple";
     expect(!linkAllowed(told.url)&&encode(told).isEmpty()&&!linkAllowed(QString::fromUtf8("https://github.com/a\u200Bb"))&&!linkAllowed(QString::fromUtf8("https://github.com/\u00e9t\u00e9"))&&linkAllowed("https://github.com/%C3%A9t%C3%A9"),"An address with letters that are not ASCII may have a preview");
     expect(host("https://xn--pple-43d.com/x")=="xn--pple-43d.com"&&host("https://WWW.YouTube.com/watch")=="youtube.com","The site of a link is not the name it leads to");
     LinkPreview card;card.url="https://www.youtube.com/watch?v=1";card.site="YouTube";expect(shownSite(card)=="youtube.com","A card shows the page's own words for its site in place of the name its link leads to");
     card.site="PayPal";expect(shownSite(card)=="youtube.com","A card names a site its link does not lead to");card.site="e";expect(shownSite(card)=="youtube.com","One letter passes for the name of a site");
     card.site=QString::fromUtf8("YouTub\u0435");expect(shownSite(card)=="youtube.com","A look-alike letter passes in the name of a site");card.site.clear();expect(shownSite(card)=="youtube.com","A card without a site's name shows none");
     card.url="https://arxiv.org/abs/1";card.site="arXiv.org";expect(shownSite(card)=="arxiv.org","A card shows the sender's writing of a site's name, not the name worked out from the link");
     // A preview signed by a hostile member: whatever it says of its site, even words found inside the address, the
     // card of the reader names the site the link really leads to.
     {LinkPreview forged;forged.url="https://paypal.com.evil.example/login";forged.title="Log in to your account";forged.site="PayPal";
      const auto back=decode(encode(forged));expect(back&&shownSite(*back)=="paypal.com.evil.example","A signed preview makes its card name another site than the one its link leads to");
      forged.site="paypal.com";const auto again=decode(encode(forged));expect(again&&shownSite(*again)=="paypal.com.evil.example","A signed preview that names a site by its address replaces the real one on the card");}
     const QString forged=chatPreviewMark()+QString::fromLatin1(QByteArray("{\"u\":\"https://\xd0\xb0pple.com/\",\"t\":\"A title\"}").toBase64());
     expect(!decode(forged)&&decode(chatPreviewMark()+QString::fromLatin1(QByteArray("{\"u\":\"https://apple.com/\",\"t\":\"A title\"}").toBase64())),"A preview written by hand for an address that is not ASCII is read");
     const QString unseen=chatPreviewMark()+QString::fromLatin1(QByteArray("{\"u\":\"https://apple.com/\",\"t\":\"A\xe2\x81\xa0title\"}").toBase64());expect(!decode(unseen),"A preview whose words hold characters nobody sees is read");}
    // The small picture.
    {const QByteArray big=bytesOf(drawn(1280,720),"PNG"),small=link_page::small(big);const QImage back=QImage::fromData(small,"JPEG");
     expect(!small.isEmpty()&&small.size()<=social::preview::MaxJpeg&&small.startsWith("\xff\xd8\xff")&&!back.isNull()&&back.width()<=160&&back.height()<=90&&back.width()>=90,"A page's picture is not made small enough to travel");
     const QByteArray clear=link_page::small(bytesOf(drawn(400,300,true),"PNG"));const QImage flat=QImage::fromData(clear,"JPEG");
     expect(!flat.isNull()&&qRed(flat.pixel(2,flat.height()/2))>200&&qGreen(flat.pixel(2,flat.height()/2))>200,"A picture with a clear part does not get a white ground");
     {QImage noted=drawn(640,360);noted.setColorSpace(QColorSpace(QColorSpace::AdobeRgb));noted.setText("Description",QString(6000,'x'));const QByteArray carried=bytesOf(noted,"PNG");
      const QByteArray light=link_page::small(carried);expect(carried.size()>6000&&!light.isEmpty()&&light.size()<=social::preview::MaxJpeg&&!light.contains("xxxxxxxx"),"A picture's notes or colour profile travel with a preview, or keep it from being made");}
     expect(link_page::small("not a picture at all").isEmpty()&&link_page::small({}).isEmpty()&&link_page::small(big.left(big.size()/3)).isEmpty()&&link_page::small(bytesOf(drawn(8,8),"PNG")).isEmpty(),"Bytes that are no usable picture make a picture");
     // Four kinds of picture and no other; none of more points than a screen ever shows.
     expect(!link_page::small(bytesOf(drawn(640,360),"JPEG",80)).isEmpty()&&link_page::small(bytesOf(drawn(640,360),"BMP")).isEmpty()&&link_page::small(bytesOf(drawn(640,360),"PPM")).isEmpty(),"A kind of picture pages do not use is read, or a JPEG is not");
     {QImage wide(4100,4000,QImage::Format_RGB32);wide.fill(Qt::darkCyan);QImage fine(4000,3900,QImage::Format_RGB32);fine.fill(Qt::darkCyan);
      expect(link_page::small(bytesOf(wide,"PNG")).isEmpty()&&!link_page::small(bytesOf(fine,"PNG")).isEmpty(),"A picture of too many points is read, or a large one that may be is not");}}
    // The whole way, as sites may answer.
    const QByteArray html="<head><meta property=\"og:title\" content=\"A record prime gap\"><meta property=\"og:description\" content=\"How it was found\"><meta property=\"og:site_name\" content=\"YouTube\"><meta property=\"og:image\" content=\"https://i.ytimg.com/vi/abc/hq.jpg\"></head>";
    const QByteArray picture=bytesOf(drawn(640,360),"PNG");const QString link="https://www.youtube.com/watch?v=abc",shot="https://i.ytimg.com/vi/abc/hq.jpg";
    {Sites sites;sites.answers.insert(link,page(html));sites.answers.insert(shot,image(picture));SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch(link,into(got));
     expect(fetcher.busy()&&waitFor([&]{return got.answered;})&&!fetcher.busy(),"A preview is never ready");
     expect(got.preview&&got.preview->url==link&&got.preview->title=="A record prime gap"&&got.preview->description=="How it was found"&&!got.preview->jpeg.isEmpty()&&got.preview->jpeg.size()<=social::preview::MaxJpeg,"The preview of a page is not what the page tells");
     // The page calls itself "YouTube": what is signed as the site is the name the link leads to, worked out here.
     expect(got.preview->site=="youtube.com"&&social::preview::shownSite(*got.preview)=="youtube.com","A preview is signed with the page's own name for its site");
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
     // A true picture followed by bytes that weigh nothing in it: kept when the whole is light, left when it is too heavy.
     sites.answers.insert(shot,image(picture+QByteArray(100000,'x')));Got padded;fetcher.fetch(link,into(padded));expect(waitFor([&]{return padded.answered;})&&padded.preview&&!padded.preview->jpeg.isEmpty(),"A picture followed by other bytes is not read");
     sites.answers.insert(shot,image(picture+QByteArray(int(SocialLinkFetcher::MaxPicture),'x')));Got heavy;fetcher.fetch(link,into(heavy));expect(waitFor([&]{return heavy.answered;})&&heavy.preview&&heavy.preview->jpeg.isEmpty(),"A picture far too heavy is kept");
     // What the site does not call a picture is not handed to the reader of pictures, whatever its bytes are.
     {auto named=image(picture);named.type="text/html";sites.answers.insert(shot,named);Got other;fetcher.fetch(link,into(other));expect(waitFor([&]{return other.answered;})&&other.preview&&other.preview->jpeg.isEmpty(),"Bytes a site does not call a picture are read as one");
      named.type="image/jpeg";sites.answers.insert(shot,named);Got told;fetcher.fetch(link,into(told));expect(waitFor([&]{return told.answered;})&&told.preview&&!told.preview->jpeg.isEmpty(),"A picture is refused for the name its site gives its kind");}
     // The picture's own redirections: followed to a listed site, never elsewhere.
     {const QString there="https://upload.wikimedia.org/moved.png";sites.asked.clear();sites.answers.insert(shot,moved(there));sites.answers.insert(there,image(picture));Got far;fetcher.fetch(link,into(far));
      expect(waitFor([&]{return far.answered;})&&far.preview&&!far.preview->jpeg.isEmpty()&&sites.asked==QStringList({link,shot,there}),"A picture that moved to a listed site is lost");
      sites.asked.clear();sites.answers.insert(shot,moved("https://tracker.example/p.png"));Got away;fetcher.fetch(link,into(away));
      expect(waitFor([&]{return away.answered;})&&away.preview&&away.preview->jpeg.isEmpty()&&sites.asked==QStringList({link,shot}),"A picture is followed to a site that is not listed");}
     sites.answers.insert(shot,image("not a picture"));Got broken;fetcher.fetch(link,into(broken));expect(waitFor([&]{return broken.answered;})&&broken.preview&&broken.preview->jpeg.isEmpty(),"Bytes that are no picture travel with a preview");}
    {Sites sites;sites.answers.insert(shot,image(picture));sites.answers.insert(link,page(QByteArray(int(SocialLinkFetcher::MaxPage),' ')+html));SocialLinkFetcher fetcher(sites.get());Got got;fetcher.fetch(link,into(got));
     expect(waitFor([&]{return got.answered;})&&!got.preview,"Words are read beyond the part of a page that is kept");
     sites.answers.insert(link,page(html+QByteArray(int(SocialLinkFetcher::MaxPage),' ')));Got head;fetcher.fetch(link,into(head));expect(waitFor([&]{return head.answered;})&&head.preview&&head.preview->title=="A record prime gap","A long page whose head tells everything gives no preview");}
    // A site that never answers: a few seconds at most, and what is known then is what is answered.
    {Sites sites;SocialLinkFetcher fetcher(sites.get(),250);Got got;QElapsedTimer clock;clock.start();fetcher.fetch(link,into(got));
     expect(waitFor([&]{return got.answered;},3000)&&!got.preview&&clock.elapsed()>=200,"A site that never answers keeps the member waiting, or is given up at once");
     sites.answers.insert(link,page(html));Got words;fetcher.fetch(link,into(words));expect(waitFor([&]{return words.answered;},3000)&&words.preview&&words.preview->jpeg.isEmpty(),"A picture that never comes keeps the words of the page from being sent");}
    // Two links one after the other: each gets its own preview. (The link just sent is still being read when the
    // next one is written; it used to lose its preview.)
    {Sites sites;std::function<void(LinkAnswer)> late;SocialLinkFetcher fetcher([&](QUrl url,qint64 most,std::function<void(LinkAnswer)> done){if(url.host()=="github.com"){late=std::move(done);return;}sites.get()(url,most,std::move(done));});
     sites.answers.insert(link,page(html));sites.answers.insert(shot,image(picture));Got first,second;fetcher.fetch("https://github.com/a/b",into(first));expect(!first.answered&&bool(late),"The first page was not asked");
     fetcher.fetch(link,into(second));expect(!first.answered,"A link written after another ends the reading of the first");
     expect(waitFor([&]{return second.answered;})&&second.preview&&second.preview->title=="A record prime gap"&&!first.answered&&fetcher.busy(),"The second link has no preview, or the first was given up");
     late(page("<title>The first one, late</title>"));expect(waitFor([&]{return first.answered;})&&first.preview&&first.preview->url=="https://github.com/a/b"&&first.preview->title=="The first one, late"&&!fetcher.busy(),"The first of two links lost its preview");}
    // More at once than a person writes: the oldest answers with what it has, and a late answer for it finds nobody.
    {std::function<void(LinkAnswer)> oldest;int asked=0;SocialLinkFetcher fetcher([&](QUrl,qint64,std::function<void(LinkAnswer)> done){if(asked++==0)oldest=std::move(done);});
     Got got[SocialLinkFetcher::MaxAtOnce+1];for(int n=0;n<=SocialLinkFetcher::MaxAtOnce;++n)fetcher.fetch(QString("https://github.com/%1").arg(n),into(got[n]));
     expect(got[0].answered&&!got[0].preview&&!got[1].answered&&!got[SocialLinkFetcher::MaxAtOnce].answered&&asked==SocialLinkFetcher::MaxAtOnce+1,"Requests pile up without end, or a recent one was given up");
     oldest(page("<title>Too late</title>"));for(int n=0;n<10;++n){QCoreApplication::processEvents();QThread::msleep(2);}expect(!got[0].preview,"An answer that comes after the request was given up changes it");}
    {Got got;{Sites sites;SocialLinkFetcher fetcher(sites.get());fetcher.fetch(link,into(got));}for(int n=0;n<20;++n){QCoreApplication::processEvents();QThread::msleep(2);}expect(!got.answered,"A fetcher that is gone still answers");}
    // A preview that is given up is really cut: the request still running for it is stopped, not left to run. Here
    // a site that never answers, asked in a way that says when it is cut (as the network does, by aborting).
    {int cuts=0,asked=0;const SocialLinkFetcher::Ask silent=[&](QUrl,qint64,std::function<void(LinkAnswer)>){++asked;return SocialLinkFetcher::Cut([&cuts]{++cuts;});};
     {SocialLinkFetcher fetcher(silent,150);Got got;fetcher.fetch(link,into(got));expect(asked==1&&cuts==0&&!got.answered,"A request is cut before its time is over");
      expect(waitFor([&]{return got.answered;},3000)&&!got.preview&&cuts==1,"A request whose time is over is left running");}
     expect(cuts==1,"A request that was cut is cut again when its fetcher goes");
     {SocialLinkFetcher fetcher(silent);Got one,two;fetcher.fetch(link,into(one));fetcher.fetch("https://github.com/a/b",into(two));fetcher.stop();
      expect(one.answered&&!one.preview&&two.answered&&!two.preview&&cuts==3&&!fetcher.busy(),"Previews that are stopped leave their requests running");}
     {Got got;{SocialLinkFetcher fetcher(silent);fetcher.fetch(link,into(got));}expect(!got.answered&&cuts==4,"A fetcher that goes leaves its request running, or answers");}
     // A site that has answered is not cut afterwards, and stopping keeps even the words already read from being sent.
     // (The page answers at once; its picture never does. A cut of the page's request would count a hundred.)
     {int late=0;bool picturing=false;const SocialLinkFetcher::Ask words=[&](QUrl url,qint64,std::function<void(LinkAnswer)> done){
        if(url.host()=="i.ytimg.com"){picturing=true;return SocialLinkFetcher::Cut([&late]{++late;});}
        done(page(html));return SocialLinkFetcher::Cut([&late]{late+=100;});};
      SocialLinkFetcher fetcher(words);Got got;fetcher.fetch(link,into(got));expect(waitFor([&]{return picturing;})&&!got.answered&&late==0,"The picture of a page whose words were read is not asked");
      fetcher.stop();expect(got.answered&&!got.preview&&late==1&&!fetcher.busy(),"Stopping sends a half-made preview, cuts a page that had answered, or leaves the picture's request running");}}
    std::printf("social link: %d checks passed\n",checks);return 0;
}
