// The exports of the Number Lens used as a person uses them, in the real page: mouse presses, keys and the file dialog
// (Alex, 23 Dec 2026: more tests as a human; a file that is not whole must never pass for a whole one). Offscreen, on a
// made-up chain. PGN_LENS_SHOTS=<folder> keeps a picture of every step; PGN_LENS_BLOCKS and PGN_LENS_TICKETS make the
// chain long, and the longest time the window did not answer is printed.
// On Windows the page is in the browser Horizon uses, without a window.
#ifdef _WIN32
#include "number_lens_hidden_browser.h"
#else
#include "ui/number_lens_view.h"
#endif
#include "wallet/disclosed_reports.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#ifndef Q_OS_WIN
#include <QWebEngineView>
#endif

#include <cstdlib>
#include <iostream>
#include <stdexcept>

using namespace pgn;

namespace {
int number(const char* name, int usual)
{
    const auto value = qEnvironmentVariableIntValue(name);
    return value > 0 ? value : usual;
}
const int Tickets = number("PGN_LENS_TICKETS", 4500);
int Blocks = number("PGN_LENS_BLOCKS", 401);
QString genesis(64, 'a');
bool reading = false; // the lists, the pictures and the windows, instead of the exports
bool answers = true;  // whether the node answers
int fallsAt = 0;      // the node stops answering at this block
int slow = 0;         // milliseconds before each page of tickets

void require(bool ok, const QString& why)
{
    if (!ok) throw std::runtime_error(why.toStdString());
}
QString hex(int n)
{
    return QString::number(n, 16).rightJustified(64, '0');
}
QJsonObject page(int offset)
{
    QJsonArray leases, reports, audits;
    for (int i = offset; i < std::min(Tickets, offset + 100); ++i) {
        const int number = Tickets - i, height = 1 + qint64(number - 1) * Blocks / Tickets, settled = std::min(Blocks, height + number % 7);
        const auto id = hex(number), start = QString::number(1000000 + number * 1000);
        leases.append(QJsonObject{{"request", id}, {"start", start}, {"end", QString::number(1001000 + number * 1000)},
                                  {"ticket_number", QString::number(number)}, {"state", "audits_passed"}, {"settlement_height", settled}});
        reports.append(QJsonObject{{"request_id", id}, {"block", hex(height)}, {"height", height}, {"commitment_height", height}});
        audits.append(QJsonObject{{"request_id", id}, {"audited", true}});
    }
    return {{"schema", "PGN_WORK_VIEW_V1"}, {"kind", "tickets"}, {"offset", offset}, {"reports", reports}, {"audits", audits},
            {"state", QJsonObject{{"genesis", genesis}, {"bestblockhash", hex(Blocks)}, {"height", Blocks}, {"leases", leases},
                                  {"active_lease_count", Tickets}, {"range_origin", "1000000"}, {"range_limit", "9000000000"},
                                  {"ticket_width", "1000"}}}};
}
void pause(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// What the desktop is asked to open.
struct Desktop : QObject {
    Q_OBJECT
public:
    QStringList opened;
public slots:
    void open(const QUrl& url) { opened.append(url.toLocalFile()); }
};

struct Lens {
    QTemporaryDir folder, miner;
#ifdef Q_OS_WIN
    HiddenWidget* view{};
    audit3d::Surface* web{};
#else
    QWidget* view{};
    QWebEngineView* web{};
#endif
    Desktop desktop;
    int shots = 0, clicks = 0, keys = 0;

    QVariant js(const QString& code)
    {
#ifdef Q_OS_WIN
        return hidden_browser::evaluate(*web, code);
#else
        QVariant answer;
        bool answered = false;
        QEventLoop loop;
        web->page()->runJavaScript(code, [&](const QVariant& value) { answer = value; answered = true; loop.quit(); });
        if (!answered) loop.exec();
        return answer;
#endif
    }
    void wait(const QString& code, const QString& why, int most = 60000)
    {
        for (QElapsedTimer spent = [] { QElapsedTimer t; t.start(); return t; }(); !js(code).toBool(); pause(40))
            require(spent.elapsed() < most, why + " ; page: " + status());
    }
    QString status() { return js("byId('export-status').hidden?'':byId('export-status').innerText").toString(); }
    QString label(const QString& selector) { return js("document.querySelector('" + selector + "').textContent").toString(); }
    void said(const QString& start) { wait("!byId('export-status').hidden&&[...byId('export-status').children].some(l=>l.textContent.startsWith('" + start + "'))", "Not said: " + start); }

    // A picture of the page, or of the dialog in front of it.
    void shot(const QString& name, QWidget* widget = nullptr)
    {
        const auto to = qEnvironmentVariable("PGN_LENS_SHOTS");
        if (to.isEmpty()) return;
        if (!widget) pause(500);
        const auto file = QDir(to).filePath(QStringLiteral("%1-%2.png").arg(++shots, 2, 10, QChar('0')).arg(name));
#ifdef Q_OS_WIN
        if (!widget) {
            hidden_browser::answer([&](std::function<void(QString)> done) { web->capture(file, [done](bool saved) { done(saved ? "saved" : ""); }); });
            return;
        }
#endif
        (widget ? widget : view)->grab().save(file);
    }
    void press(const QPointF& at)
    {
#ifdef Q_OS_WIN
        hidden_browser::press(*web, at);
#else
        auto* target = web->focusProxy();
        for (const auto type : {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            const bool move = type == QEvent::MouseMove;
            QMouseEvent event(type, at, target->mapToGlobal(at), move ? Qt::NoButton : Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(target, &event);
        }
#endif
        ++clicks;
    }
    // A real press in the middle of what the user sees; refused when something else is in front.
    QPointF middle(const QString& selector)
    {
        const auto at = js("(()=>{const e=document.querySelector('" + selector + "');e.scrollIntoView({block:'center'});const r=e.getBoundingClientRect(),"
                           "x=r.x+r.width/2,y=r.y+r.height/2,f=document.elementFromPoint(x,y);return e===f||e.contains(f)?[x,y]:[]})()").toList();
        require(at.size() == 2, "Nothing to press at " + selector);
        return {at[0].toDouble(), at[1].toDouble()};
    }
    void click(const QString& selector) { press(middle(selector)); }
    void key(int code, Qt::KeyboardModifiers with = Qt::NoModifier, const QString& text = {}, QWidget* to = nullptr)
    {
#ifdef Q_OS_WIN
        if (!to) {
            hidden_browser::key(*web, code, with, text);
            ++keys;
            return pause(30);
        }
        auto* target = to;
#else
        auto* target = to ? to : web->focusProxy();
#endif
        for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            auto* event = new QKeyEvent(type, code, with, text);
            QCoreApplication::postEvent(target, event);
        }
        ++keys;
        pause(30);
    }
    void type(const QString& text)
    {
        for (const auto letter : text) key(letter.toUpper().unicode(), Qt::NoModifier, letter);
    }
    template <class Box> Box* box()
    {
        for (auto* widget : QApplication::topLevelWidgets())
            if (auto* found = qobject_cast<Box*>(widget); found && found->isVisible()) return found;
        return nullptr;
    }
    // Asks for a file, then reads the title of the dialog and answers from the keyboard. In: a folder typed once, then
    // remembered. The dialog holds the event loop until it closes: a timer answers it from inside.
    struct Answer {
        QString title, in, picture, file, error;
        bool accept = true, done = false;
        QString then, thenFile;  // the title of a second dialog, right after the first
    };
    Answer* expected = nullptr;
    int unexpected = 0;
    bool answering = false;
    void answer()
    {
        auto* dialog = box<QFileDialog>();
        if (!dialog || answering) return;
        answering = true;
        const bool second = expected && expected->done;
        if (!expected || (second && (expected->then.isEmpty() || !expected->thenFile.isEmpty()))) {
            ++unexpected;
            dialog->reject();
        } else try {
            auto& it = *expected;
            pause(100);
            require(dialog->windowTitle() == (second ? it.then : it.title), "The dialog says: " + dialog->windowTitle());
            auto* name = dialog->findChild<QLineEdit*>();
            const QFileInfo offered(dialog->selectedFiles().value(0));
            (second ? it.thenFile : it.file) = offered.fileName();
            if (!it.in.isEmpty() && !second) name->setText(QDir(it.in).filePath(it.file));
            else require(offered.absolutePath() == QFileInfo(folder.path()).absoluteFilePath(), "The folder of the last file is not offered: " + offered.absolutePath());
            if (!it.picture.isEmpty() && !second) shot(it.picture, dialog);
            QTimer::singleShot(400, view, [this] {  // the name exists already: the dialog asks before it replaces the file
                if (auto* asks = box<QMessageBox>()) asks->button(QMessageBox::Yes)->click();
            });
            it.done = true;
            key(it.accept ? Qt::Key_Return : Qt::Key_Escape, Qt::NoModifier, {}, it.accept ? static_cast<QWidget*>(name) : dialog);
        } catch (const std::exception& failure) {
            expected->error = QString::fromUtf8(failure.what());
            expected->done = true;
            dialog->reject();
        }
        answering = false;
    }
    QString choose(const std::function<void()>& ask, const QString& title, bool accept = true, const QString& in = {}, const QString& picture = {}, const QString& then = {})
    {
        Answer it{title, in, picture, {}, {}, accept, false, then, {}};
        expected = &it;
        ask();
        QElapsedTimer spent;
        for (spent.start(); !it.done || (it.error.isEmpty() && !then.isEmpty() && it.thenFile.isEmpty()); pause(20)) require(spent.elapsed() < 90000, "No dialog asks where to save ; page: " + status());
        for (int i = 0; i < 100 && box<QFileDialog>(); ++i) pause(20);
        expected = nullptr;
        require(it.error.isEmpty(), it.error);
        require(!box<QFileDialog>(), "The dialog did not close");
        return it.file;
    }
    // What the file explorer was asked to show; on Windows a program that opens no window stands in for it.
    bool folderShown(const QString& file)
    {
#ifdef Q_OS_WIN
        const auto want = "explorer.exe " + ui::number_lens::explorerSelect(QDir::toNativeSeparators(folder.filePath(file)));
        for (int i = 0; i < 100; ++i, pause(50)) {
            QFile asked(QCoreApplication::applicationDirPath() + "/explorer.exe.asked.txt");
            if (asked.open(QIODevice::ReadOnly) && QString::fromUtf8(asked.readAll()).simplified() == want.simplified()) return true;  // Qt puts two spaces after the program
        }
        return false;
#else
        return desktop.opened.size() == 2 && desktop.opened.last() == QFileInfo(folder.path()).absoluteFilePath();
#endif
    }
    QList<QByteArray> lines(const QString& name)
    {
        QFile file(folder.filePath(name));
        auto all = file.open(QIODevice::ReadOnly) ? file.readAll().split('\n') : QList<QByteArray>{};
        if (!all.isEmpty() && all.last().isEmpty()) all.removeLast();
        return all;
    }
    void see(const QString& id) { js("location.hash='#" + id + "'"); wait("!document.getElementById('native-" + id + "').hidden", "The view did not open: " + id); }
};

// What a reader does with a long list, a picture and the window of a chart.
void readPages(Lens& lens)
{
    const auto text = [&](const QString& code) { return lens.js(code).toString(); };
    std::cout << "A list of any length" << std::endl;
    const auto most = lens.js("(()=>{const s=window.pgnScience.store.chain,[t,g]=[...s.byTicket].reduce((a,b)=>b[1].length>a[1].length?b:a);window.busy=t;return g.length})()").toInt();
    lens.see("ticket-microscope");
    lens.js("byId('micro-number').value=busy;byId('micro-number').dispatchEvent(new Event('change',{bubbles:true}));const o=[...byId('micro-ticket').options].find(o=>o.value==busy);if(o){byId('micro-ticket').value=busy;byId('micro-ticket').dispatchEvent(new Event('change',{bubbles:true}))}");
    lens.wait(QStringLiteral("document.querySelector('#native-ticket-microscope .tokens strong').textContent===window.pgnNumber.format(%1)").arg(most), "The ticket with the most gaps is not shown");
    // The list has its own sheet, on the right of the page.
    lens.js("[...document.querySelectorAll('[data-sheet]')].find(b=>b.offsetWidth&&b.textContent==='Gaps of this range').click()");
    pause(400);
    const QString list = "document.querySelector('#native-ticket-microscope .table-scroll table')";
    require(most > 1000, "The made-up ticket is too short for this test");
    const int first = lens.js(list + ".querySelectorAll('tr[data-lower]').length").toInt();
    require(first >= 100 && first <= 400, QStringLiteral("%1 lines are written for a list of %2").arg(first).arg(most));
    const auto height = lens.js(list + ".offsetHeight").toDouble(), row = lens.js(list + ".querySelector('tr[data-lower]').offsetHeight").toDouble();
    require(std::abs(height - row * (most + 1)) < row * 3, QStringLiteral("The scroll bar does not have the length of the whole list: %1 for %2 lines of %3").arg(height).arg(most).arg(row));
    lens.shot("long-list");
    for (const double part : {0.5, 1.0, 0.2}) {
        lens.js(QStringLiteral("(()=>{let b=%1.parentElement;while(b!==document.scrollingElement&&!(b.scrollHeight>b.clientHeight+1&&/auto|scroll/.test(getComputedStyle(b).overflowY)))b=b.parentElement||document.scrollingElement;window.scroller=b;b.scrollTop=(b.scrollHeight-b.clientHeight)*%2})()").arg(list).arg(part));
        pause(400);
        require(lens.js("(()=>{const root=scroller===document.scrollingElement,b=root?{top:0,bottom:innerHeight}:scroller.getBoundingClientRect();return [..." + list + ".querySelectorAll('tr[data-lower]')].filter(r=>{const y=r.getBoundingClientRect();return y.bottom>b.top&&y.top<b.bottom}).length})()").toInt() >= 5, "The list is empty where the reader is");
        require(lens.js(list + ".querySelectorAll('tr[data-lower]').length").toInt() <= 400, "The lines left behind stay in the page");
        if (part == 1.0) {
            require(text("[..." + list + ".querySelectorAll('tr[data-lower]')].at(-1).cells[0].textContent") == text(QStringLiteral("window.pgnNumber.format(%1)").arg(most)), "The last line is not the last gap");
            lens.shot("long-list-end");
        }
    }
    lens.see("workbench-live");
    lens.wait("byId('workbench-rows').children.length>0", "The Workbench is empty");
    require(lens.js("byId('workbench-rows').closest('table').tBodies.length").toInt() == (lens.js("window.pgnScience.store.chain.gaps.length").toInt() + 99) / 100, "The Workbench does not hold every gap");

    std::cout << "Every picture, enlarged" << std::endl;
    int pictures = 0;
    QStringList bare;  // the views of lists, words or canvases
    for (const auto& id : text("[...routes.keys()].join(' ')").split(' ')) {
        if (qEnvironmentVariableIsSet("PGN_LENS_QUICK")) break;
        lens.js("location.hash='#" + id + "'");
        pause(700);
        // Enlarge, at the top of the tab, gives the whole of it to the pictures of the view.
        if (!lens.js("!!byId('line-large')?.offsetWidth").toBool()) { bare << id; continue; }
        const auto seen = [&] {
            return lens.js("(()=>{const p=[...document.querySelectorAll('.pane')].find(p=>!p.hidden),s=[...p.querySelectorAll('svg')].filter(s=>s.clientWidth>=300&&s.clientHeight>=100).sort((a,b)=>b.clientWidth*b.clientHeight-a.clientWidth*a.clientHeight)[0];if(!s)return [];"
                           "const r=s.getBoundingClientRect(),v=s.dataset.lensBox?JSON.parse(s.dataset.lensBox):(s.getAttribute('viewBox')||'').split(' ').map(Number);return [r.width,r.height,v.length===4?r.width/r.height/(v[2]/v[3])-1:0,r.left,r.right-innerWidth]})()").toList();
        };
        const auto before = seen();
        if (before.size() != 5) { bare << id; continue; }
        const auto was = lens.js("scrollY").toDouble();
        lens.js("byId('line-large').click()");
        pause(300);
        const auto now = seen();
        require(lens.js("document.querySelector('.shell').classList.contains('enlarged')&&byId('line-large').textContent==='Close'").toBool() && now.size() == 5, id + ": the picture is not enlarged");
        require(std::abs(now[2].toDouble()) < 0.08 && now[3].toDouble() >= -1 && now[4].toDouble() <= 1, id + QStringLiteral(": the picture is cut or bent, %1 × %2, %3, %4, %5").arg(now[0].toDouble()).arg(now[1].toDouble()).arg(now[2].toDouble()).arg(now[3].toDouble()).arg(now[4].toDouble()));
        require(now[0].toDouble() * now[1].toDouble() >= before[0].toDouble() * before[1].toDouble() - 1, id + QStringLiteral(": the picture is smaller once enlarged, %1 × %2 then %3 × %4").arg(before[0].toDouble()).arg(before[1].toDouble()).arg(now[0].toDouble()).arg(now[1].toDouble()));
        if (id == "merit-tail" || id == "folded-territory" || id == "gap-heatmap") lens.shot("enlarged-" + id);
        lens.key(Qt::Key_Escape);
        pause(200);
        require(lens.js("!document.querySelector('.shell').classList.contains('enlarged')").toBool() && std::abs(lens.js("scrollY").toDouble() - was) < 2, id + ": Escape does not bring the page back where it was");
        ++pictures;
    }
    std::cout << "  " << pictures << " pictures; without one: " << bare.join(" ").toStdString() << std::endl;
    require(qEnvironmentVariableIsSet("PGN_LENS_QUICK") || pictures >= 24, "Pictures are missing");

    std::cout << "The window of a chart, typed" << std::endl;
    lens.see("gap-scale");
    lens.wait("byId('gap-scale-body').dataset.state==='drawn'", "The scale is not drawn");
    lens.wait("!!document.querySelector('#native-gap-scale .range input')", "The chart has no window bar");
    lens.js("document.querySelector('#native-gap-scale .range').scrollIntoView({block:'center'})");
    lens.shot("window-before");
    const auto ask = [&](const QString& from, const QString& to) {
        return text("(()=>{const b=document.querySelector('#native-gap-scale .range'),f=n=>b.querySelector('[name='+n+']');document.activeElement.blur();f('x0').value='" + from + "';f('x1').value='" + to +
                    "';b.querySelector('[data-range-apply]').click();const e=b.querySelector('.range-error'),id=b.dataset.range,w=window.pgnLensChart.window(id).x;return e.hidden?w.map(v=>v.toFixed(2)).join(' '):e.textContent})()");
    };
    require(ask("1e16", "1e20") == "16.00 20.00", "1e16 to 1e20: " + ask("1e16", "1e20"));
    lens.shot("window-1e16-1e20");
    for (const auto& [from, to] : QList<QPair<QString, QString>>{{"10^17", "2.5 × 10^19"}, {"100000000000000000", "2,5e19"}, {"100,000,000,000,000,000", "25 000 000 000 000 000 000"}, {"1E17", "2.5e+19"}})
        require(ask(from, to) == "17.00 19.40", from + " to " + to + " gives " + ask(from, to));
    require(ask("1e20", "1e16").contains("must be below"), "An upside-down window is accepted: " + ask("1e20", "1e16"));
    require(ask("abc", "1e20").contains("is not a number"), "A word is accepted: " + ask("abc", "1e20"));
    lens.shot("window-refused");
    require(ask("0", "1e20").contains("above zero"), "Zero is accepted: " + ask("0", "1e20"));
    require(ask("1e60", "1e61").contains("nothing to show there"), "A window without data is accepted: " + ask("1e60", "1e61"));
    require(ask("1e16", "1e20") == "16.00 20.00", "A refused window stays in the way");
}

void run(const QString& coinbase, const QString& reports)
{
    Lens lens;
    QDesktopServices::setUrlHandler("file", &lens.desktop, "open");
    ui::NumberLensSources sources;
    sources.fullNode = true;
    sources.genesis = genesis;
    sources.minerState = lens.miner.path();  // no report yet
    sources.atlas = [](const QString&, const QString&, int, ui::NumberLensReply reply) { reply({}, "absent"); };
    sources.disclosures = [](ui::NumberLensReply done, std::function<void(int, int)> progress) {
        wallet::readDisclosedReports(genesis, "full_node", [](int offset, wallet::DisclosedPageReply reply) {
            QTimer::singleShot(answers ? slow : 800, [offset, reply] {
                if (answers) reply(page(offset), {});
                else reply({}, "Connection refused");
            });
        }, std::move(done), std::move(progress));
    };
    sources.blocks.tip = [](auto reply) { if (answers) reply(Blocks, hex(Blocks), {}); else reply(0, {}, "Connection refused"); };
    sources.blocks.hashAt = [](int height, auto reply) {
        if (fallsAt && height >= fallsAt) answers = false;
        if (answers) reply(hex(height), {}); else reply({}, "Connection refused");
    };
    sources.blocks.blockAt = [coinbase](int height, auto reply) {
        QTimer::singleShot(0, [=] {
            if (fallsAt && height >= fallsAt) answers = false;
            if (answers) reply({height, hex(height), height == 1 ? genesis : hex(height - 1), coinbase}, {}); else reply({}, "Connection refused");
        });
    };
    lens.view = ui::createNumberLensViews(std::move(sources));
    require(lens.view, "The page is missing");
    lens.view->resize(1380, 860);
    lens.view->show();
#ifdef Q_OS_WIN
    lens.web = hidden_browser::surfaceOf(lens.view);
    for (QElapsedTimer spent = [] { QElapsedTimer t; t.start(); return t; }(); !hidden_browser::browser(*lens.web); pause(40))
        require(spent.elapsed() < 60000, "The browser did not start: " + lens.web->property("pgn_audit3d_error").toString());
    hidden_browser::command(*lens.web, "Emulation.setFocusEmulationEnabled", {{"enabled", true}});  // as when its window is in front
#else
    lens.web = lens.view->findChild<QWebEngineView*>();
#endif

    QTimer hand;
    QObject::connect(&hand, &QTimer::timeout, [&] { lens.answer(); });
    hand.start(30);

    // How long the window does not answer.
    QElapsedTimer beat;
    qint64 worst = 0;
    QTimer heart;
    QObject::connect(&heart, &QTimer::timeout, [&] { worst = std::max(worst, beat.restart()); });
    const auto time = [&](const char* what, const std::function<void()>& run) {
        QElapsedTimer spent;
        spent.start();
        beat.start();
        worst = 0;
        run();
        std::cout << "  " << what << ": " << spent.elapsed() << " ms, window silent " << worst << " ms at most" << std::endl;
    };
    heart.start(5);

    lens.wait("typeof byId==='function'", "The page did not open");
    time("first reading", [&] { lens.wait("window.pgnLive?.status==='ready'&&window.pgnScience.store.chain.status==='ready'", "The chain was not read", 600000); });
    const auto n = [&](int value) { return lens.js(QStringLiteral("window.pgnNumber.format(%1)").arg(value)).toString(); };
    int gaps = lens.js("window.pgnScience.store.chain.gaps.length").toInt();
    require(gaps == 5 * Blocks, "The made-up chain is not whole");
    if (reading) return readPages(lens);
    // PGN_LENS_WALK=all, or the names of some views: how long the page holds still to show each one, how many elements
    // and rows it then has, and how long it holds still in the two seconds after.
    if (const auto walk = qEnvironmentVariable("PGN_LENS_WALK"); !walk.isEmpty()) {
        const auto views = walk == "all" ? lens.js("[...routes.keys()].join(' ')").toString() : QString(walk).replace(',', ' ');
        for (const auto& id : views.split(' ')) {
            lens.js("window.took=0;(t=>{location.hash='#" + id + "';requestAnimationFrame(()=>requestAnimationFrame(()=>{window.took=performance.now()-t}))})(performance.now())");
            lens.wait("window.took>0", "The view is not shown: " + id, 120000);
            lens.js("window.held=0;(last=>{const f=()=>{const t=performance.now();window.held=Math.max(window.held,t-last);last=t;requestAnimationFrame(f)};window.walking??=(f(),1)})(performance.now())");
            pause(2000);
            std::cout << "  " << lens.js("(()=>{const p=[...document.querySelectorAll('.pane')].find(p=>!p.hidden);return [Math.round(window.took),'ms, then',Math.round(window.held),'ms |',p.id.slice(7),p.querySelectorAll('*').length,'elements',p.querySelectorAll('tr').length,'rows'].join(' ')})()").toString().toStdString() << std::endl;
        }
        return;
    }

#ifdef Q_OS_WIN
    // The same preparation of the comparisons, timed here on as many gaps: the window must not wait for it.
    if (gaps >= 50000) {
        time("comparisons with chance", [&] { lens.wait("['ready','too_few'].includes(window.pgnExtremesData?.()?.chain?.status)", "The comparisons never arrive", 600000); });
        const auto silent = worst;
        science::PublishedGapSnapshot same;
        QStringList starts;
        for (int i = 1; i <= Tickets; ++i) starts.append(QString::number(1000000 + i * 1000));
        for (int i = 0; i < gaps; ++i) {
            science::PublishedGap gap;
            gap.height = 1 + i / 5;
            gap.gap = 100 + 2 * (i % 400);
            gap.lower = QString::number(1001000 + (qint64(i) * 7919) % (qint64(Tickets) * 1000));
            same.gaps.append(gap);
        }
        QElapsedTimer spent;
        spent.start();
        const auto input = science::chainExtremeInput(same, "1000000", "1000", starts);
        const auto whole = spent.elapsed();
        std::cout << "  their preparation alone: " << whole << " ms" << std::endl;
        require(input.error.isEmpty() && (whole < 200 || silent < whole / 2), QStringLiteral("The window waits for the preparation of the comparisons: %1 ms").arg(silent));
    }
#endif
    std::cout << "1. First time, with the mouse" << std::endl;
    lens.see("source-export");
    const QString cards = "#native-source-export ", gapsCsv = cards + "[data-export=\"published-csv\"]";
    lens.wait("document.querySelector('" + gapsCsv + "').textContent==='Export all " + n(gaps) + " gaps (CSV)'&&document.querySelector('" + cards +
                  "[data-export=\"disclosures-csv\"]').textContent==='Export all " + n(Tickets) + " reports (CSV)'",
              "The buttons do not say what the file holds", 20000);
    require(lens.js("document.querySelector('" + cards + "[data-export=\"own-gaps-csv\"]').disabled").toBool(), "An export without a report can be pressed");
    lens.shot("source-export");
    lens.clicks = lens.keys = 0;
    auto file = lens.choose([&] { lens.click(gapsCsv); }, "Save " + n(gaps) + " gaps, up to block " + n(Blocks).remove(',') + " (CSV)", true, lens.folder.path(), "dialog");
    time("published gaps, CSV", [&] { lens.said("Saved " + n(gaps) + " gaps in " + file); });
    require(lens.lines(file).size() == gaps + 1, "Gaps are missing in the file");
    lens.shot("saved");
    lens.click("#export-status button:nth-of-type(1)");
    pause(200);
    require(lens.desktop.opened == QStringList{lens.folder.filePath(file)}, "Open file did not open the file");
    lens.click("#export-status button:nth-of-type(2)");
    pause(200);
    require(lens.folderShown(file), "Show in folder did not open the folder");
    std::cout << "  file saved and opened in " << lens.clicks - 1 << " clicks and " << lens.keys << " key" << std::endl;

    std::cout << "2. Every day, with the keyboard only" << std::endl;
    lens.key(Qt::Key_Escape);  // focus is on the line: it closes, and the focus is back on the key
    lens.wait("byId('export-status').hidden", "Escape does not close the line");
    lens.click("#title-source-export");
    lens.clicks = lens.keys = 0;
    for (int i = 0; i < 12 && lens.js("document.activeElement?.dataset?.export").toString() != "disclosures-csv"; ++i) lens.key(Qt::Key_Tab);
    require(lens.js("document.activeElement?.dataset?.export").toString() == "disclosures-csv", "Tab does not reach the export of the reports");
    lens.shot("keyboard-focus");
    file = lens.choose([&] { lens.key(Qt::Key_Return, Qt::NoModifier, "\r"); }, "Save " + n(Tickets) + " reports, up to block " + n(Blocks).remove(',') + " (CSV)");
    time("revealed reports, CSV", [&] { lens.said("Saved " + n(Tickets) + " reports in " + file); });
    require(lens.lines(file).size() == Tickets + 1, "Reports are missing in the file");
    lens.key(Qt::Key_Tab);
    require(lens.js("document.activeElement.textContent").toString() == "Open file", "Tab does not lead to Open file");
    lens.shot("keyboard-open");
    lens.key(Qt::Key_Return, Qt::NoModifier, "\r");
    pause(200);
    require(lens.desktop.opened.last() == lens.folder.filePath(file), "Enter does not open the file");
    lens.key(Qt::Key_Escape);
    lens.wait("byId('export-status').hidden&&document.activeElement?.dataset?.export==='disclosures-csv'", "Escape loses the place of the keyboard");
    std::cout << "  " << lens.keys << " keys, no click" << std::endl;

    std::cout << "3. Clumsy: wrong limits, double click, change of mind" << std::endl;
    lens.see("exact-records");
    lens.wait("byId('exact-records-body').dataset.state==='drawn'", "The records are not drawn");
    const QString list = "#native-exact-records [data-export=\"published-csv\"]";
    lens.click("#records-merit");
    lens.type("99");
    lens.key(Qt::Key_Tab);
    lens.wait("document.querySelector('" + list + "').disabled", "A list without a gap can be exported");
    lens.shot("records-none");
    lens.click("#records-merit");
    lens.key(Qt::Key_A, Qt::ControlModifier);
    lens.type("20");
    lens.click("#records-block-b");
    lens.type("20");
    lens.key(Qt::Key_Tab);
    lens.wait("/^Export these /.test(document.querySelector('" + list + "').textContent)", "The export ignores the filters");
    const int few = lens.js("window.pgnListed.length").toInt();
    require(few > 0 && few < gaps && lens.label(list) == "Export these " + n(few) + " gaps (CSV)", "The export does not count the filtered gaps");
    lens.shot("records-filtered");
    const auto at = lens.middle(list);
    file = lens.choose([&] { lens.press(at); lens.press(at); }, "Save " + n(few) + " listed gaps, up to block " + n(Blocks).remove(',') + " (CSV)");
    lens.said("Saved " + n(few) + " gaps in " + file);
    pause(600);
    require(!lens.unexpected, "A double click asks twice");
    const auto written = lens.lines(file);
    require(written.size() == few + 1, "The file does not hold the filtered list");
    for (int i = 0; i < few; ++i) {
        const auto want = lens.js(QStringLiteral("(g=>'\"'+g.lower+'\",\"'+g.q+'\",\"'+g.gap+'\"')(window.pgnListed[%1])").arg(i)).toString().toLatin1();
        require(written[i + 1].startsWith(want) && written[i + 1].contains("\",\"" + lens.js(QStringLiteral("window.pgnListed[%1].request").arg(i)).toByteArray() + "\""), "The file is not in the order of the list");
    }
    lens.see("workbench-live");
    lens.wait("!byId('workbench-csv').disabled&&byId('workbench-rows').children.length>0", "The Workbench is empty");
    require(lens.label("#workbench-csv") == "Export these " + n(gaps) + " gaps (CSV)", "The Workbench does not count its gaps");
    lens.shot("workbench");
    lens.choose([&] { lens.click("#workbench-csv"); }, "Save " + n(gaps) + " selected gaps, up to block " + n(Blocks).remove(',') + " (CSV)", false);
    lens.said("Export cancelled");
    lens.shot("cancelled");
    lens.click("#workbench-mlo");
    lens.key(Qt::Key_A, Qt::ControlModifier);
    lens.type("99");
    lens.key(Qt::Key_Tab);
    lens.wait("byId('workbench-csv').disabled&&!byId('workbench-way').hidden", "No way out of limits that keep nothing");
    lens.shot("workbench-none");
    lens.click("#workbench-way");
    lens.wait("!byId('workbench-csv').disabled", "The limits did not come back");

    // The screen is one block behind what Horizon holds: refused in clear words, not written as up to date.
    lens.js("window.pgnScience.store.chain.meta.height-=1;byId('workbench-q').dispatchEvent(new Event('change'))");
    lens.click("#workbench-csv");
    lens.said("Export failed: the list on screen stops at block " + n(Blocks - 1) + " and Horizon has read block " + n(Blocks) + ". Press Refresh");
    lens.shot("behind");
    lens.js("window.pgnScience.store.chain.meta.height+=1;byId('workbench-q').dispatchEvent(new Event('change'))");
    // A value changed in the page never reaches the file: said before a file is named.
    lens.js("window.pgnScience.store.chain.gaps[0].gap+=2;byId('workbench-q').dispatchEvent(new Event('change'))");
    lens.click("#workbench-csv");
    lens.said("Export failed: the list on screen is not the one Horizon holds");
    require(!lens.unexpected, "A file is named for a list that cannot be written");
    lens.js("window.pgnScience.store.chain.gaps[0].gap-=2;byId('workbench-q').dispatchEvent(new Event('change'))");
    // The views that ask Horizon about a long chain, or a long session, get their answer.
    lens.see("delays");
    lens.wait("/random orders of these values/.test(document.querySelector('#native-delays .live-view').textContent)", "The delays wait for ever for their comparison with chance");
    lens.shot("delays");
    lens.js("(()=>{const o={};for(let i=0;i<400;i++)o['verdict number '+i]={p:0.01+i/1000,worlds:999,sigmas:1};window.pgnLensChannel({channel:'extremes-made-up',status:'ready',stats:o})})()");
    lens.see("surprise-board");
    lens.click("#board-refresh");
    lens.wait("/verdicts computed in this session/.test(byId('board-banner').textContent)&&document.querySelectorAll('#board-body tbody tr').length>=400", "The verdicts of a long session are never corrected");
    lens.shot("surprise");
    lens.js("(()=>{const notes=Array.from({length:250},(_,i)=>({view:'ticket-map',title:'Finding '+i,note:'x'.repeat(2000)}));"
            "localStorage.setItem('pgn-lens-findings:" + genesis + "',JSON.stringify(notes));window.pgnLensChannel({channel:'host',genesis:'" + genesis + "',role:'full_node'})})()");
    lens.see("findings-notebook");
    file = lens.choose([&] { lens.click("#notes-export"); }, "Save 250 findings (JSON)");
    lens.said("Saved 250 findings in " + file);
    lens.shot("notebook");
    QFile notebook(lens.folder.filePath(file));
    require(notebook.open(QIODevice::ReadOnly) && QJsonDocument::fromJson(notebook.readAll()).object().value("findings").toArray().size() == 250, "The notebook is not whole");
    const auto saved = lens.js("document.querySelector('#export-status button:nth-of-type(1)').textContent").toString();
    require(saved == "Open file", "The notebook cannot be opened from its line");
    // A finding too long for one message: nothing is saved, and the line says which one to shorten.
    lens.js("(()=>{const key='pgn-lens-findings:" + genesis + "',notes=JSON.parse(localStorage.getItem(key)).slice(0,3);notes[1].note='x'.repeat(40000);localStorage.setItem(key,JSON.stringify(notes));"
            "window.pgnLensChannel({channel:'host',genesis:'" + genesis + "',role:'full_node'})})()");
    lens.click("#notes-export");
    lens.said("Finding 2, “Finding 1”, is too long to be saved. Shorten its note");
    // The same when a part is lost on its way: refused, never saved as whole.
    lens.js("lensSend('export-findings',{first:true,last:false,rows:[]});lensSend('export-findings',{first:false,last:true,count:2,rows:[{view:'ticket-map',title:'One',note:''}]})");
    lens.said("Export failed: a part of the list did not reach Horizon");
    require(!lens.unexpected, "An incomplete notebook is offered as a file");
    lens.see("surprise-board");
    lens.js("window.pgnLensChannel({channel:'spirals',centre:'1',status:'ready',schema:'PGN_NUMBER_LENS_SPIRALS_V1',primes:[],stats:{test:{p:.5,worlds:99}}});lensSend('surprise',{first:true,last:false,rows:[]});lensSend('surprise',{first:false,last:true,count:2,rows:[{key:'a',label:'a',p:0.5}]})");
    lens.wait("/were not corrected together/.test(byId('board-banner').textContent)", "Verdicts that did not all arrive are corrected, or wait for ever");
    // Asked while the tab is out of sight: answered once it is back.
    lens.view->hide();
    lens.js("lensSend('spirals',{centre:'40'});lensSend('spirals',{centre:'41'})");
    pause(800);
    require(!lens.js("Boolean(window.pgnSpiralsData()['41'])").toBool(), "A tab out of sight computes");
    lens.view->show();
    lens.wait("window.pgnSpiralsData()['41']?.status==='ready'", "A question asked out of sight is lost");
    require(!lens.js("Boolean(window.pgnSpiralsData()['40'])").toBool(), "Every question asked out of sight is answered, not the last one");
    // Export pressed, then another tab at once: the page says that a file is to be named, and it is asked at the return.
    lens.see("source-export");
    lens.view->hide();
    lens.js("document.querySelector('" + gapsCsv + "').click()");
    lens.said("Choose where to save the file");
    pause(16000);
    require(lens.status().startsWith("Choose where to save the file") && !lens.unexpected, "Out of sight, the page says what is not true: " + lens.status());
    file = lens.choose([&] { lens.view->show(); }, "Save " + n(gaps) + " gaps, up to block " + n(Blocks).remove(',') + " (CSV)");
    lens.said("Saved " + n(gaps) + " gaps in " + file);
    // Two files asked before the tab is left: both are named at the return, one after the other, and each has its line.
    lens.view->hide();
    lens.js("document.querySelector('" + cards + "[data-export=\"firsts-csv\"]').click();document.querySelector('" + gapsCsv + "').click()");
    lens.wait("byId('export-status').children.length===2", "Two files asked out of sight do not have a line each");
    file = lens.choose([&] { lens.view->show(); }, "Save the exact sieve (CSV)", true, {}, {}, "Save " + n(gaps) + " gaps, up to block " + n(Blocks).remove(',') + " (CSV)");
    lens.said("Saved " + file);
    lens.said("Saved " + n(gaps) + " gaps in ");
    lens.shot("two-files");
    lens.js("lensSend('spirals',{centre:'9e9'})");
    lens.wait("window.pgnSpiralsData()['9e9']?.status==='unavailable'", "An unknown centre waits for ever");
    // Two files saved: each line opens its own.
    lens.see("source-export");
    file = lens.choose([&] { lens.click(cards + "[data-export=\"firsts-csv\"]"); }, "Save the exact sieve (CSV)");
    lens.said("Saved " + file);
    lens.desktop.opened.clear();
    lens.click("#export-status button:nth-of-type(1)");
    lens.js("lensSend('export-open',{saved:0})");
    pause(200);
    require(lens.desktop.opened == QStringList({lens.folder.filePath(file), lens.folder.filePath(QStringLiteral("pgn-published-gaps-h%1.csv").arg(Blocks))}), "A line opens the file of another one: " + lens.desktop.opened.join(' '));

    std::cout << "4. Unforeseen: no node, a cancel, a file taken away" << std::endl;
    lens.see("source-export");
    slow = 60;
    lens.click(cards + "[data-export=\"disclosures-json\"]");
    const QString reading = "/^Reading the newest.* of /.test(byId('export-status').firstElementChild.textContent)";
    lens.wait(reading, "The progress is not shown");
    lens.shot("reading");
    // Another file asked meanwhile: the reading keeps its own line and its own Cancel.
    file = lens.choose([&] { lens.click(cards + "[data-export=\"firsts-csv\"]"); }, "Save the exact sieve (CSV)");
    lens.said("Saved " + file);
    require(lens.js(reading).toBool(), "Another file takes the line of the one being read: " + lens.status());
    lens.shot("reading-and-saved");
    lens.click("#export-status button");
    lens.said("Export cancelled: no file was written");
    slow = 0;
    lens.wait("window.pgnLive.status==='ready'", "The reading did not end");
    pause(Tickets / 100 * 60 + 500);
    require(!lens.unexpected && !QFile::exists(lens.folder.filePath(QStringLiteral("pgn-revealed-reports-h%1.json").arg(Blocks))), "A cancelled export went on");
    answers = false;
    const auto held = lens.folder.filePath(QStringLiteral("pgn-published-gaps-h%1.csv").arg(Blocks));
    require(QFile::remove(held), "No file to remove");
    lens.click(gapsCsv);
    lens.said("Export failed: the newest blocks could not be read (Connection refused)");
    require(!QFile::exists(held), "A file without the newest blocks was saved by itself");
    lens.shot("no-node");
    file = lens.choose([&] { lens.click("#export-status button"); }, "Save " + n(gaps) + " gaps, up to block " + n(Blocks).remove(',') + " (CSV)");
    lens.said("Saved " + n(gaps) + " gaps in " + file);
    require(lens.status().contains("could not be read and are not in the file") && lens.lines(file).size() == gaps + 1, "The file does not say that newer blocks are missing");
    lens.shot("no-node-saved");
    require(QFile::remove(held), "No file to remove");
    lens.click("#export-status button");
    lens.said("The file " + file + " is no longer there");
    lens.shot("file-gone");
    answers = true;
    // A file that nobody may replace, as when a spreadsheet has it open on Windows.
    const auto locked = lens.folder.filePath(QStringLiteral("pgn-revealed-reports-h%1.csv").arg(Blocks));
#ifdef Q_OS_WIN
    const auto held_open = CreateFileW(QDir::toNativeSeparators(locked).toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const auto lock = [&] { return held_open != INVALID_HANDLE_VALUE; };
    const auto unlock = [&] { CloseHandle(held_open); };
#else
    const auto lock = [&] { return !QProcess::execute("chattr", {"+i", locked}); };
    const auto unlock = [&] { QProcess::execute("chattr", {"-i", locked}); };
#endif
    if (lock()) {
        lens.choose([&] { lens.click(cards + "[data-export=\"disclosures-csv\"]"); }, "Save " + n(Tickets) + " reports, up to block " + n(Blocks).remove(',') + " (CSV)");
        lens.said("Export failed");
        const auto text = lens.status();
        lens.shot("file-locked");
        unlock();
        require(text.contains("save under another name") && !text.contains(".:") && lens.lines(QFileInfo(locked).fileName()).size() == Tickets + 1, "A locked file is not explained, or was damaged: " + text);
    } else std::cout << "  locked file: not tried here" << std::endl;

    // The node falls in the middle of a reading: what was read is shown, and a filtered list of it can leave.
    Blocks += 48;
    fallsAt = Blocks - 8;
    lens.js("lensSend('refresh-extremes',{force:true})");
    lens.wait("window.pgnScience.store.chain.gaps.length>" + QString::number(gaps), "The gaps read before the node fell are not shown");
    const int half = lens.js("window.pgnScience.store.chain.meta.height").toInt();
    gaps = lens.js("window.pgnScience.store.chain.gaps.length").toInt();
    require(half < Blocks && gaps == 5 * half, "The gaps read before the node fell are not whole");
    lens.see("workbench-live");
    lens.wait("byId('workbench-csv').textContent.includes('" + n(gaps) + "')", "The Workbench does not show the gaps read before the node fell");
    file = lens.choose([&] { lens.click("#workbench-csv"); }, "Save " + n(gaps) + " selected gaps, up to block " + n(half).remove(',') + " (CSV)");
    lens.said("Saved " + n(gaps) + " gaps in " + file);
    lens.shot("node-fell");
    fallsAt = 0;
    answers = true;
    lens.see("source-export");

    std::cout << "6. Crossing: a new block, another source, a small window" << std::endl;
    Blocks += 1;
    gaps = 5 * Blocks;
    file = lens.choose([&] { lens.click(gapsCsv); }, "Save " + n(gaps) + " gaps, up to block " + n(Blocks).remove(',') + " (CSV)");
    lens.said("Saved " + n(gaps) + " gaps in " + file);
    require(lens.lines(file).size() == gaps + 1, "The block found since the reading is not in the file");
    lens.see("workbench-live");
    lens.wait("window.pgnScience.store.chain.gaps.length===" + QString::number(gaps) + "&&byId('workbench-csv').textContent.includes('" + n(gaps) + "')", "The Workbench did not follow the new block");
    lens.js("byId('workbench-source').focus()");
    lens.key(Qt::Key_Down);
    lens.key(Qt::Key_Return, Qt::NoModifier, "\r");
    lens.wait("byId('workbench-source').value==='own'", "The keyboard does not change the source");
    lens.wait("byId('workbench-csv').disabled&&byId('workbench-rows').children.length===0", "The gaps of the chain stay on screen as this computer's");
    lens.shot("own-empty");
    require(lens.js("getComputedStyle(byId('workbench-way')).display!=='none'").toBool(), "An empty source shows no way out");
    lens.click("#workbench-way");
    lens.wait("byId('workbench-source').value==='chain'&&!byId('workbench-csv').disabled", "The way out leads nowhere");
    // The first report of this computer arrives.
    const auto entries = QDir(reports).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    const auto place = lens.miner.filePath("tickets/" + entries.value(0));
    require(QDir().mkpath(place) && QFile::copy(reports + "/" + entries.value(0) + "/network-report.json", place + "/network-report.json"), "No report to copy");
    lens.js("byId('workbench-source').value='own';byId('workbench-source').dispatchEvent(new Event('change'));lensSend('refresh-extremes',{force:true})");
    lens.wait("!byId('workbench-csv').disabled&&byId('workbench-source').value==='own'", "The report of this computer is not shown");
    const int mine = lens.js("window.pgnScience.store.own.gaps.length").toInt();
    file = lens.choose([&] { lens.click("#workbench-json"); }, "Save " + n(mine) + (mine == 1 ? " selected gap" : " selected gaps") + " (JSON)");
    lens.said("Saved " + n(mine) + " gap");
    QFile own(lens.folder.filePath(file));
    require(file.contains("your-reports") && own.open(QIODevice::ReadOnly), "The file does not say whose gaps it holds: " + file);
    const auto held_ = QJsonDocument::fromJson(own.readAll()).object();
    lens.shot("own-report");
    require(held_.value("source") == "own" && held_.value("gaps").toArray().size() == mine && held_.value("view").toString().startsWith("workbench · own"), "The JSON of the selection is not whole");
    lens.view->resize(784, 552);  // the smallest window of Horizon
    lens.see("source-export");
    file = lens.choose([&] { lens.click(cards + "[data-export=\"own-gaps-csv\"]"); }, "Save every gap of your reports (CSV)");
    lens.said("Saved " + n(mine) + " gap");
    require(lens.lines(file).size() == mine + 1, "Gaps of this computer are missing in the file");
    lens.shot("small-window");
    require(lens.js("(()=>{const r=byId('export-status').getBoundingClientRect();return r.left>=0&&r.right<=innerWidth&&r.bottom<=innerHeight})()").toBool(), "The line does not fit the small window");
    std::cout << "5. Great number: " << gaps << " gaps, " << Tickets << " reports" << std::endl;
    lens.view->resize(1380, 860);
    lens.see("workbench-live");
    lens.js("byId('workbench-source').value='chain';byId('workbench-source').dispatchEvent(new Event('change'))");
    lens.wait("!byId('workbench-csv').disabled&&byId('workbench-csv').textContent.includes('" + n(gaps) + "')", "The Workbench did not come back to the chain", 120000);
    file = lens.choose([&] { lens.click("#workbench-csv"); }, "Save " + n(gaps) + " selected gaps, up to block " + n(Blocks).remove(',') + " (CSV)");
    time("Workbench selection, CSV", [&] { lens.said("Saved " + n(gaps) + " gaps in " + file); });
    require(lens.lines(file).size() == gaps + 1, "Gaps of the selection are missing in the file");
    lens.shot("workbench-saved");
}
}

int main(int argc, char** argv)
{
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);  // never the registry
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QTemporaryDir browser;
    qputenv("WEBVIEW2_USER_DATA_FOLDER", QDir::toNativeSeparators(browser.path()).toUtf8());
    QCoreApplication::setOrganizationName("PGN");
    QCoreApplication::setApplicationName("PGN Horizon test");
    QApplication app(argc, argv);
    int result = 0;
    try {
        require(argc > 2, "A recorded block and a report are needed");
        QFile coinbase(QString::fromLocal8Bit(argv[1]));
        require(coinbase.open(QIODevice::ReadOnly), "No recorded block");
        const auto reports = QString::fromLocal8Bit(argv[2]);
        reading = argc > 3 && !qstrcmp(argv[3], "reading");
        if (reading) Blocks = 4001; // one ticket then holds as many gaps: a long list
        QFile report(reports + "/" + QDir(reports).entryList(QDir::Dirs | QDir::NoDotAndDotDot).value(0) + "/network-report.json");
        require(report.open(QIODevice::ReadOnly), "No report of this computer");
        genesis = QJsonDocument::fromJson(report.readAll()).object().value("body").toObject().value("genesis").toString();
        run(QJsonDocument::fromJson(coinbase.readAll()).object().value("coinbase_hex").toString(), reports);
        if (reading) std::cout << "PASS number lens page reading: a long list, every picture enlarged, the window typed" << std::endl;
        else std::cout << "PASS number lens page export: mouse, keyboard, filters, double click, cancel, no node, new block, empty source and small window" << std::endl;
    } catch (const std::exception& failure) {
        std::cout << "FAIL number lens page export: " << failure.what() << std::endl;
        result = 1;
    }
    std::_Exit(result);  // the embedded browser is slow to close, and nothing is left to test
}

#include "number_lens_page_export_test.moc"
