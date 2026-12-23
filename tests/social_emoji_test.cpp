// The emoji of the chat (Alex, 23 Dec 2026): the pictures inside the program, what is recognised in a text, PGN's own
// collection, the pictures placed in a message, the picker arranged as Discord's, and the insertion in the message box.
//
//   pgn-social-emoji-test            runs the checks
//   pgn-social-emoji-test <folder>   also saves pictures of the picker, of the collection and of messages in <folder>
#include "ui/social_compose_edit.h"
#include "ui/social_dark.h"
#include "ui/social_emoji.h"
#include "ui/social_emoji_picker.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QDir>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <cstdio>
#include <cstdlib>

using namespace pgn::ui;
namespace {
int checks = 0;
void expect(bool good, const char* why)
{
    ++checks;
    if (!good) { std::fprintf(stderr, "FAILED after %d checks: %s\n", checks, why); std::fflush(stderr); std::exit(1); }
}
QString utf8(const char* text) { return QString::fromUtf8(text); }
bool drawn(const QImage& image)
{
    if (image.isNull()) return false;
    for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) if (qAlpha(image.pixel(x, y)) > 40) return true;
    return false;
}
// The widths of the pictures of a document, in the order of the text.
QVector<int> pictures(const QTextDocument& document)
{
    QVector<int> out;
    for (auto block = document.begin(); block.isValid(); block = block.next())
        for (auto i = block.begin(); !i.atEnd(); ++i) {
            const auto fragment = i.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            for (int n = 0; n < fragment.length(); ++n) out.append(int(fragment.charFormat().toImageFormat().width()));
        }
    return out;
}
int placed(QTextDocument& document, const QString& text)
{
    document.setPlainText(text);
    return SocialEmojiInDocument(document, 20, 44, 30);
}
void click(QWidget* widget, QPoint at)
{
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(at), QPointF(widget->mapToGlobal(at)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(at), QPointF(widget->mapToGlobal(at)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &release);
    QApplication::processEvents();
}
QImage sheet(const QTextDocument& document, int width)
{
    QImage out(width, int(document.size().height()) + 24, QImage::Format_ARGB32_Premultiplied);
    out.fill(SocialDark::color(SocialDark::Base));
    QPainter painter(&out);
    painter.translate(12, 12);
    QAbstractTextDocumentLayout::PaintContext context;
    context.palette.setColor(QPalette::Text, SocialDark::color(SocialDark::Text));
    document.documentLayout()->draw(&painter, context);
    return out;
}
} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("PGN-trial");
    QCoreApplication::setApplicationName("social-emoji-test");
    // What is remembered goes to a folder of this trial, not to this computer's own settings.
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

    // ---- The pictures inside the program ----
    const auto& emoji = SocialEmoji::shared();
    expect(!emoji.empty(), "the pictures are inside the program");
    expect(emoji.all().size() >= 1900, "about 1,900 standard emoji, without the skin tones");
    expect(emoji.groups().size() == 9, "the nine groups of Unicode");
    expect(emoji.all().first().text == utf8("\U0001F600") && emoji.all().first().name == "grinning face", "the first is the grinning face");
    int broken = 0;
    for (int i = 0; i < emoji.all().size(); ++i) if (emoji.image(i, 20).size() != QSize(20, 20)) ++broken;
    expect(broken == 0, "every picture of the pack is read");
    expect(drawn(emoji.image(0, 44)), "a picture is drawn at the size asked for");
    expect(emoji.image(-1, 20).isNull() && emoji.image(int(emoji.all().size()), 20).isNull() && emoji.image(0, 0).isNull(), "nothing for what does not exist");
    expect(SocialEmoji::code("grinning face") == ":grinning_face:" && SocialEmoji::code("flag: France") == ":flag_france:", "the name as it is shown");
    {   // A pack that is cut short or is something else leaves the chat without pictures, and nothing else.
        SocialEmoji other;
        other.load(QByteArray("PGNEMOJI1\n\x10\x00\x00\x00{", 15));
        expect(other.empty() && other.find(utf8("\U0001F600")).isEmpty(), "a pack cut short is refused");
        other.load(QByteArray("something else"));
        expect(other.empty(), "something else than a pack is refused");
    }

    // ---- What is recognised in a text ----
    {
        const auto one = emoji.find(utf8("hello \U0001F600 world"));
        expect(one.size() == 1 && one[0].start == 6 && one[0].length == 2 && emoji.all()[one[0].index].name == "grinning face", "an emoji inside a sentence");
        const auto tone = emoji.find(utf8("\U0001F44D\U0001F3FD"));
        expect(tone.size() == 1 && tone[0].start == 0 && tone[0].length == 4 && emoji.all()[tone[0].index].name == "thumbs up", "a skin tone is part of its emoji");
        const auto joined = emoji.find(utf8("\U0001F469\U0001F3FD\u200D\U0001F4BB!"));
        expect(joined.size() == 1 && joined[0].start == 0 && joined[0].length == 7 && emoji.all()[joined[0].index].name == "woman technologist", "an emoji made of several, with a skin tone");
        const auto flag = emoji.find(utf8("\U0001F1EB\U0001F1F7"));
        expect(flag.size() == 1 && flag[0].length == 4 && emoji.all()[flag[0].index].name == "flag: France", "a flag is one emoji");
        const auto key = emoji.find(utf8("1\uFE0F\u20E3"));
        expect(key.size() == 1 && key[0].length == 3, "a keycap is one emoji");
        expect(emoji.find(utf8("1 + 2 = 3 # * \u00A9 \u2122 abc")).isEmpty(), "digits and signs of a sentence stay text");
        const auto heart = emoji.find(utf8("\u2764"));
        expect(heart.size() == 1 && emoji.all()[heart[0].index].name == "red heart", "a heart written without its picture mark");
        const auto two = emoji.find(utf8("\U0001F600\U0001F525"));
        expect(two.size() == 2 && two[1].start == 2 && emoji.all()[two[1].index].name == "fire", "two emoji side by side");
        expect(emoji.find(QString()).isEmpty() && emoji.find("plain text").isEmpty(), "nothing in a text without emoji");
        const auto grin = emoji.search("grinning");
        expect(grin.contains(0) && grin.size() > 3 && emoji.search("zzzzqq").isEmpty(), "the search reads the names");
        expect(emoji.search("face grinning") == emoji.search("grinning face") && emoji.search("  ").isEmpty(), "every word asked for, in any order");
        const auto has = [&](const char* words, const char* text) { const int index = emoji.indexOf(utf8(text)); return index >= 0 && emoji.search(words).contains(index); };
        expect(has("lol", "\U0001F602") && has("thumbsup", "\U0001F44D") && has("+1", "\U0001F44D") && has("tada", "\U0001F389") && has("heart", "\u2764\uFE0F")
               && has(":joy:", "\U0001F602") && has("mining", "\u26CF\uFE0F") && has("check", "\u2705"), "the search also reads the short words people type, Discord's among them");
        {
            int named = 0;
            for (const auto& one : emoji.all()) if (!one.also.isEmpty()) ++named;
            expect(named >= 95, "every short word of the list found its emoji");
        }
    }

    // ---- PGN's own collection ----
    {
        const auto& own = SocialPgnEmoji::all();
        expect(own.size() == 45, "the forty kept by Alex, the four other rosettes and the mark");
        QSet<QString> codes;
        int empty = 0;
        for (int i = 0; i < own.size(); ++i) { codes.insert(own[i].code); if (!drawn(SocialPgnEmoji::image(i, 44)) || !drawn(SocialPgnEmoji::image(i, 20))) ++empty; }
        expect(codes.size() == own.size(), "every code is used once");
        expect(empty == 0, "every emoji of the collection is drawn, at both sizes");
        for (const char* code : {"gold", "silver", "bronze", "rust", "quad", "pgn", "gap", "1132", "thebook"}) expect(SocialPgnEmoji::indexOf(code) >= 0, code);
        expect(SocialPgnEmoji::image(SocialPgnEmoji::indexOf("gold"), 44) != SocialPgnEmoji::image(SocialPgnEmoji::indexOf("silver"), 44), "the rosettes differ");
        const auto found = SocialPgnEmoji::find("a :gap: of :1132: and :nothing: or :: or :GAP:");
        expect(SocialPgnEmoji::find("at 10:57:03, x:gap:y").isEmpty(), "a time or a word holds no emoji");
        expect(found.size() == 2 && found[0].start == 2 && found[0].length == 5 && found[0].pgn && found[1].start == 11 && found[1].length == 6, "only the codes of the collection");
        expect(SocialPgnEmoji::search("twin") == QVector<int>{SocialPgnEmoji::indexOf("twin")} && !SocialPgnEmoji::search("Erdos").isEmpty(), "the search reads codes and names");
        const auto both = SocialEmojiSpans(utf8(":gap: \U0001F600 :twin:"));
        expect(both.size() == 3 && both[0].pgn && !both[1].pgn && both[2].pgn && both[1].start == 6, "both collections, in the order of the text");
    }

    // ---- The pictures in a message ----
    QTextDocument document;
    document.setDefaultFont(QFont("Segoe UI", 11));
    {
        expect(placed(document, utf8("A :gap: of merit 31 \U0001F600 at last")) == 2, "two pictures in a sentence");
        expect(pictures(document) == QVector<int>({20, 20}), "inside a sentence, the height of the line");
        expect(!document.toPlainText().contains(":gap:") && document.toPlainText().startsWith("A ") && document.toPlainText().endsWith(" at last"), "the words around stay");
        expect(placed(document, utf8("\U0001F600 :gold:\n\U0001F525")) == 3 && pictures(document) == QVector<int>({44, 44, 44}), "a message made only of emoji shows them large");
        expect(placed(document, utf8("\U0001F600 !")) == 1 && pictures(document) == QVector<int>({20}), "one other sign and they are not alone");
        expect(placed(document, QString(31, QChar(0x2764))) == 31 && pictures(document).first() == 20, "too many to be shown large");
        expect(placed(document, "No emoji here: 1 + 2, a:b:c") == 0 && pictures(document).isEmpty(), "a text without emoji is untouched");
        document.setPlainText("x");
        QTextCursor cursor(&document);
        cursor.select(QTextCursor::Document);
        QTextCharFormat code; code.setFontFamilies({"Consolas", "monospace"});
        cursor.insertText(utf8("print(':gap:') \U0001F600"), code);
        expect(SocialEmojiInDocument(document, 20, 44, 30) == 0 && document.toPlainText().contains(":gap:"), "text shown as code keeps its characters");
    }

    // ---- The message box ----
    {
        SocialComposeEdit edit;
        edit.insert(":gap:"); edit.insert(utf8(" \U0001F600"));
        expect(edit.wireSource() == utf8(":gap: \U0001F600"), "what is picked is what is sent");
        edit.setEnabled(false); edit.insert(":twin:");
        expect(edit.wireSource() == utf8(":gap: \U0001F600"), "nothing is put in a box that is closed");
    }
    {   // What is typed shows the same pictures as the conversation, before it is sent.
        SocialComposeEdit edit;
        QFont face("Segoe UI"); face.setPixelSize(15); edit.setFont(face);
        edit.resize(420, 90); edit.show(); QApplication::processEvents();
        expect(edit.emojiSlots().isEmpty(), "an empty box has no picture");
        edit.insert(utf8("Found one \U0001F525 and :gap: then \U0001F389"));
        QApplication::processEvents();
        const auto places = edit.emojiSlots();
        expect(places.size() == 2 && places[0].width() >= 6 && places[0].right() <= places[1].left() && edit.viewport()->rect().contains(places[1].toAlignedRect()),
               "each emoji typed has its place for a picture, in the order of the text; PGN's stay written until sent");
        expect(edit.wireSource() == utf8("Found one \U0001F525 and :gap: then \U0001F389"), "the pictures change nothing of what is sent");
        // The picture is really painted there: colours the text has not (the orange of the fire).
        const QImage seen = edit.viewport()->grab().toImage();
        int warm = 0;
        const QRect first = places[0].toAlignedRect();
        for (int y = first.top(); y <= first.bottom(); ++y) for (int x = first.left(); x <= first.right(); ++x) { const QColor c = seen.pixelColor(x, y); if (c.red() > 200 && c.red() - c.blue() > 100) ++warm; }
        expect(warm > 15, "the picture of Horizon is painted over the emoji typed");
    }
    {   // A short name typed between two colons becomes its emoji, as in Discord; PGN's codes stay written.
        SocialComposeEdit edit;
        edit.resize(420, 90); edit.show(); QApplication::processEvents();
        const auto type = [&edit](const QString& text) {
            for (const QChar c : text) { QKeyEvent down(QEvent::KeyPress, 0, Qt::NoModifier, QString(c)); QApplication::sendEvent(&edit, &down); }
            QApplication::processEvents();
        };
        type("so :joy:");
        expect(edit.wireSource() == utf8("so \U0001F602"), "\":joy:\" typed becomes the face with tears of joy");
        type(" :+1: :fire:");
        expect(edit.wireSource() == utf8("so \U0001F602 \U0001F44D \U0001F525"), "\":+1:\" and \":fire:\" typed become their emoji");
        type(" :gap: :gold: :nothingsuch: 12:30: a:b");
        expect(edit.wireSource() == utf8("so \U0001F602 \U0001F44D \U0001F525 :gap: :gold: :nothingsuch: 12:30: a:b"),
               "a code of PGN, a word that names nothing and an hour stay as they were typed");
        expect(SocialEmoji::shared().typedAs("lol") == utf8("\U0001F606") && SocialEmoji::shared().typedAs("JOY") == utf8("\U0001F602") && SocialEmoji::shared().typedAs("").isEmpty(),
               "a word shared by several emoji goes to the first of them; capitals do not matter");
    }

    // ---- The picker ----
    QString picked;
    int times = 0;
    SocialEmojiPicker picker;
    picker.picked = [&](const QString& text) { picked = text; ++times; };
    picker.openAbove(nullptr);
    QApplication::processEvents();
    auto* grid = picker.grid();
    auto* bar = picker.findChild<QScrollArea*>("pgn-social-emoji-scroll")->verticalScrollBar();
    const auto tab = [&](int n) { return picker.findChild<QPushButton*>(QStringLiteral("pgn-social-emoji-tab-%1").arg(n)); };
    {
        expect(picker.isVisible() && picker.search()->text().isEmpty(), "opens ready for a search");
        const auto& sections = grid->sections();
        expect(sections.size() == 1 + 5 + 9 && sections[0].title == "Frequently used" && sections[0].tab == 0 && sections[1].title == "Prime gaps" && sections[1].tab == 1
               && sections[6].title == "Smileys & Emotion" && sections[14].title == "Flags", "the most used first, then PGN's collection, then the nine groups");
        expect(sections[0].cells.size() == SocialEmojiUse::Shown && sections[0].cells[0].text() == utf8("\U0001F600") && sections[0].cells[12].text() == ":gold:",
               "before any pick, the usual ones: the grinning face first, some of PGN's among them");
        int cells = 0;
        for (const auto& section : sections) cells += int(section.cells.size());
        expect(cells == SocialEmojiUse::Shown + 45 + emoji.all().size(), "every emoji is in the grid");
        expect(tab(0) && tab(1) && tab(10) && !tab(11), "one small tab for the most used, one for PGN and one for each group");
        expect(tab(0)->isChecked() && !tab(1)->isChecked(), "the tab of the category being read is the one pressed");
        expect(grid->height() > 4000 && bar->maximum() > 3000, "one grid for all the categories, to scroll through");
        // Scrolling down passes from a category to the next, and the tabs follow.
        bar->setValue(sections[1].top); QApplication::processEvents();
        expect(tab(1)->isChecked() && !tab(0)->isChecked(), "scrolled to PGN's collection, its tab is pressed");
        bar->setValue(sections[6].top); QApplication::processEvents();
        expect(tab(2)->isChecked() && !tab(1)->isChecked(), "scrolled to the smileys, their tab is pressed");
        bar->setValue(sections[7].top + 200); QApplication::processEvents();
        expect(tab(3)->isChecked() && !tab(2)->isChecked(), "scrolled further, the next tab is pressed");
        // A click on a tab brings its category to the top.
        tab(10)->click(); QApplication::processEvents();
        expect(bar->value() == sections[14].top && tab(10)->isChecked() && !tab(3)->isChecked(), "a click on the tab of the flags shows the flags");
        tab(0)->click(); QApplication::processEvents();
        expect(bar->value() == 0 && tab(0)->isChecked(), "and a click on the first tab comes back to the top");
    }
    {   // The search, and Enter for the first emoji found.
        picker.search()->setText("twin"); QApplication::processEvents();
        expect(grid->sections().size() == 1 && grid->sections()[0].title == "Search results" && grid->sections()[0].cells.first().text() == ":twin:", "PGN's emoji come first in a search");
        expect(!tab(1)->isChecked() && !tab(2)->isChecked(), "no tab is pressed during a search");
        picker.search()->setText("zzzzqq"); QApplication::processEvents();
        expect(grid->sections().isEmpty(), "nothing found is said, not shown as an empty category");
        picker.search()->setText("twin"); QApplication::processEvents();
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(picker.search(), &enter); QApplication::processEvents();
        expect(picked == ":twin:" && times == 1 && !picker.isVisible(), "Enter takes the first emoji found and closes the picker");
        expect(SocialEmojiUse::top().first() == ":twin:" && SocialEmojiUse::top().size() == SocialEmojiUse::Shown && SocialEmojiUse::top()[1] == utf8("\U0001F600")
               && QSettings().value("social/emojiUse").toStringList().size() == 1, "what was picked takes the first place and is remembered; the usual ones follow");
    }
    {   // Opened again: what was picked comes first, and a click on an emoji.
        picker.openAbove(nullptr); QApplication::processEvents();
        const auto& sections = grid->sections();
        expect(picker.search()->text().isEmpty() && sections.size() == 1 + 5 + 9 && sections[0].cells.size() == SocialEmojiUse::Shown && sections[0].cells[0].text() == ":twin:", "what was picked comes first");
        const int smileys = 6;
        bar->setValue(sections[smileys].top); QApplication::processEvents();
        const QRect cell = grid->cellRect(smileys, 1);
        expect(grid->cellAt(cell.center()).text() == emoji.all()[1].text && !grid->cellAt(QPoint(cell.center().x(), sections[smileys].top + 5)).valid(), "a cell is its emoji; a title is none");
        click(grid, cell.center());
        expect(picked == emoji.all()[1].text && times == 2 && !picker.isVisible(), "a click on an emoji picks it");
        expect(SocialEmojiUse::top().mid(0, 2) == QStringList({emoji.all()[1].text, ":twin:"}), "picked as often, the latest comes first");
        SocialEmojiUse::add(":twin:");
        expect(SocialEmojiUse::top().mid(0, 2) == QStringList({":twin:", emoji.all()[1].text}), "picked more often, it comes first");
        for (int i = 0; i < 200; ++i) SocialEmojiUse::add(emoji.all()[100 + i].text);
        expect(SocialEmojiUse::top().size() == SocialEmojiUse::Shown && SocialEmojiUse::top().first() == ":twin:" && SocialEmojiUse::top()[1] == emoji.all()[299].text
               && SocialEmojiUse::all().size() == SocialEmojiUse::Kept, "two rows shown, a bounded memory, the most picked still first");
        // Kept as written: read again, the same order.
        const auto lines = QSettings().value("social/emojiUse").toStringList();
        expect(lines.size() == SocialEmojiUse::Kept && lines.first() == QStringLiteral("2\t3\t:twin:"), "the counts are kept on this computer");
    }

    {   // One line with its emoji as pictures: the excerpt of the message someone answers.
        const auto drawn = [&](const QString& text, int width) {
            QImage image(300, 24, QImage::Format_ARGB32); image.fill(QColor("#061a20"));
            QPainter painter(&image); QFont face("Segoe UI"); face.setPixelSize(12); painter.setFont(face); painter.setPen(QColor("#9fc4c0"));
            SocialEmojiDrawLine(painter, QRect(10, 2, width, 20), text, 15);
            return image;
        };
        // A picture has colours the text has not: the gold of the rosette, far from the grey-green of the letters.
        const auto golden = [](const QImage& image, int from, int to) { int n = 0; for (int y = 0; y < image.height(); ++y) for (int x = from; x < to; ++x) { const QColor c = image.pixelColor(x, y); if (c.red() > 180 && c.red() - c.blue() > 90) ++n; } return n; };
        const auto inked = [](const QImage& image, int from, int to) { int n = 0; for (int y = 0; y < image.height(); ++y) for (int x = from; x < to; ++x) if (image.pixelColor(x, y) != QColor("#061a20")) ++n; return n; };
        const auto whole = drawn("Found :gold: today", 280);
        expect(golden(whole, 10, 290) > 20 && inked(whole, 0, 10) == 0, "an excerpt shows its emoji as a picture, inside its area");
        const auto plain = drawn("Found gold today", 280);
        expect(golden(plain, 10, 290) == 0 && inked(plain, 10, 290) > 50, "an excerpt without emoji is its text");
        const auto narrow = drawn("Found a very long gap today, see :gold: and :gap: and the rest of it", 120);
        expect(inked(narrow, 132, 300) == 0 && inked(narrow, 10, 130) > 50 && golden(narrow, 10, 300) == 0, "too long, it is cut inside its area, a picture never half shown");
        const auto first = drawn(":gold: and :gold: and a text that does not fit in so little room at all", 60);
        expect(golden(first, 10, 70) > 20 && inked(first, 72, 300) == 0, "the pictures that fit are shown before the cut");
    }

    // ---- Pictures, when a folder is given ----
    if (argc > 1) {
        const QString out = QString::fromLocal8Bit(argv[1]);
        QDir().mkpath(out);
        const auto save = [&](const QImage& image, const char* name) {
            const QString path = out + "/" + name;
            expect(image.save(path), "a picture is saved");
            std::printf("%s\n", qPrintable(path));
        };
        SocialEmojiUse::all().clear();   // as at a first opening: the usual ones
        SocialEmojiPicker shown;
        shown.openAbove(nullptr); QApplication::processEvents();
        save(shown.grab().toImage(), "emoji-1-selecteur-ouvert.png");
        auto* shownBar = shown.findChild<QScrollArea*>("pgn-social-emoji-scroll")->verticalScrollBar();
        for (const auto& section : shown.grid()->sections()) if (section.title == "Smileys & Emotion") shownBar->setValue(section.top);
        QApplication::processEvents();
        save(shown.grab().toImage(), "emoji-2-selecteur-smileys.png");
        for (const auto& section : shown.grid()->sections()) if (section.title == "Flags") shownBar->setValue(section.top);
        QApplication::processEvents();
        save(shown.grab().toImage(), "emoji-3-selecteur-drapeaux.png");
        shown.search()->setText("prime"); QApplication::processEvents();
        save(shown.grab().toImage(), "emoji-4-selecteur-recherche.png");
        shown.hide();
        {   // PGN's collection, large, with its codes.
            const auto& own = SocialPgnEmoji::all();
            const int columns = 9, side = 96;
            QImage all(columns * side + 24, ((int(own.size()) + columns - 1) / columns) * side + 24, QImage::Format_ARGB32_Premultiplied);
            all.fill(SocialDark::color(SocialDark::Base));
            QPainter painter(&all);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            QFont font("Segoe UI"); font.setPixelSize(12); painter.setFont(font); painter.setPen(SocialDark::color(SocialDark::TextSoft));
            for (int i = 0; i < own.size(); ++i) {
                const QRect cell(12 + (i % columns) * side, 12 + (i / columns) * side, side, side);
                painter.drawImage(QRect(cell.center().x() - 24, cell.top() + 12, 48, 48), SocialPgnEmoji::image(i, 48));
                painter.drawText(QRect(cell.left(), cell.top() + 64, side, 20), Qt::AlignCenter, ":" + own[i].code + ":");
            }
            painter.end();
            save(all, "emoji-5-collection-pgn.png");
        }
        {   // Messages as the chat lays them out.
            QFont body("Segoe UI"); body.setPixelSize(15);
            QTextDocument message; message.setDefaultFont(body); message.setDocumentMargin(0); message.setTextWidth(560);
            message.setPlainText(utf8("Found a :gap: of merit 31.4 tonight \U0001F525 two audits done :audit: and a :gold: for the block \U0001F389\n"
                                      "Is it a :maxgap: ? Not yet, :1132: still stands \U0001F605 but :twin: :cousin: :sexy: are everywhere \U0001F44D\U0001F3FD"));
            SocialEmojiInDocument(message, 20, 44, 30);
            save(sheet(message, 584), "emoji-6-dans-une-phrase.png");
            message.setPlainText(utf8(":gold: :silver: :bronze: :rust: :quad: :pgn: \U0001F602 \U0001F680"));
            SocialEmojiInDocument(message, 20, 44, 30);
            save(sheet(message, 584), "emoji-7-message-d-emojis-seuls.png");
        }
    }
    std::printf("social emoji: %d checks passed\n", checks);
    return 0;
}
