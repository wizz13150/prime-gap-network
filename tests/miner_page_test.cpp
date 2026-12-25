// The sheet of a miner as Horizon shows it: the real Social tab, filled, and its page in the web component of the system
// (WebView2 off the screen on Windows, Qt WebEngine under a virtual screen on Linux).
//   pgn-miner-page-test <folder for the pictures> <figures.json> [figures after a block.json] [width] [height]
// figures.json is what the page is given: {people, owners, gold, tip, tipTime, open}.
#include "ui/miner_page.h"
#include "ui/social_leaderboard_table.h"
#include "ui/social_view.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <iostream>
#include <QScreen>
#include <QThread>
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

// Everything the window shows, the web surface included.
static QImage picture(QWidget* window)
{
#ifndef Q_OS_WIN
    return window->screen()->grabWindow(0, window->x(), window->y(), window->width(), window->height()).toImage().convertToFormat(QImage::Format_RGB32);
#else
    const auto handle = reinterpret_cast<HWND>(window->winId());
    RECT area;
    GetClientRect(handle, &area);
    QImage image(area.right, area.bottom, QImage::Format_RGB32);
    HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), area.right, -area.bottom, 1, 32, BI_RGB};
    void* bits{};
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    auto* before = SelectObject(memory, bitmap);
    PrintWindow(handle, memory, PW_CLIENTONLY | 2 /* PW_RENDERFULLCONTENT */);
    GdiFlush();
    for (int y = 0; y < image.height(); ++y) memcpy(image.scanLine(y), static_cast<uchar*>(bits) + y * area.right * 4, area.right * 4);
    SelectObject(memory, before);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return image;
#endif
}

struct Figures {
    QVector<social::Miner> miners;
    social::MinedGolds golds;
    QString open;
    int tip{};
};

static Figures read(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto root = QJsonDocument::fromJson(file.readAll()).object();
    Figures out;
    out.open = root["open"].toString();
    out.tip = root["tip"].toInt();
    const auto text = [](const QJsonValue& value) { return value.isString() ? value.toString() : QString::number(value.toInteger()); };
    const auto counter = [&](const QJsonValue& value) {
        return value.isNull() || value.isUndefined() ? social::Counter{} : social::Counter{text(value), {QString(64, 'a'), "FIXTURE", QDateTime::currentDateTimeUtc(), true}};
    };
    for (const auto& value : root["people"].toArray()) {
        const auto row = value.toObject();
        social::Miner miner;
        miner.id = row["id"].toString();
        miner.name = row["name"].toString().startsWith("Miner ") ? QString{} : row["name"].toString();
        miner.validatedSearchPositions = counter(row["p"]);
        miner.ticketsReported = counter(row["reported"]);
        miner.ticketsValidated = counter(row["n"]);
        miner.validatedAudits = counter(row["a"]);
        miner.lastActivityHeight = counter(row["last"]);
        for (int i = 0; i < 5; ++i) miner.rosettes[i] = counter(row["m"].toArray()[i]);
        if (!miner.name.isEmpty()) {
            social::PublicIdentity identity;
            identity.operatorId = miner.id;
            identity.signingScripts = {miner.id};   // the figures name the owners by their identity
            identity.aliasesComplete = true;
            identity.provenance = {QString(64, 'a'), "FIXTURE", QDateTime::currentDateTimeUtc(), true};
            miner.publicIdentity = identity;
        }
        out.miners.append(miner);
    }
    const auto owners = root["owners"].toArray();
    int height = 0;
    for (const auto& value : root["gold"].toArray()) {
        const auto row = value.toArray();
        social::MinedGold gold{row[0].toInteger(), owners[row[1].toInt()].toString(), quint64(row[2].toInteger()), row[3].toDouble(),
            row[4].isNull() ? QString{} : text(row[4]), row[5].toInt(), QString::number(++height, 16).rightJustified(64, '0')};
        out.golds.append(gold);
        for (auto& miner : out.miners)
            if (miner.id == gold.owner && gold.gap > miner.largestRecordedGap.value.value_or("0").toULongLong()) {
                miner.largestRecordedGap = counter(row[2]);
                miner.largestGapMerit = social::RecordedGapMerit{quint64(qRound(gold.merit * 100)), gold.merit > 40};
            }
    }
    return out;
}

int main(int argc, char** argv)
{
#ifndef Q_OS_WIN
    audit3d::registerAuditAssetScheme();
    QApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
#endif
    QApplication app(argc, argv);
    QApplication::setApplicationName("pgn-miner-page-test");
    app.setFont(QFont("Segoe UI", 10));
    const auto args = app.arguments();
    if (args.size() < 3) return 2;
    const QDir out(args[1]);
    auto shown = read(args[2]);
    const int wide = args.value(4, "1420").toInt(), high = args.value(5, "1000").toInt();
    int failures = 0;
    const auto check = [&](bool good, const char* why) { if (!good) { ++failures; std::cerr << "FAILED: " << why << "\n"; } };

    QTemporaryDir temp;
    struct Asked { social::ReadRequest request; social::Services::Reply reply; };
    QVector<Asked> pending;
    social::Services services;
    services.read = [&](social::ReadRequest query, social::Services::Reply reply) { pending.append({query, std::move(reply)}); };
    services.publicNameLink = [](const social::Identity&, const QStringList&) {};
    QWidget window(nullptr, Qt::Tool | Qt::FramelessWindowHint);
    window.setAttribute(Qt::WA_ShowWithoutActivating);
    window.setStyleSheet("background:#03131a");
    ui::SocialView view(temp.path() + "/drafts.json", services, &window);
    const social::Identity me{QString(64, 'a'), "FIXTURE"};
    view.setIdentity(me);
    view.setMinerCareerReader({}, [&](const QString& hash) { std::cout << "opened block " << hash.toULongLong(nullptr, 16) << "\n"; });
    view.setMinerSheet(new ui::MinerPage, [&](int above, auto done) { done(shown.golds.mid(above)); });
#ifdef Q_OS_WIN
    window.setGeometry(-6000, 0, wide, high);
#else
    window.setGeometry(0, 0, wide, high);
#endif
    view.setGeometry(window.rect());
    window.show();
    const auto answer = [&] {
        for (int i = 0; i < pending.size(); ++i) {
            if (pending[i].request.section != social::Section::Miners) continue;
            const auto [request, reply] = pending.takeAt(i--);
            social::Snapshot data;
            data.identity = request.identity;
            data.window = request.window;
            data.authenticated = true;
            data.source = "FIXTURE";
            data.observedUtc = QDateTime::currentDateTimeUtc();
            data.section = social::Section::Miners;
            data.miners = shown.miners;
            data.largestGapSupported = true;
            data.leaderboardPeriod = social::LeaderboardPeriod{QString(64, 'c'), shown.tip, {}, qint64(shown.miners.size()), {}};
            reply(data, {});
        }
    };
    view.selectSection(social::Section::Miners);
    wait(50);
    answer();
    auto* page = view.findChild<QWidget*>("pgn-miner-page");
    auto* web = view.findChild<QWidget*>("pgn-miner-web");
    auto* table = static_cast<ui::LeaderboardTable*>(view.findChild<QTableWidget*>("pgn-social-miners"));
    QElapsedTimer clock;
    clock.start();
    while (!web->property("pgn_audit3d_ready").toBool() && clock.elapsed() < 20000 && page->property("pgn_miner_error").isNull()) wait(20);
    std::cout << "page ready after " << clock.elapsed() << " ms " << page->property("pgn_miner_error").toString().toStdString() << "\n";
    const auto rowOf = [&](const QString& id) {
        for (int row = 0; row < table->rowCount(); ++row) if (table->item(row, 0)->data(Qt::UserRole) == id) return row;
        return -1;
    };
    const auto save = [&](const char* name) { picture(&window).save(out.filePath(QString("vrai-%1-%2.png").arg(name).arg(wide))); };
    const auto js = [&](const QString& script) {
        QString said;
        bool done = false;
#ifdef Q_OS_WIN
        static_cast<audit3d::Surface*>(web)->evaluate(script, [&](QString value) { said = std::move(value); done = true; });
#else
        static_cast<audit3d::Surface*>(web)->page()->runJavaScript(script, [&](const QVariant& value) { said = value.toString(); done = true; });
#endif
        for (int i = 0; i < 300 && !done; ++i) wait(5);
        return said;
    };
    wait(200);
    save("ferme");
    check(rowOf(shown.open) >= 0, "the ranking is empty");
    clock.restart();
    table->toggleProfile(rowOf(shown.open));
    while (page->x() < 0 && clock.elapsed() < 3000) wait(2);
    std::cout << "sheet in place " << clock.elapsed() << " ms after the click\n";
    wait(150);
    save("ouverture");
    wait(900);
    save("repos");
    const auto rect = table->pageRect();
    std::cout << "sheet " << rect.width() << "x" << rect.height() << ", page " << js("document.querySelector('#page').offsetHeight").toStdString()
              << ", view " << table->viewport()->height() << "\n";
    check(rect.height() == js("Math.ceil(document.querySelector('#page').getBoundingClientRect().height)").toInt(), "the row is not as high as the sheet");
    // The wheel over the page scrolls the table; the page stays under its row and is cut at the edge.
    auto* bar = table->verticalScrollBar();
    window.resize(wide, 620);
    view.setGeometry(window.rect());
    wait(500);
    js("document.querySelector('#trend').dispatchEvent(new WheelEvent('wheel',{deltaY:140,bubbles:true,cancelable:true}))");
    wait(200);
    std::cout << "scrolled to " << bar->value() << " of " << bar->maximum() << "\n";
    check(bar->value() == qMin(140, bar->maximum()), "the wheel over the sheet does not scroll the ranking");
    save("defile");
    bar->setValue(0);
    window.resize(wide, high);
    view.setGeometry(window.rect());
    wait(400);
    save("retour");
    check(picture(&window) == QImage(out.filePath(QString("vrai-repos-%1.png").arg(wide))).convertToFormat(QImage::Format_RGB32), "the sheet does not come back as it was");
    js("(()=>{const c=document.querySelector('#compare');c.value=c.options[1].value;c.dispatchEvent(new Event('change',{bubbles:true}));document.activeElement.blur()})()");
    wait(400);
    save("compare");
    js("document.querySelector('#endCompare').click();document.activeElement.blur()");
    for (const char* name : {"b" , "work", "all"}) {
        js(QString("document.querySelector('%1').click()").arg(*name == 'b' ? "#side .recentLine[data-info]" : QString("[data-info=%1]").arg(name)));
        wait(700);
        save((QByteArray("dialogue-") + name).constData());
        check(page->geometry() == view.rect(), "a dialog does not cover the tab");
        js("document.querySelector('[data-close]').click();document.activeElement.blur()");
        wait(250);
        check(page->geometry() != view.rect() && page->x() >= 0, "the end of a dialog does not give the tab back");
    }
    save("apres-dialogue");
    if (args.size() > 3 && QFile::exists(args[3])) {
        shown = read(args[3]);
        view.refresh();
        wait(20);
        answer();
        view.readCareer();
        for (const int at : {120, 300, 700}) { wait(at == 120 ? 120 : at == 300 ? 180 : 400); save(QString("bloc%1").arg(at).toUtf8().constData()); }
        wait(2000);
        save("apres-bloc");
    }
    if (rowOf(shown.miners[1].id) >= 0) {
        clock.restart();
        table->toggleProfile(rowOf(shown.miners[1].id));
        wait(700);
        save("autre");
    }
    js("document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}))");
    wait(200);
    check(table->expandedOperator().isEmpty() && page->x() < 0, "Escape does not close the sheet");
    save("referme");
    std::cout << (failures ? "RED " : "green ") << failures << "\n";
    return failures ? 1 : 0;
}
