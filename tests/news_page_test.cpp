// An announcement from the keyboard to Home: the real News page in the web component, its host, the feed of Home and the
// real Home page.  pgn-news-page-test <folder for the pictures>
#include "app/home_feed.h"
#include "ui/social_news_widget.h"

#include <QApplication>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>
#ifdef Q_OS_WIN
#include "ui/audit3d/audit_native_surface.h"
#else
#include "ui/audit3d/audit_linux_surface.h"
#endif

using namespace pgn;

static void wait(int ms)
{
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < ms) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(4);
    }
}

static QString js(ui::LocalPage* page, const QString& script)
{
    auto* web = static_cast<audit3d::Surface*>(page->focusProxy());
    QString said;
    bool done = false;
#ifdef Q_OS_WIN
    web->evaluate(script, [&](QString value) { said = std::move(value); done = true; });
#else
    web->page()->runJavaScript(script, [&](const QVariant& value) { said = value.toString(); done = true; });
#endif
    for (int i = 0; i < 400 && !done; ++i) wait(5);
    return said;
}

int main(int argc, char** argv)
{
#ifndef Q_OS_WIN
    audit3d::registerAuditAssetScheme();
    QApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
#endif
    QApplication app(argc, argv);
    QApplication::setApplicationName("pgn-news-page-test");
    int failures = 0;
    const auto check = [&](bool good, const char* why) { if (!good) ++failures; std::cout << (good ? "ok      " : "FAILED  ") << why << "\n"; };

    QTemporaryDir temp;
    const social::Identity me{QString(64, 'a'), "0014" + QString(64, 'b')};
    social::news::View network{3, true, {}, {}};
    QVector<social::news::Request> asked;
    social::Services services;
    services.readNews = [&](const social::Identity&) { return network; };
    // The network answers a little later, as it does.
    services.writeNews = [&](social::Identity who, social::news::Request request, std::function<void(QString)> done) {
        asked.append(request);
        QTimer::singleShot(150, &app, [&, who, request, done] {
            auto content = request.content;
            const auto now = QDateTime::currentMSecsSinceEpoch();
            if (!content.start) content.start = now;
            if (request.action == social::news::Action::Publish && !content.valid()) return done("refused");
            for (auto& row : network.rows) if (row.id == request.id) {
                if (request.action == social::news::Action::Remove) row.removed = true;
                else row.content = content;
                ++row.revision;
                return done({});
            }
            social::news::Row row;
            row.id = request.id;
            row.proof = QString(64, 'c');
            row.author = who.subject;
            row.name = "Wizz";
            row.content = content;
            row.published = now;
            row.rank = 3;
            network.rows.prepend(row);
            done({});
        });
    };
    services.refreshNews = [](const social::Identity&, std::function<void(QString)> done) { done({}); };

    QWidget window(nullptr, Qt::Tool | Qt::FramelessWindowHint);
    window.setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_WIN
    window.setGeometry(-6000, 0, 1376, 1700);
#else
    window.setGeometry(0, 0, 1376, 1700);
#endif
    social::DraftStore store(temp.path() + "/drafts.json");
    ui::SocialNewsWidget news(store, services, &window);
    auto* editor = ui::webPage("news.html");
    news.setPage(editor);
    news.setIdentity(me);
    news.setGeometry(0, 0, 1376, 830);
    auto* home = ui::webPage("home.html");
    home->setParent(&window);
    home->setGeometry(0, 840, 1376, 860);
    app::HomeFeed feed;
    bool homeReady = false;
    const auto live = [&] {
        QVector<social::news::Row> rows;
        const auto now = QDateTime::currentMSecsSinceEpoch();
        for (const auto& row : network.rows) if (row.active(now)) rows.append(row);
        feed.setNews(rows);
        auto packet = feed.packet(QDateTime::currentDateTimeUtc());
        packet["read"] = true; // Home draws nothing before the chain has answered
        if (homeReady) home->present(packet);
    };
    home->onReady = [&] { homeReady = true; live(); };
    window.show();
    news.show();
    home->show();
    home->start();
    for (int i = 0; i < 500 && (!homeReady || js(editor, "document.body.classList.contains('known')") != "true"); ++i) wait(20);
    check(homeReady && news.property("pgn_news_error").isNull(), "both pages are ready");
    wait(400);
    check(js(home, "document.body.innerText.includes('Beta 149 is ready')") == "false", "Home shows no announcement yet");

    js(editor, "(()=>{const t=document.querySelector('#headline');t.focus();return document.execCommand('insertText',false,'Beta 149 is ready.')})()");
    wait(200);
    check(js(editor, "document.querySelector('#headline').value") .contains("Beta 149 is ready."), "the text is typed");
    check(js(editor, "document.querySelector('#publish').disabled") == "false", "Publish is offered");
    js(editor, "document.querySelector('#publish').click()");
    wait(300);
    check(js(editor, "!!document.querySelector('#confirm')") == "true" && asked.isEmpty(), "a confirmation is asked before anything leaves");
    js(editor, "document.querySelector('#confirm').click();document.querySelector('#confirm').click()");
    wait(900);
    check(asked.size() == 1 && asked[0].content.start == 0 && asked[0].content.text == "Beta 149 is ready.", "one request, even with two clicks");
    check(js(editor, "document.querySelector('#headline').value") == "\"\"" || js(editor, "document.querySelector('#headline').value").isEmpty(), "the form is free again");
    check(js(editor, "document.querySelector('#list').innerText").contains("Beta 149 is ready."), "the history shows it");
    live();
    wait(600);
    check(js(home, "document.body.innerText.includes('Beta 149 is ready.')") == "true", "Home shows the announcement");
    if (argc > 1) {
#ifdef Q_OS_WIN
        for (auto* page : {editor, home}) {
            bool saved = false;
            static_cast<audit3d::Surface*>(page->focusProxy())->capture(QString::fromLocal8Bit(argv[1]) + (page == home ? "/news-home.png" : "/news-page.png"), [&](bool) { saved = true; });
            for (int i = 0; i < 400 && !saved; ++i) wait(5);
        }
#else
        for (auto* page : {editor, home}) page->grab().save(QString::fromLocal8Bit(argv[1]) + (page == home ? "/news-home.png" : "/news-page.png"));
#endif
    }
    network.rows.first().removed = true;
    news.refreshFromService();
    live();
    wait(600);
    check(js(home, "document.body.innerText.includes('Beta 149 is ready.')") == "false", "a removed announcement leaves Home");
    std::cout << (failures ? "NOT GOOD\n" : "ALL GOOD\n");
    return failures ? 1 : 0;
}
