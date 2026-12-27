// 16A, 17A and 19A on the real rail and the real tables. Invented packets: nothing mines, nothing is read from a network.
#include "motion_bench.h"
#include "gallery/mining_rail_fixture.h"
#include "ui/render/gap_field.h"
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QVBoxLayout>

using namespace bench;
using namespace pgn::ui;
using namespace gallery::fixtures;

// The field is worked out column by column: the image is the one a painter gives for the same edges.
void field(double ratio)
{
    GapField field;
    for (int i = 0; i <= GapField::Segments; ++i) {
        const double u = double(i) / GapField::Segments, half = (6 + 9 * std::exp(-std::pow((u - .5) / .1, 2))) * std::pow(std::sin(u * 3.14159265), .55);
        field.top[i] = {16 + 1376 * u, 40 - half + std::sin(u * 16)};
        field.bottom[i] = {16 + 1376 * u, 40 + half + std::sin(u * 16)};
    }
    field.top.back() = field.bottom.back(); field.top.front() = field.bottom.front();
    field.mist = {{{0, QColor(5, 25, 29, 25)}, {.48, QColor(7, 53, 58, 140)}, {.85, QColor(9, 47, 51, 115)}, {1, QColor(5, 25, 29, 25)}}};
    field.wide = QColor(105, 239, 197, 12); field.thin = QColor(105, 239, 197, 90);
    const auto blank = [&] {
        QImage image(qCeil(1410 * ratio), qCeil(88 * ratio), QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(ratio); image.fill(Qt::transparent);
        return image;
    };
    QImage columns = blank(), painted = blank();
    field.draw(columns);
    {
        QPainter painter(&painted);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath path(field.top.front());
        for (const auto& at : field.top) path.lineTo(at);
        for (auto at = field.bottom.crbegin(); at != field.bottom.crend(); ++at) path.lineTo(*at);
        path.closeSubpath();
        QLinearGradient mist(16, 0, 1392, 0);
        for (const auto& stop : field.mist) mist.setColorAt(stop.at, stop.color);
        painter.setPen(QPen(field.wide, field.wideWidth)); painter.drawPath(path);
        painter.setBrush(mist); painter.setPen(QPen(field.thin, field.thinWidth)); painter.drawPath(path);
    }
    int worst = 0, apart = 0;
    // As they are kept, opacity included.
    for (int y = 0; y < columns.height(); ++y) {
        const auto* a = columns.constScanLine(y); const auto* b = painted.constScanLine(y);
        for (int i = 0; i < columns.width() * 4; i += 4) {
            int here = 0;
            for (int part = 0; part < 4; ++part) here = std::max(here, std::abs(int(a[i + part]) - int(b[i + part])));
            worst = std::max(worst, here); apart += here > 6;
        }
    }
    std::cout << "the field at " << ratio << ": at most " << worst << " levels from the painter's, " << apart << " pixels above 6" << std::endl;
    check(worst <= 24 && apart <= 120, "the field is no longer the one a painter draws");
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new Quiet);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir home;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    for (const double ratio : {1., 1.25, 1.5, 2.}) field(ratio);
    QWidget page;
    page.setStyleSheet("QWidget{background:#02131a;color:#e7fff7} QTableWidget{alternate-background-color:#04191f}");
    auto* box = new QVBoxLayout(&page);
    auto* canvas = new QWidget(&page);
    canvas->setFixedHeight(120);
    box->addWidget(canvas);
    const auto fixture = miningRail(page, canvas, *box, home.path());
    auto* rail = fixture.rail;
    page.resize(1280, 760);
    canvas->setProperty("pgn_card_layout", QJsonArray{QJsonObject{{"id", "GPU-fixture"}, {"visible", true}, {"rect", QJsonArray{500, 5, 260, 100}}}});

    QJsonArray best = railBest(), recent = best;
    int positions = 700;
    const auto frame = [&] { return railPacket(best, recent, positions); };
    const auto send = [&](const QJsonObject& packet) { fixture.present(packet); };
    std::function<void(QJsonObject, QString)> answer;
    QJsonArray asked;
    rail->bindAuditLookup([&](const QJsonArray& requests, auto done) { asked = requests; answer = done; });
    int stage = 0;
    rail->bindTicketLookup([&](const QString& id, auto done) { done(railReport(id, stage), {}); });
    page.show();
    pass(60);
    best.insert(0, railPair(1300, "28.60", 1)); recent.prepend(best.first());
    send(frame());
    pass(300);
    const auto sheetOf = [&] { return static_cast<GoldFound*>(page.findChild<QWidget*>("pgn-gold-found")); };
    check(!sheetOf(), "a Gold of the first reading was announced");

    // 17A. The verdicts: the first answer is what was already there, the next one is news.
    const auto strip = [&](bool keep = true) { const auto all = shot(rail); if (keep) shots.append(all.copy(0, 62, all.width(), 50)); return all; };
    for (int i = 0; i < 40 && !answer; ++i) pass(50);
    check(bool(answer), "the rail asked for no verdict");
    if (!answer) return 1;
    std::exchange(answer, {})(railVerdicts("committed", "committed"), {});
    pass(300); strip();
    for (int i = 0; i < 160 && !answer; ++i) pass(50);
    if (answer) std::exchange(answer, {})(railVerdicts("passed", "committed"), {});
    pass(120); strip();
    pass(160); strip();
    pass(800); strip();
    const auto cursor = [&] { return rail->property("pgn_ticket_track").toJsonObject().value("cursor_x").toDouble(); };
    const double before = cursor();
    positions = 1200; send(frame());
    pass(40);
    check(cursor() > before + 50, "the measurement itself was delayed");
    strip(); pass(120); strip(); pass(400); strip();
    sheet("17A");

    // 16A. A Gold found by this computer.
    best.insert(0, railPair(1322, "28.455", 5)); best.removeAt(1); best.insert(0, railPair(1300, "28.60", 1));
    recent.prepend(railPair(1322, "28.455", 5));
    send(frame());
    auto* gold = sheetOf();
    check(gold && gold->clock().moving(), "a Gold was not announced");
    if (!gold) return 1;
    check(gold->words() == "Gold found · gap 1322 · merit 28.455", "wrong words: " + gold->words());
    send(frame());
    check(gold->words().startsWith("Gold found"), "the same Gold was counted twice");
    for (const int at : {500, 1300, 2300, 3100, 3700}) { gold->clock().hold(at); pass(40); shot(&page, true); }
    gold->clock().finish();
    pass(40);
    sheet("16A");
    // Two at once: one gesture.
    best.insert(0, railPair(1340, "28.80", 6)); best.insert(0, railPair(1350, "29.05", 7));
    recent.prepend(railPair(1340, "28.80", 6)); recent.prepend(railPair(1350, "29.05", 7));
    Paints paints(gold), scene(page.findChild<QWidget*>("pgn-card-gap-flow")), tracks(rail);
    send(frame());
    check(gold->words() == "2 Golds found · best gap 1350 · merit 29.050", "wrong words: " + gold->words());
    pass(4700);
    std::cout << "16A one image " << paints.mean() << " ms (worst " << paints.worst / 1e6 << "), " << paints.count + paints.whole << " images" << std::endl;
    std::cout << "    the flow of the rail " << (scene.total + scene.wide) / 1e6 / std::max(1, scene.count + scene.whole) << " ms, the rail "
              << (tracks.total + tracks.wide) / 1e6 / std::max(1, tracks.count + tracks.whole) << " ms" << std::endl;
    check(!gold->isVisible(), "the sheet of the Gold stayed");
    Quiet::on = true;
    best.insert(0, railPair(1360, "29.2", 8)); recent.prepend(best.first());
    send(frame());
    check(!gold->clock().moving(), "a Gold moved although animations are off");
    Quiet::on = false;

    // 19A. The report: ready, in a block, audited.
    const auto end = [&] { const auto all = shot(&page); shots.append(all.copy(all.width() - 460, rail->y() - 6, 460, 100)); };
    end();
    auto ready = frame();
    ready.insert("phase", "Report ready");
    send(ready);
    pass(700); end();
    stage = 1;
    pass(2100); end();
    stage = 2;
    for (int i = 0; i < 80 && !rail->property("pgn_ticket_landing_audited").toBool(); ++i) pass(50);
    pass(230); end(); pass(500); end(); pass(1500); end(); pass(1300); end();
    sheet("19A");
    pass(9000);  // the last finds leave the rail
    Paints rest(rail), over(page.findChild<QWidget*>("pgn-card-gap-flow"));
    pass(1000);
    std::cout << "at rest: rail " << rest.count + rest.whole << ", flow " << over.count + over.whole << " paintings in a second" << std::endl;
    // What flies over the rail asks for its strip alone, which is kept drawn: the same image as the whole rail gives.
    const auto part = [&](const QRegion& region) {
        QImage image(rail->size(), QImage::Format_RGB32);
        image.fill(QColor("#02131a"));
        rail->render(&image, {}, region);
        return image.copy(0, 0, rail->width(), 88);
    };
    const auto whole = part(rail->rect()), kept = part(QRect(0, 0, rail->width(), 88)), again = part(QRect(0, 0, rail->width(), 88));
    int apart = 0;
    for (int y = 0; y < whole.height(); ++y)
        for (int x = 0; x < whole.width(); ++x) {
            const QColor a = whole.pixelColor(x, y), b = kept.pixelColor(x, y);
            apart = std::max({apart, std::abs(a.red() - b.red()), std::abs(a.green() - b.green()), std::abs(a.blue() - b.blue())});
        }
    check(apart <= 2 && kept == again, QString("the kept strip is %1 levels away from the rail").arg(apart));
    std::cout << (failed ? "FAILED" : "PASS") << " mining rail motion" << std::endl;
    return failed ? 1 : 0;
}
