// The movements of Social (Alex, 24 Dec 2026: 43A messages, 44A reactions, 45A ranking) in the real page with trial
// data. Usage: social_motion_test [folder for the pictures]
#include "screen_bench.h"
#include "ui/social_chat_list.h"
#include "ui/social_leaderboard_table.h"
#include "ui/social_view.h"
#include <QCursor>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTabWidget>
#include <QTemporaryDir>

using namespace pgn;
using namespace bench;
namespace {
const QString Me(64, 'a'), Robert(64, 'b'), Mart(64, 'c');
social::Provenance known() { return {QString(64, 'a'), "TRIAL DATA", QDateTime::currentDateTimeUtc(), true}; }
double same(const QImage& a, const QImage& b)
{
    if (a.size() != b.size()) return 0;
    qint64 equal = 0;
    for (int y = 0; y < a.height(); ++y) for (int x = 0; x < a.width(); ++x) equal += a.pixel(x, y) == b.pixel(x, y);
    return double(equal) / (qint64(a.width()) * a.height());
}
}  // namespace
int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new Quiet);
    app.setFont(QFont("Segoe UI", 10));
    QTemporaryDir temp;
    QCursor::setPos(5000, 5000);
    const auto start = QDateTime::currentDateTimeUtc().addSecs(-40000);
    QVector<social::Entry> said;
    const auto say = [&](const QString& who, const QString& name, const QString& text) {
        social::Entry e; e.id = QString("%1").arg(said.size() + 1, 64, 16, QChar('0')); e.authorId = who; e.author = name; e.body = text; e.bbcode = true;
        e.createdUtc = start.addSecs(said.size() * 400); said.append(e);
    };
    for (int n = 0; n < 9; ++n) say(n % 2 ? Robert : Mart, n % 2 ? "Robert" : "Mart", n % 2 ? "The new range looks good on my side." : "Two tickets passed overnight.");
    QVector<QPair<QString, int>> ranking{{"Robert", 412}, {"Mart", 377}, {"Alex", 375}, {"Dejan", 298}};
    std::function<void(social::SendResult)> sent;
    social::SendRequest asked;
    social::Services services;
    services.read = [&](social::ReadRequest request, social::Services::Reply reply) {
        social::Snapshot out; out.identity = request.identity; out.section = request.section; out.window = request.window; out.authenticated = true;
        out.source = "TRIAL DATA"; out.observedUtc = QDateTime::currentDateTimeUtc();
        if (request.section == social::Section::Chat) {
            out.channel = request.channel.isEmpty() ? "general" : request.channel; out.channels = QVector<social::Channel>{{"general", "general", {}}, {"other", "other", {}}};
            out.chatSend = social::SendAvailability{true, {}}; out.chatHistoryGeneration = QString(64, 'd');
            if (out.channel == "general") out.entries = said;
        } else for (const auto& [name, count] : ranking) {
            social::Miner m; m.id = QString(QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha256).toHex()); m.name = name; m.socialMemberId = m.id;
            m.validatedSearchPositions = {QString::number(count * 1000), known()}; m.ticketsReported = {QString::number(count + 5), known()};
            m.ticketsValidated = {QString::number(count), known()}; m.validatedAudits = {QString::number(count), known()}; m.lastActivityHeight = {QString("977"), known()};
            out.miners.append(m);
        }
        reply(out, {});
    };
    services.sendChat = [&](social::SendRequest request, auto done) { asked = request; sent = done; };
    ui::SocialView view(temp.path() + "/drafts.json", services);
    view.resize(1180, 620);
    view.show();
    view.setIdentity({QString(64, 'a'), Me});
    pass(400);
    auto* chat = static_cast<ui::SocialChatList*>(view.findChild<QListWidget*>("pgn-social-list-0"));
    check(chat && chat->count() == 9, "the conversation did not load");
    check(!chat->arrival(), "the first messages read moved something");
    Paints paints(chat->viewport());

    // Somebody writes: the conversation goes up, the new message comes from below.
    const auto before = shot(chat->viewport());
    say(Robert, "Robert", "Block 977 just came in.");
    view.refresh(); pass(30);
    check(chat->arrival() && chat->arrival()->moving(), "a new message moved nothing");
    chat->arrival()->hold(0); pass(20);
    check(same(shot(chat->viewport()), before) > .999, "the movement does not start from the picture before");
    for (const int ms : {90, 200}) { chat->arrival()->hold(ms); pass(20); shot(&view, QString("43A-received-%1").arg(ms)); }
    chat->arrival()->finish(); pass(30);
    const auto after = shot(chat->viewport(), "43A-received-end");
    chat->viewport()->update(); pass(60);
    check(shot(chat->viewport()) == after, "the last image is not the plain one");
    // What it costs.
    say(Mart, "Mart", "Congratulations!"); view.refresh(); paints.reset(); pass(700);
    std::cout << "43A received: " << paints.count << " paintings, " << paints.mean() << " ms each, worst " << paints.worst / 1e6 << std::endl;
    paints.reset(); pass(1000);
    check(paints.count == 0, QString("the conversation at rest was painted %1 times").arg(paints.count));
    // Twenty together: one movement.
    for (int n = 0; n < 20; ++n) say(n % 2 ? Robert : Mart, n % 2 ? "Robert" : "Mart", QString("Message %1").arg(n));
    view.refresh(); pass(30); chat->arrival()->hold(150); pass(20); shot(&view, "43A-twenty"); chat->arrival()->finish(); pass(30);
    check(chat->verticalScrollBar()->value() == chat->verticalScrollBar()->maximum(), "it does not end on the latest message");
    // One's own message leaves the field, pale; it takes its colours when the node keeps it.
    auto* draft = view.findChild<QPlainTextEdit*>("pgn-social-draft-body-0");
    draft->setPlainText("Same here, all quiet."); pass(30);
    if (auto* send = view.findChild<QPushButton*>("pgn-social-send-0"); send && send->isEnabled()) send->click(); else check(false, "Send is not available");
    pass(30);
    check(chat->arrival()->moving(), "one's own message did not rise");
    chat->arrival()->hold(180); pass(20); shot(&view, "43A-own-leaving"); chat->arrival()->finish(); pass(30); shot(&view, "43A-own-waiting");
    say(Me, "Alex", "Same here, all quiet."); said.last().createdUtc = QDateTime::currentDateTimeUtc();
    if (sent) { social::SendResult done; done.identity = asked.identity; done.channel = asked.channel; done.requestId = asked.requestId; done.outcome = social::SendOutcome::Accepted; done.messageId = said.last().id; sent(done); }
    pass(60); view.refresh(); pass(30);
    shot(&view, "43A-own-kept");
    pass(500);
    // The pointer is over the conversation: nothing slides under it.
    QCursor::setPos(chat->viewport()->mapToGlobal(QPoint(200, 100)));
    say(Robert, "Robert", "One more."); view.refresh(); pass(30);
    {
        chat->arrival()->hold(1); const auto first = shot(chat->viewport()); chat->arrival()->finish(); pass(30);
        const auto last = shot(chat->viewport());
        check(first.copy(0, 0, first.width(), first.height() - 90) == last.copy(0, 0, last.width(), last.height() - 90), "a row moved under the pointer");
    }
    QCursor::setPos(5000, 5000); pass(30);

    // Reactions.
    said[said.size() - 3].reactions = QVector<social::Reaction>{{QString::fromUtf8("👍"), "Robert", "2", false}};
    view.refresh(); pass(1000);
    said[said.size() - 3].reactions = QVector<social::Reaction>{{QString::fromUtf8("👍"), "Robert", "3", true}, {QString::fromUtf8("🎉"), "Mart", "1", false}};
    view.refresh(); pass(20);
    check(chat->reactions() && chat->reactions()->moving(), "a reaction moved nothing");
    for (const int ms : {130, 260, 380}) { chat->reactions()->hold(ms); pass(20); shot(&view, QString("44A-%1").arg(ms)); }
    chat->reactions()->finish(); pass(30);
    const auto chips = shot(chat->viewport(), "44A-end");
    chat->viewport()->update(); pass(60);
    check(shot(chat->viewport()) == chips, "a reaction does not end on its plain drawing");
    said[said.size() - 3].reactions = QVector<social::Reaction>{{QString::fromUtf8("👍"), "Robert", "4", true}, {QString::fromUtf8("🎉"), "Mart", "1", false}};
    view.refresh(); paints.reset(); pass(900);
    std::cout << "44A: " << paints.count << " paintings, " << paints.mean() << " ms each, height " << paints.last.boundingRect().height() << std::endl;
    paints.reset(); pass(1000);
    check(paints.count == 0, "a reaction went on being painted");
    // Another channel, then back: a first reading, nothing moves.
    const auto conversation = chat->count();
    Quiet::on = true; say(Robert, "Robert", "Calm."); view.refresh(); pass(60);
    check(chat->count() == conversation + 1 && !chat->arrival()->moving(), "it moved although animations are off");
    Quiet::on = false;

    // The ranking.
    auto* tabs = view.findChild<QTabWidget*>("pgn-social-sections");
    auto* table = static_cast<ui::LeaderboardTable*>(view.findChild<QTableWidget*>("pgn-social-miners"));
    tabs->setCurrentIndex(3); pass(500);
    check(table->rowCount() == 4 && !table->overtaking(), "the first ranking read moved something");
    ranking[2].second = 378; view.refresh(); pass(30);
    const auto alex = QString(QCryptographicHash::hash("Alex", QCryptographicHash::Sha256).toHex());
    check(table->overtaking() && table->overtaking()->moving() && table->placesGained(alex) == 1, "Alex passed Mart and nothing moved");
    if (table->overtaking()) {
        for (const int ms : {140, 300, 900}) { table->overtaking()->hold(ms); pass(20); shot(&view, QString("45A-%1").arg(ms)); }
        table->overtaking()->finish(); pass(30); shot(&view, "45A-end");
        check(table->placesGained(alex) == 1, "the arrow left with the movement");
        Paints rows(table->viewport());
        ranking[3].second = 380; view.refresh(); rows.reset(); pass(1800);
        std::cout << "45A: " << rows.count << " paintings, " << rows.mean() << " ms each, worst " << rows.worst / 1e6 << std::endl;
        rows.reset(); pass(1000);
        check(rows.count == 0, "the ranking at rest was painted");
        pass(8700);
        check(rows.count > 0 && table->placesGained(alex) == 0, "the arrow is still there after ten seconds");
        rows.reset(); pass(1000); check(rows.count == 0, "it was painted after the arrow left");
        ranking[1].second = 500; Quiet::on = true; view.refresh(); pass(60);
        check(!table->overtaking()->moving(), "the ranking moved although animations are off");
    }
    std::cout << (failed ? "FAILED social motion" : "PASS social motion") << std::endl;
    return failed ? 1 : 0;
}
