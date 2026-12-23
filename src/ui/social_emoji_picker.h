#pragma once
// The emoji picker of the chat, arranged as Discord's (Alex, 23 Dec 2026): a search field at the top, small tabs of the
// categories at the left, every emoji of every category in one grid that scrolls from a category to the next, and the
// name of the emoji under the pointer at the bottom. The tab of the category being read is the one shown pressed, and a
// click on a tab brings its category to the top.
//
// The emoji used most come first, then PGN's own collection, then the nine groups of Unicode. Nothing is read from the disk while it is open:
// the pictures are inside the program (ui/social_emoji.h) and are decoded as they come into view.
#include "ui/social_dark.h"
#include "ui/social_emoji.h"
#include <QButtonGroup>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QVBoxLayout>
#include <functional>

namespace pgn::ui {
// One emoji of the picker, standard or PGN's.
struct SocialEmojiCell {
    bool pgn{}; int index{-1};
    bool valid() const { return index >= 0 && index < (pgn ? SocialPgnEmoji::all().size() : SocialEmoji::shared().all().size()); }
    bool operator==(const SocialEmojiCell& other) const { return pgn == other.pgn && index == other.index; }
    // What is put in the message: the characters of the emoji, or ":gap:" for one of PGN's.
    QString text() const { return !valid() ? QString() : pgn ? QString(QChar(':') + SocialPgnEmoji::all()[index].code + QChar(':')) : SocialEmoji::shared().all()[index].text; }
    // The name shown under the grid, written as it can be typed.
    QString code() const { return !valid() ? QString() : pgn ? text() : SocialEmoji::code(SocialEmoji::shared().all()[index].name); }
    QString name() const { return !valid() ? QString() : pgn ? SocialPgnEmoji::all()[index].name : SocialEmoji::shared().all()[index].name; }
    QImage image(int pixels) const { return !valid() ? QImage() : pgn ? SocialPgnEmoji::image(index, pixels) : SocialEmoji::shared().image(index, pixels); }
    static SocialEmojiCell of(const QString& text)
    {
        if (text.size() > 2 && text.startsWith(QChar(':')) && text.endsWith(QChar(':'))) return {true, SocialPgnEmoji::indexOf(text.mid(1, text.size() - 2))};
        return {false, SocialEmoji::shared().indexOf(text)};
    }
};

// The emoji a member uses most (Alex, 23 Dec 2026): the first thing the picker shows, so that the usual ones are one
// click away. It starts from a list of common ones; every pick counts on this computer, and what is picked most takes
// the first places. Kept on this computer only, from one opening of Horizon to the next.
class SocialEmojiUse {
public:
    static constexpr int Shown = 18;   // two rows of the grid
    static constexpr int Kept = 120;
    struct One { QString text; int count{}; qint64 last{}; };
    static const QStringList& usual()
    {
        static const QStringList list = [] {
            QStringList out;
            for (const char* text : {"\U0001F600", "\U0001F602", "\U0001F44D", "\u2764\uFE0F", "\U0001F525", "\U0001F389", "\U0001F44F", "\U0001F64F", "\U0001F605",
                                     "\U0001F914", "\U0001F440", "\U0001F680", ":gold:", ":gap:", ":merit:", ":record:", ":theorem:", ":audit:"})
                out << QString::fromUtf8(text);
            return out;
        }();
        return list;
    }
    // What was picked on this computer, the most picked first, the latest first among equals.
    static QVector<One>& all()
    {
        static QVector<One> kept = [] {
            QVector<One> read;
            for (const auto& line : QSettings().value("social/emojiUse").toStringList()) {
                const auto part = line.split(QChar('\t'));
                if (part.size() == 3 && part[0].toInt() > 0 && !part[2].isEmpty() && read.size() < Kept) read.append({part[2], part[0].toInt(), part[1].toLongLong()});
            }
            sort(read);
            return read;
        }();
        return kept;
    }
    static void add(const QString& text)
    {
        if (text.isEmpty()) return;
        auto& kept = all();
        qint64 latest = 0;
        for (const auto& one : kept) latest = qMax(latest, one.last);
        auto found = std::find_if(kept.begin(), kept.end(), [&](const One& one) { return one.text == text; });
        if (found == kept.end()) { kept.append({text, 0, 0}); found = kept.end() - 1; }
        found->count = qMin(found->count + 1, 1000000); found->last = latest + 1;
        sort(kept);
        while (kept.size() > Kept) kept.removeLast();
        QStringList lines;
        for (const auto& one : kept) lines << QString::number(one.count) + QChar('\t') + QString::number(one.last) + QChar('\t') + one.text;
        QSettings().setValue("social/emojiUse", lines);
    }
    // What the picker shows first: the member's own, then the usual ones for the places left.
    static QStringList top()
    {
        QStringList out;
        for (const auto& one : all()) if (out.size() < Shown) out << one.text;
        for (const auto& text : usual()) if (out.size() < Shown && !out.contains(text)) out << text;
        return out;
    }

private:
    static void sort(QVector<One>& list)
    {
        std::stable_sort(list.begin(), list.end(), [](const One& a, const One& b) { return a.count != b.count ? a.count > b.count : a.last > b.last; });
    }
};

// Every category in one tall grid; only what is in view is drawn.
class SocialEmojiGrid final : public QWidget {
public:
    struct Section { QString title; int tab{}; QVector<SocialEmojiCell> cells; int top{}; };
    static constexpr int Columns = 9, Side = 38, Picture = 28, Title = 30, Margin = 6;
    static constexpr int Width = 2 * Margin + Columns * Side;
    std::function<void(const SocialEmojiCell&)> hovered, chosen;
    explicit SocialEmojiGrid(QWidget* parent = nullptr) : QWidget(parent)
    {
        setObjectName("pgn-social-emoji-grid"); setMouseTracking(true); setFixedWidth(Width); setCursor(Qt::ArrowCursor);
    }
    // What the grid shows, and the sentence it shows when there is nothing.
    void setSections(QVector<Section> sections, const QString& nothing = {})
    {
        sections_ = std::move(sections); nothing_ = nothing; hover_ = {};
        int y = 0;
        for (auto& section : sections_) { section.top = y; y += Title + rows(section) * Side; }
        setFixedHeight(qMax(120, y + Margin)); update();
    }
    const QVector<Section>& sections() const { return sections_; }
    // The section being read when the grid is scrolled to `y`.
    int sectionAt(int y) const
    {
        int found = -1;
        for (int i = 0; i < sections_.size(); ++i) if (sections_[i].top <= y + Title / 2) found = i;
        return found;
    }
    QRect cellRect(int section, int cell) const
    {
        if (section < 0 || section >= sections_.size() || cell < 0 || cell >= sections_[section].cells.size()) return {};
        return QRect(Margin + (cell % Columns) * Side, sections_[section].top + Title + (cell / Columns) * Side, Side, Side);
    }
    SocialEmojiCell cellAt(QPoint at) const
    {
        if (at.x() < Margin || at.x() >= Margin + Columns * Side) return {};
        for (const auto& section : sections_) {
            const int y = at.y() - section.top - Title;
            if (y < 0 || y >= rows(section) * Side) continue;
            const int cell = (y / Side) * Columns + (at.x() - Margin) / Side;
            return cell < section.cells.size() ? section.cells[cell] : SocialEmojiCell{};
        }
        return {};
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        namespace D = SocialDark;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing); painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRect seen = event->rect();
        painter.fillRect(seen, D::color(D::Surface));
        QFont title("Segoe UI"); title.setPixelSize(11); title.setWeight(QFont::DemiBold); title.setCapitalization(QFont::AllUppercase);
        if (sections_.isEmpty()) {
            QFont plain("Segoe UI"); plain.setPixelSize(13); painter.setFont(plain); painter.setPen(D::color(D::TextMuted));
            painter.drawText(rect().adjusted(Margin, 0, -Margin, 0), Qt::AlignCenter | Qt::TextWordWrap, nothing_);
            return;
        }
        const qreal ratio = devicePixelRatioF();
        for (int s = 0; s < sections_.size(); ++s) {
            const auto& section = sections_[s];
            const int height = Title + rows(section) * Side;
            if (section.top + height < seen.top() || section.top > seen.bottom()) continue;
            painter.setFont(title); painter.setPen(D::color(D::TextMuted));
            painter.drawText(QRect(Margin + 5, section.top, Width - 2 * Margin - 5, Title), Qt::AlignLeft | Qt::AlignVCenter, section.title);
            const int first = qMax(0, (seen.top() - section.top - Title) / Side) * Columns;
            const int last = qMin(int(section.cells.size()), ((seen.bottom() - section.top - Title) / Side + 1) * Columns);
            for (int i = first; i < last; ++i) {
                const QRect cell = cellRect(s, i);
                if (hover_.valid() && section.cells[i] == hover_) {
                    painter.setPen(Qt::NoPen); painter.setBrush(D::color(D::Selected)); painter.drawRoundedRect(cell.adjusted(1, 1, -1, -1), 6, 6);
                }
                const QImage image = section.cells[i].image(qMax(1, qRound(Picture * ratio)));
                if (!image.isNull()) painter.drawImage(QRectF(cell.center().x() + 1 - Picture / 2., cell.center().y() + 1 - Picture / 2., Picture, Picture), image);
            }
        }
    }
    void mouseMoveEvent(QMouseEvent* event) override { point(cellAt(event->pos())); }
    void leaveEvent(QEvent*) override { point({}); }
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return;
        const auto cell = cellAt(event->pos());
        if (cell.valid() && chosen) chosen(cell);
    }

private:
    static int rows(const Section& section) { return (int(section.cells.size()) + Columns - 1) / Columns; }
    void point(const SocialEmojiCell& cell)
    {
        if (cell == hover_) return;
        hover_ = cell; update();
        if (hovered) hovered(cell);
    }
    QVector<Section> sections_; QString nothing_; SocialEmojiCell hover_;
};

class SocialEmojiPicker final : public QFrame {
public:
    static constexpr int Rail = 44, Height = 430;
    // What to put in the message: the characters of a standard emoji, or ":gap:".
    std::function<void(const QString&)> picked;
    explicit SocialEmojiPicker(QWidget* parent = nullptr) : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint)
    {
        namespace D = SocialDark;
        setObjectName("pgn-social-emoji-picker"); setAttribute(Qt::WA_StyledBackground);
        setStyleSheet(D::qss(R"(
QFrame#pgn-social-emoji-picker {background:@Surface;border:1px solid @BorderStrong;}
QWidget#pgn-social-emoji-rail {background:@Deep;}
QWidget#pgn-social-emoji-foot {background:@Deep;}
QLineEdit#pgn-social-emoji-search {background:@Deep;color:@Text;border:1px solid @Border;border-radius:7px;padding:6px 10px;font:13px "Segoe UI";selection-background-color:@AccentDim;}
QLineEdit#pgn-social-emoji-search:focus {border-color:@Accent;}
QPushButton[emojiTab="true"] {background:transparent;border:1px solid transparent;border-radius:7px;padding:0;}
QPushButton[emojiTab="true"]:hover {background:@Raised;border-color:@Border;}
QPushButton[emojiTab="true"]:checked {background:@Selected;border-color:@BorderStrong;}
QLabel#pgn-social-emoji-name {color:@Text;font:600 13px "Segoe UI";}
QLabel#pgn-social-emoji-about {color:@TextMuted;font:12px "Segoe UI";}
QLabel#pgn-social-emoji-credit {color:@TextFaint;font:11px "Segoe UI";}
/* The scroll bar of the conversation (social_chat_style.h), the same here. */
QScrollArea {background:@Surface;border:none;}
QScrollBar:vertical {background:@Base;width:10px;margin:0;}
QScrollBar::handle:vertical {background:@Border;min-height:28px;border-radius:5px;}
QScrollBar::handle:vertical:hover {background:@BorderStrong;}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {height:0;}
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {background:transparent;}
)"));
        auto* all = new QVBoxLayout(this); all->setContentsMargins(1, 1, 1, 1); all->setSpacing(0);
        auto* top = new QHBoxLayout; top->setContentsMargins(10, 10, 10, 8);
        search_ = new QLineEdit; search_->setObjectName("pgn-social-emoji-search"); search_->setPlaceholderText("Search emoji");
        search_->setAccessibleName("Search emoji"); search_->setClearButtonEnabled(true); search_->setMaxLength(40);
        top->addWidget(search_); all->addLayout(top);

        auto* middle = new QHBoxLayout; middle->setContentsMargins(0, 0, 0, 0); middle->setSpacing(0);
        rail_ = new QWidget; rail_->setObjectName("pgn-social-emoji-rail"); rail_->setAttribute(Qt::WA_StyledBackground); rail_->setFixedWidth(Rail);
        railBox_ = new QVBoxLayout(rail_); railBox_->setContentsMargins(6, 6, 6, 6); railBox_->setSpacing(2);
        tabs_ = new QButtonGroup(this); tabs_->setExclusive(true);
        grid_ = new SocialEmojiGrid;
        scroll_ = new QScrollArea; scroll_->setObjectName("pgn-social-emoji-scroll"); scroll_->setWidget(grid_); scroll_->setWidgetResizable(false);
        scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn); scroll_->setFrameShape(QFrame::NoFrame);
        scroll_->setFixedWidth(SocialEmojiGrid::Width + 10);   // the grid and its scroll bar, 10 wide in the sheet above
        middle->addWidget(rail_); middle->addWidget(scroll_, 1); all->addLayout(middle, 1);

        auto* foot = new QWidget; foot->setObjectName("pgn-social-emoji-foot"); foot->setAttribute(Qt::WA_StyledBackground); foot->setFixedHeight(48);
        auto* footBox = new QHBoxLayout(foot); footBox->setContentsMargins(12, 6, 12, 6); footBox->setSpacing(10);
        picture_ = new QLabel; picture_->setFixedSize(32, 32);
        name_ = new QLabel; name_->setObjectName("pgn-social-emoji-name");
        about_ = new QLabel; about_->setObjectName("pgn-social-emoji-about");
        // The licence of the pictures (CC-BY 4.0) asks that their authors be named where they are shown.
        auto* credit = new QLabel("Twemoji \u00b7 CC-BY 4.0"); credit->setObjectName("pgn-social-emoji-credit");
        credit->setToolTip("Emoji graphics: Twemoji, \u00a9 Twitter, Inc and other contributors, licensed under CC-BY 4.0 (github.com/jdecked/twemoji). PGN's emoji are drawn by Horizon.");
        footBox->addWidget(picture_); footBox->addWidget(name_); footBox->addWidget(about_, 1); footBox->addWidget(credit); all->addWidget(foot);
        setFixedSize(Rail + scroll_->width() + 2, Height);

        grid_->hovered = [this](const SocialEmojiCell& cell) { describe(cell); };
        grid_->chosen = [this](const SocialEmojiCell& cell) { choose(cell); };
        connect(search_, &QLineEdit::textChanged, this, [this] { fill(); });
        connect(search_, &QLineEdit::returnPressed, this, [this] {   // Enter takes the first emoji found
            if (!search_->text().trimmed().isEmpty() && !grid_->sections().isEmpty() && !grid_->sections()[0].cells.isEmpty()) choose(grid_->sections()[0].cells[0]);
        });
        connect(scroll_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) { mark(value); });
        fill(); describe({});
    }
    // Opens above `anchor`, their left sides in line, inside the screen, ready for a search.
    void openAbove(QWidget* anchor)
    {
        search_->clear(); fill(); describe({});
        scroll_->verticalScrollBar()->setValue(0);
        if (anchor) {
            QPoint corner = anchor->mapToGlobal(QPoint(0, 0)) - QPoint(0, height() + 6);
            if (const auto* screen = anchor->screen()) {
                const QRect room = screen->availableGeometry();
                corner.setX(qBound(room.left() + 4, corner.x(), qMax(room.left() + 4, room.right() - width() - 4)));
                corner.setY(qBound(room.top() + 4, corner.y(), qMax(room.top() + 4, room.bottom() - height() - 4)));
            }
            move(corner);
        }
        show(); search_->setFocus();
    }
    // Beside a place of a widget (a message's action, a row): above it when there is room, under it otherwise.
    void openNear(QWidget* in, const QRect& spot)
    {
        search_->clear(); fill(); describe({});
        scroll_->verticalScrollBar()->setValue(0);
        if (in) {
            const QPoint top = in->mapToGlobal(spot.topRight()), bottom = in->mapToGlobal(spot.bottomRight());
            QPoint corner(top.x() - width(), top.y() - height() - 6);
            if (const auto* screen = in->screen()) {
                const QRect room = screen->availableGeometry();
                if (corner.y() < room.top() + 4) corner.setY(bottom.y() + 6);
                corner.setX(qBound(room.left() + 4, corner.x(), qMax(room.left() + 4, room.right() - width() - 4)));
                corner.setY(qBound(room.top() + 4, corner.y(), qMax(room.top() + 4, room.bottom() - height() - 4)));
            }
            move(corner);
        }
        show(); search_->setFocus();
    }
    SocialEmojiGrid* grid() const { return grid_; }
    QLineEdit* search() const { return search_; }
    // Brings the first category of a tab to the top of the grid.
    void openTab(int tab)
    {
        for (const auto& section : grid_->sections()) if (section.tab == tab) { scroll_->verticalScrollBar()->setValue(section.top); mark(section.top); return; }
    }

private:
    enum { MostTab = 0, PgnTab = 1, FirstGroupTab = 2 };
    static QIcon icon(const SocialEmojiCell& cell, qreal ratio)
    {
        QPixmap pixmap = QPixmap::fromImage(cell.image(qMax(1, qRound(22 * ratio))));
        pixmap.setDevicePixelRatio(ratio);
        return QIcon(pixmap);
    }
    // The picture that stands for a group of Unicode on its tab.
    static SocialEmojiCell emblem(const QString& group, int groupIndex)
    {
        static const std::pair<const char*, const char*> known[]{
            {"Smileys & Emotion", "\U0001F600"}, {"People & Body", "\U0001F44B"}, {"Animals & Nature", "\U0001F43B"}, {"Food & Drink", "\U0001F354"},
            {"Travel & Places", "\U0001F697"}, {"Activities", "\u26BD"}, {"Objects", "\U0001F4A1"}, {"Symbols", "\u2764\uFE0F"}, {"Flags", "\U0001F3C1"}};
        const auto& emoji = SocialEmoji::shared();
        for (const auto& one : known) if (group == QLatin1String(one.first)) { const int index = emoji.indexOf(QString::fromUtf8(one.second)); if (index >= 0) return {false, index}; }
        for (int i = 0; i < emoji.all().size(); ++i) if (emoji.all()[i].group == groupIndex) return {false, i};
        return {};
    }
    void tab(int number, const QString& title, const QIcon& picture)
    {
        auto* button = new QPushButton; button->setObjectName(QStringLiteral("pgn-social-emoji-tab-%1").arg(number)); button->setProperty("emojiTab", true);
        button->setCheckable(true); button->setFixedSize(32, 30); button->setIcon(picture); button->setIconSize({22, 22}); button->setToolTip(title); button->setAccessibleName(title);
        button->setFocusPolicy(Qt::NoFocus);
        tabs_->addButton(button, number); railBox_->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, number] { if (!search_->text().isEmpty()) search_->clear(); openTab(number); });
    }
    // The categories, or what the search found.
    void fill()
    {
        const auto& emoji = SocialEmoji::shared();
        const auto& own = SocialPgnEmoji::all();
        QVector<SocialEmojiGrid::Section> sections;
        const QString words = search_->text().trimmed();
        if (!words.isEmpty()) {
            SocialEmojiGrid::Section found{"Search results", -1, {}, 0};
            for (const int i : SocialPgnEmoji::search(words)) found.cells.append(SocialEmojiCell{true, i});
            for (const int i : emoji.search(words)) found.cells.append(SocialEmojiCell{false, i});
            if (!found.cells.isEmpty()) sections.append(found);
            grid_->setSections(sections, QStringLiteral("No emoji matches \u201c%1\u201d.").arg(words));
            scroll_->verticalScrollBar()->setValue(0); mark(0);
            return;
        }
        SocialEmojiGrid::Section most{"Frequently used", MostTab, {}, 0};
        for (const auto& text : SocialEmojiUse::top()) { const auto cell = SocialEmojiCell::of(text); if (cell.valid()) most.cells.append(cell); }
        if (!most.cells.isEmpty()) sections.append(most);
        for (int i = 0; i < own.size(); ++i) {
            if (sections.isEmpty() || sections.last().tab != PgnTab || sections.last().title != own[i].group) sections.append(SocialEmojiGrid::Section{own[i].group, PgnTab, {}, 0});
            sections.last().cells.append(SocialEmojiCell{true, i});
        }
        const int base = int(sections.size());
        for (int g = 0; g < emoji.groups().size(); ++g) sections.append(SocialEmojiGrid::Section{emoji.groups()[g], FirstGroupTab + g, {}, 0});
        for (int i = 0; i < emoji.all().size(); ++i) sections[base + emoji.all()[i].group].cells.append(SocialEmojiCell{false, i});
        grid_->setSections(sections);
        if (tabs_->buttons().isEmpty()) {
            const qreal ratio = devicePixelRatioF();
            tab(MostTab, "Frequently used", icon(SocialEmojiCell::of(QString::fromUtf8("\U0001F552")), ratio));
            tab(PgnTab, "PGN", icon(SocialEmojiCell{true, SocialPgnEmoji::indexOf("gap")}, ratio));   // the gap: PGN's mark is too dark to be read at this size
            for (int g = 0; g < emoji.groups().size(); ++g) tab(FirstGroupTab + g, emoji.groups()[g], icon(emblem(emoji.groups()[g], g), ratio));
            railBox_->addStretch();
        }
        mark(scroll_->verticalScrollBar()->value());
    }
    // The tab of the category being read is the one shown pressed.
    void mark(int value)
    {
        const int section = grid_->sectionAt(value);
        const int tab = section < 0 ? -1 : grid_->sections()[section].tab;
        for (auto* button : tabs_->buttons()) {
            const bool on = tabs_->id(button) == tab;
            if (button->isChecked() == on) continue;
            if (!on) { tabs_->setExclusive(false); button->setChecked(false); tabs_->setExclusive(true); }
            else button->setChecked(true);
        }
    }
    void describe(const SocialEmojiCell& cell)
    {
        if (!cell.valid()) { picture_->clear(); name_->clear(); about_->setText("Pick an emoji. Shift + click to pick several."); return; }
        const qreal ratio = devicePixelRatioF();
        QPixmap pixmap = QPixmap::fromImage(cell.image(qMax(1, qRound(32 * ratio)))); pixmap.setDevicePixelRatio(ratio);
        picture_->setPixmap(pixmap); name_->setText(cell.code());
        about_->setText(cell.pgn ? cell.name() : QString());
    }
    void choose(const SocialEmojiCell& cell)
    {
        if (!cell.valid()) return;
        const QString text = cell.text();
        SocialEmojiUse::add(text);
        const bool more = QGuiApplication::keyboardModifiers().testFlag(Qt::ShiftModifier);
        if (!more) hide();
        if (picked) picked(text);
    }
    QLineEdit* search_{}; QWidget* rail_{}; QVBoxLayout* railBox_{}; QButtonGroup* tabs_{}; QScrollArea* scroll_{}; SocialEmojiGrid* grid_{};
    QLabel* picture_{}; QLabel* name_{}; QLabel* about_{};
};
} // namespace pgn::ui
