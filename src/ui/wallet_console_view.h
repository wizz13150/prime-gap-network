#pragma once
#include "ui/loading_outline.h"
#include "ui/open_part.h"
#include "wallet/core_console_rpc.h"
#include "ui/wallet_motion.h"
#include "ui/core_console_commands.h"
#include "ui/render/chart_chip.h"
#include "ui/wallet_style.h"
#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCompleter>
#include <QElapsedTimer>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QLocale>
#include <QSignalBlocker>
#include <QTime>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <tuple>
#include <functional>
#include <utility>
namespace pgn::ui {

// The console of the Explorer tab, after the best ones (Bitcoin Core's RPC console, browser developer consoles):
// one command line with completion and the help of the command being typed, the earlier commands on the arrow
// keys, read-only commands in one click, each answer as a JSON tree that folds, colours and copies exactly.
// What stays from the first console (10 Nov. 2026): nothing runs except on Enter or Execute, a completion never
// runs a command, one command at a time, the arguments are sent byte for byte and never written to the output,
// and the output is bounded. Added: commands that change the node or the wallet ask a second Execute, and the
// history keeps only the name of a command whose arguments can hold a secret.
enum ConsoleRole {
    ConsoleSummaryRole = Qt::UserRole + 1, ConsolePgnRole, ConsoleKindRole, ConsoleKeyRole, ConsoleValueRole,
    ConsoleJsonKindRole, ConsoleBeginRole, ConsoleEndRole, ConsoleRawRole, ConsoleMetaRole, ConsoleStateRole
};
enum class ConsoleLine : int { Entry, Member, Text, Note };
enum class ConsoleEntryState : int { Running, Done, Failed };

inline QFont consoleMonoFont(int px = 13, int weight = QFont::Normal)
{
    QFont font;
    font.setFamilies({"Cascadia Mono", "Consolas", "Courier New"});
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(px);
    font.setWeight(QFont::Weight(weight));
    return font;
}
inline QFont consoleTextFont(int px = 13, int weight = QFont::Normal)
{
    QFont font("Segoe UI");
    font.setPixelSize(px);
    font.setWeight(QFont::Weight(weight));
    return font;
}
// wallet_style.h colours; JSON values take one colour per type, as in a developer console.
struct ConsoleColours {
    static QColor key() { return QColor("#9fc4c4"); }
    static QColor text() { return QColor("#e8fffb"); }
    static QColor quiet() { return QColor("#6f9296"); }
    static QColor accent() { return QColor("#69efc5"); }
    static QColor warning() { return QColor("#ffad4a"); }
    static QColor string() { return QColor("#e3cf8f"); }
    static QColor number() { return QColor("#7fd4ff"); }
    static QColor literal() { return QColor("#c9a7ff"); }
    static QColor selected() { return QColor("#0d4948"); }
    static QColor hover() { return QColor("#0a2830"); }
};
// Draws text pieces one after the other; the last piece that does not fit is elided.
inline void drawConsoleParts(QPainter* painter, QRect area, const std::vector<std::tuple<QString, QColor, QFont>>& parts)
{
    int x = area.left();
    for (const auto& [text, colour, font] : parts) {
        if (text.isEmpty()) continue;
        const QFontMetrics metrics(font);
        const int room = area.right() - x;
        if (room < 12) break;
        const auto shown = metrics.horizontalAdvance(text) > room ? metrics.elidedText(text, Qt::ElideRight, room) : text;
        painter->setFont(font);
        painter->setPen(colour);
        painter->drawText(QRect(x, area.top(), room, area.height()), Qt::AlignLeft | Qt::AlignVCenter, shown);
        x += metrics.horizontalAdvance(shown);
    }
}

// A command and its summary: on one line in the completion list, on two in the PGN panel.
class ConsoleCommandDelegate final : public QStyledItemDelegate {
public:
    ConsoleCommandDelegate(bool stacked, QObject* parent) : QStyledItemDelegate(parent), stacked_(stacked) {}
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        if (!stacked_) return {option.rect.width(), 28};
        // Name on the first line, then the summary wrapped to the width of the list.
        const auto* view = qobject_cast<const QAbstractItemView*>(option.widget);
        const int width = std::max(80, (view ? view->viewport()->width() : 260) - 20);
        const auto summary = QFontMetrics(consoleTextFont(12)).boundingRect(QRect(0, 0, width, 1000), Qt::AlignLeft | Qt::TextWordWrap,
                                                                        index.data(ConsoleSummaryRole).toString());
        return {width + 20, 27 + summary.height() + 10};
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        painter->save();
        if (option.state & QStyle::State_Selected) painter->fillRect(option.rect, ConsoleColours::selected());
        else if (option.state & QStyle::State_MouseOver) painter->fillRect(option.rect, ConsoleColours::hover());
        const auto name = index.data(Qt::DisplayRole).toString(), summary = index.data(ConsoleSummaryRole).toString();
        const auto colour = index.data(ConsolePgnRole).toBool() ? ConsoleColours::accent() : ConsoleColours::text();
        const QRect area = option.rect.adjusted(10, 0, -10, 0);
        if (stacked_) {
            drawConsoleParts(painter, QRect(area.left(), area.top() + 6, area.width(), 20), {{name, colour, consoleMonoFont(13)}});
            painter->setFont(consoleTextFont(12));
            painter->setPen(ConsoleColours::key());
            painter->drawText(QRect(area.left(), area.top() + 27, area.width(), option.rect.height() - 27), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, summary);
        } else {
            const int column = std::min(260, area.width() / 2);
            drawConsoleParts(painter, QRect(area.left(), area.top(), column - 10, area.height()), {{name, colour, consoleMonoFont(13)}});
            drawConsoleParts(painter, QRect(area.left() + column, area.top(), area.width() - column, area.height()),
                             {{summary, ConsoleColours::key(), consoleTextFont(12)}});
        }
        painter->restore();
    }
private:
    bool stacked_;
};

// One line of the output: a command and its outcome, a JSON member, a line of text or a note.
class ConsoleOutputDelegate final : public QStyledItemDelegate {
public:
    static constexpr int OutMs = 260, BackMs = 700, NextRowMs = 70, RowMs = 200, Rows = 14;
    explicit ConsoleOutputDelegate(QAbstractItemView* view) : QStyledItemDelegate(view), view_(view), motion_(new motion::Motion(view->viewport()))
    {
        motion_->onStep = [this] { view_->viewport()->update(moving()); };
        motion_->onDone = [this] { if (answered_) asked_ = QPersistentModelIndex(); };
    }
    // A command has left for the node: a line goes out under it, then waits, still. Its answer brings the line to its
    // end and unfolds, a line of text after the other. All of it can be read, copied and clicked from the first moment.
    void sent(const QModelIndex& entry) { answered_ = failed_ = false; asked_ = entry; play(OutMs); }
    void answered(const QModelIndex& entry, bool failed)
    {
        if (asked_ != entry) return;
        answered_ = true;
        failed_ = failed;
        play(BackMs + Rows * NextRowMs);
        if (!motion_->moving()) asked_ = QPersistentModelIndex();
    }
    motion::Motion& movement() { return *motion_; }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        return {option.rect.width(), ConsoleLine(index.data(ConsoleKindRole).toInt()) == ConsoleLine::Entry ? 30 : 23};
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        painter->save();
        if (option.state & QStyle::State_Selected) painter->fillRect(option.rect, ConsoleColours::selected());
        else if (option.state & QStyle::State_MouseOver) painter->fillRect(option.rect, ConsoleColours::hover());
        const QRect area = option.rect.adjusted(4, 0, -8, 0);
        const auto mono = consoleMonoFont(13);
        if (asked_.isValid()) {
            const qreal ms = motion_->at() * (answered_ ? BackMs + Rows * NextRowMs : OutMs);
            if (asked_ == index) drawLine(painter, QRectF(option.rect), ms);
            else if (answered_ && motion_->moving()) // the lines of the answer, in their order on the screen
                painter->setOpacity(motion::part(ms, 150 + std::min(Rows, order(option.rect)) * NextRowMs, 150 + std::min(Rows, order(option.rect)) * NextRowMs + RowMs));
        }
        switch (ConsoleLine(index.data(ConsoleKindRole).toInt())) {
        case ConsoleLine::Entry: {
            const auto state = ConsoleEntryState(index.data(ConsoleStateRole).toInt());
            const auto value = index.data(ConsoleValueRole).toString();
            drawConsoleParts(painter, area, {
                {index.data(ConsoleKeyRole).toString(), state == ConsoleEntryState::Failed ? ConsoleColours::warning() : ConsoleColours::accent(), consoleMonoFont(13, QFont::DemiBold)},
                {"   " + index.data(ConsoleMetaRole).toString(), ConsoleColours::quiet(), consoleTextFont(12)},
                {value.isEmpty() ? QString() : "   " + value, valueColour(index), state == ConsoleEntryState::Failed ? consoleTextFont(13) : mono}});
            break;
        }
        case ConsoleLine::Member:
            drawConsoleParts(painter, area, {{index.data(ConsoleKeyRole).toString(), ConsoleColours::key(), mono},
                                             {": ", ConsoleColours::quiet(), mono},
                                             {index.data(ConsoleValueRole).toString(), valueColour(index), mono}});
            break;
        case ConsoleLine::Text:
            drawConsoleParts(painter, area, {{index.data(Qt::DisplayRole).toString(), ConsoleColours::text(), mono}});
            break;
        case ConsoleLine::Note:
            drawConsoleParts(painter, area, {{index.data(Qt::DisplayRole).toString(), index.data(ConsoleStateRole).toInt() ? ConsoleColours::text() : ConsoleColours::key(), consoleTextFont(13)}});
            break;
        }
        painter->restore();
    }
private:
    void play(int ms) { if (walletAmountsHidden()) motion_->finish(); else motion_->play(ms, QEasingCurve::Linear); }
    // Its place under the command; the lines above it, older, do not take part.
    int order(const QRect& line) const
    {
        const auto entry = view_->visualRect(asked_);
        return line.top() <= entry.top() ? -10 : (line.top() - entry.bottom()) / 23;
    }
    QRect moving() const
    {
        const auto entry = view_->visualRect(asked_);
        return answered_ ? QRect(0, entry.top(), view_->viewport()->width(), view_->viewport()->height() - entry.top()) : QRect(0, entry.top(), view_->viewport()->width(), entry.height());
    }
    void drawLine(QPainter* p, const QRectF& row, qreal ms) const
    {
        constexpr qreal Waits = .32;
        const qreal left = row.left() + 4, wide = row.width() - 12, y = row.bottom() - 1;
        const auto line = [&](qreal from, qreal to, const QColor& color) {
            const QRectF drawn(left + wide * from, y - 1, wide * (to - from), 2);
            QLinearGradient thread(drawn.topLeft(), drawn.topRight()); // brighter where it goes
            thread.setColorAt(0, motion::faded(color, .35));
            thread.setColorAt(.85, color);
            thread.setColorAt(1, motion::faded(QColor("#f2fffb"), color.alphaF()));
            p->fillRect(drawn, thread);
            if (to > from && to < 1) motion::drawGlow(*p, drawn.topRight() + QPointF(0, 1), 9, color, .9);
        };
        if (!answered_) return line(0, Waits * motion::soft(ms / OutMs), ConsoleColours::number());
        const qreal back = motion::soft(ms / 300);
        line(0, Waits, motion::faded(ConsoleColours::number(), 1 - back));
        line(Waits * (1 - back), motion::between(Waits, 1, back), motion::faded(failed_ ? ConsoleColours::warning() : ConsoleColours::accent(), (back > 0 ? 1 : 0) * (1 - motion::part(ms, 400, BackMs))));
    }
    QAbstractItemView* view_;
    motion::Motion* motion_;
    QPersistentModelIndex asked_; // the command that waits, or whose answer has just come
    bool answered_{}, failed_{};
    static QColor valueColour(const QModelIndex& index)
    {
        if (ConsoleEntryState(index.data(ConsoleStateRole).toInt()) == ConsoleEntryState::Failed) return ConsoleColours::text();
        switch (ConsoleJsonNode::Kind(index.data(ConsoleJsonKindRole).toInt())) {
        case ConsoleJsonNode::String: return ConsoleColours::string();
        case ConsoleJsonNode::Number: return ConsoleColours::number();
        case ConsoleJsonNode::Literal: return index.data(ConsoleValueRole).toString() == "null" ? ConsoleColours::quiet() : ConsoleColours::literal();
        default: return ConsoleColours::quiet();
        }
    }
};

// The output tree draws its own fold arrows, in the wallet's colours.
class ConsoleOutputTree final : public openPart::Tree {
public:
    using Tree::Tree;
    std::function<void()> onCopy;  // Ctrl+C on a line
protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        if (onCopy && event->matches(QKeySequence::Copy)) { onCopy(); event->accept(); return; }
        QTreeWidget::keyPressEvent(event);
    }
    void drawBranches(QPainter* painter, const QRect& rect, const QModelIndex& index) const override
    {
        if (selectionModel()->isSelected(index)) painter->fillRect(rect, ConsoleColours::selected());
        if (!model()->hasChildren(index)) return;
        const QRectF cell(rect.right() - indentation() + 1, rect.top(), indentation(), rect.height());
        const auto c = cell.center();
        QPainterPath arrow;
        if (isExpanded(index)) { arrow.moveTo(c + QPointF(-4, -2)); arrow.lineTo(c + QPointF(4, -2)); arrow.lineTo(c + QPointF(0, 3)); }
        else { arrow.moveTo(c + QPointF(-2, -4)); arrow.lineTo(c + QPointF(3, 0)); arrow.lineTo(c + QPointF(-2, 4)); }
        arrow.closeSubpath();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->fillPath(arrow, ConsoleColours::key());
        painter->restore();
    }
};

// The command line. A completion only writes the command: it never emits returnPressed nor runs anything.
class ConsoleMethodEdit final : public QLineEdit {
public:
    using QLineEdit::QLineEdit;
    std::function<void(const QString&)> insertCompletion;
    std::function<bool(int key)> keyAction;  // arrows, F1, Tab without the list: true when handled
protected:
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (completer() && completer()->popup()->isVisible()) {
                if (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
                    const auto index = completer()->popup()->currentIndex();
                    const auto text = index.isValid() ? index.data(Qt::EditRole).toString() : completer()->currentCompletion();
                    if (!text.isEmpty()) { if (insertCompletion) insertCompletion(text); else setText(text); }
                    completer()->popup()->hide();
                    key->accept();
                    return true;
                }
            } else if (keyAction && key->modifiers() == Qt::NoModifier &&
                       (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down || key->key() == Qt::Key_F1 || key->key() == Qt::Key_Tab)) {
                if (keyAction(key->key())) { key->accept(); return true; }
            }
        }
        return QLineEdit::event(event);
    }
};

class WalletConsoleView final : public QWidget {
public:
    using Reply = std::function<void(QByteArray, QString)>;
    using Request = std::function<void(QString, QByteArray, bool, Reply)>;
    static constexpr qsizetype HeldBytesLimit = 2 * 1024 * 1024;  // raw replies kept for copies
    static constexpr int HeldLinesLimit = 30000;                  // lines of the output tree
    static constexpr int HistoryLimit = 200;

    explicit WalletConsoleView(Request request, QWidget* parent = nullptr) : QWidget(parent), request_(std::move(request))
    {
        setObjectName("pgn-console");
        setStyleSheet(WalletAccountStyle() + QStringLiteral(
            "QLineEdit#pgn-console-method{font:14px 'Cascadia Mono','Consolas',monospace;}"
            "QComboBox#pgn-console-scope,QComboBox#pgn-console-scope QAbstractItemView{font:13px 'Segoe UI';}"
            "QLabel#pgn-console-hint{font:13px 'Segoe UI';color:#9fc4c4;}"
            "QLabel#pgn-console-status{font:12px 'Segoe UI';color:#6f9296;}"
            "QLabel#pgn-console-status[tone=\"warning\"]{color:#ffad4a;}"
            "QLabel#pgn-console-reference-hint{font:12px 'Segoe UI';color:#6f9296;}"
            "QTreeWidget#pgn-console-output{background:#03131a;border:1px solid #17434d;border-radius:8px;padding:4px 0;outline:0;}"
            "QTreeWidget#pgn-console-output::item{padding:0;border:0;}"
            "QTreeWidget#pgn-console-output::item:selected{background:#0d4948;}"
            "QTreeWidget#pgn-console-output::item:hover:!selected{background:#0a2830;}"
            "QFrame#pgn-console-reference{background:#03131a;border:1px solid #17434d;border-radius:8px;}"
            "QListWidget#pgn-console-pgn-commands{background:transparent;border:0;outline:0;}"
            "QMenu{background:#061a22;color:#e8fffb;border:1px solid #2a737e;padding:4px;font:13px 'Segoe UI';}"
            "QMenu::item{padding:6px 22px;} QMenu::item:selected{background:#0d4948;}"
            "QMenu::item:disabled{color:#6f9296;} QMenu::separator{height:1px;background:#17434d;margin:4px 8px;}"));
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(16, 12, 16, 10);
        box->setSpacing(8);

        auto* row = new QHBoxLayout;
        row->setSpacing(8);
        scope_ = new QComboBox;
        scope_->setObjectName("pgn-console-scope");
        scope_->addItems({"Node", "Displayed wallet"});
        scope_->setToolTip("Where the command runs: the node, or the wallet shown in the Wallet tab.");
        row->addWidget(scope_);
        method_ = new ConsoleMethodEdit;
        method_->setObjectName("pgn-console-method");
        method_->setPlaceholderText("Type a command · getblockchaininfo · getpgnworkview tickets 0 10");
        method_->setMaxLength(65536 + 64);
        method_->setAccessibleName("Console command");
        row->addWidget(method_, 1);
        execute_ = new QPushButton("Execute");
        execute_->setObjectName("pgn-console-execute");
        execute_->setProperty("pgn_primary", true);
        execute_->setToolTip("Run the command (Enter)");
        new LoadingOutline(execute_, [this] { return busy_ ? QStringLiteral("Running\u2026") : QString{}; });
        row->addWidget(execute_);
        copy_ = new QPushButton("Copy result");
        copy_->setObjectName("pgn-console-copy");
        copy_->setToolTip("Copy the selected result, or the latest one, as exact JSON (Ctrl+C copies the selected line)");
        copy_->setEnabled(false);
        row->addWidget(copy_);
        clear_ = new QPushButton("Clear");
        clear_->setObjectName("pgn-console-clear");
        clear_->setToolTip("Clear the output and the command line (Ctrl+L)");
        row->addWidget(clear_);
        box->addLayout(row);

        hint_ = new QLabel;
        hint_->setObjectName("pgn-console-hint");
        hint_->setTextFormat(Qt::RichText);
        hint_->setWordWrap(true);
        hint_->setMinimumHeight(QFontMetrics(consoleTextFont(13)).lineSpacing() * 2 + 4);
        hint_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        box->addWidget(hint_);

        auto* tools = new QHBoxLayout;
        tools->setSpacing(6);
        auto* tryCaption = new QLabel("Try");
        tryCaption->setStyleSheet(WalletCaptionStyle());
        tools->addWidget(tryCaption);
        int quickIndex = 0;
        for (const auto& quick : consoleQuickCommands()) {
            auto* chip = new ChartChip(quick.label, false);
            chip->setObjectName(QString("pgn-console-quick-%1").arg(quickIndex++));
            chip->setToolTip(QString("Runs %1%2 at once. It only reads.").arg(quick.line, quick.wallet ? " on the displayed wallet" : ""));
            connect(chip, &QPushButton::clicked, this, [this, quick] {
                if (busy_) return;
                scope_->setCurrentIndex(quick.wallet ? 1 : 0);
                method_->setText(quick.line);
                execute();
            });
            quick_.push_back(chip);
            tools->addWidget(chip);
        }
        tools->addStretch(1);
        referenceToggle_ = new ChartChip("PGN commands", true);
        referenceToggle_->setObjectName("pgn-console-reference-toggle");
        referenceToggle_->setToolTip("Show or hide the list of PGN commands");
        tools->addWidget(referenceToggle_);
        box->addLayout(tools);

        auto* body = new QHBoxLayout;
        body->setSpacing(10);
        output_ = new ConsoleOutputTree;
        output_->setObjectName("pgn-console-output");
        output_->setHeaderHidden(true);
        output_->setColumnCount(1);
        output_->setIndentation(18);
        output_->setUniformRowHeights(false);
        lines_ = new ConsoleOutputDelegate(output_);
        output_->setItemDelegate(lines_);
        output_->setMouseTracking(true);
        output_->setSelectionMode(QAbstractItemView::SingleSelection);
        output_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        output_->setContextMenuPolicy(Qt::CustomContextMenu);
        output_->setAccessibleName("Console output");
        body->addWidget(output_, 1);

        reference_ = new QFrame;
        reference_->setObjectName("pgn-console-reference");
        reference_->setFixedWidth(300);
        auto* referenceBox = new QVBoxLayout(reference_);
        referenceBox->setContentsMargins(12, 10, 6, 8);
        referenceBox->setSpacing(4);
        auto* referenceTitle = new QLabel("PGN commands");
        referenceTitle->setStyleSheet(WalletCaptionStyle());
        referenceBox->addWidget(referenceTitle);
        auto* referenceHint = new QLabel("They only read. Click one to write it on the command line; its help shows below it.");
        referenceHint->setObjectName("pgn-console-reference-hint");
        referenceHint->setWordWrap(true);
        referenceBox->addWidget(referenceHint);
        auto* pgnList = new QListWidget;
        pgnList->setObjectName("pgn-console-pgn-commands");
        pgnList->setItemDelegate(new ConsoleCommandDelegate(true, pgnList));
        pgnList->setMouseTracking(true);
        pgnList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        pgnList->setResizeMode(QListView::Adjust);   // row heights follow the wrapped summaries at the real width
        for (const auto& name : pgnConsoleCommands()) {
            const auto* help = consoleCommandHelp(name);
            auto* item = new QListWidgetItem(name, pgnList);
            item->setData(ConsoleSummaryRole, help->summary);
            item->setData(ConsolePgnRole, true);
            item->setToolTip(signatureText(*help) + "\n" + help->summary);
        }
        connect(pgnList, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
            if (busy_) return;
            writeCommand(item->text());
            method_->setFocus();
        });
        referenceBox->addWidget(pgnList, 1);
        body->addWidget(reference_);
        box->addLayout(body, 1);

        status_ = new QLabel;
        status_->setObjectName("pgn-console-status");
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        box->addWidget(status_);
        setStatus("Commands run only when you press Enter or Execute. The output stays in this window.");

        // Completion of command names, each with its summary.
        completionModel_ = new QStandardItemModel(this);
        setCatalogue(bundledCoreConsoleCommands());
        auto* complete = new QCompleter(completionModel_, method_);
        complete->setObjectName("pgn-console-completer");
        complete->setCaseSensitivity(Qt::CaseInsensitive);
        complete->setFilterMode(Qt::MatchStartsWith);
        complete->setModelSorting(QCompleter::CaseInsensitivelySortedModel);
        complete->setMaxVisibleItems(10);
        complete->setCompletionMode(QCompleter::PopupCompletion);
        method_->setCompleter(complete);
        complete->popup()->setItemDelegate(new ConsoleCommandDelegate(false, complete->popup()));
        complete->popup()->setMouseTracking(true);
        complete->popup()->setStyleSheet(
            "QAbstractItemView{background:#061a22;color:#e8fffb;border:1px solid #2a737e;outline:0;}"
            "QScrollBar:vertical{background:#03131a;width:11px;margin:2px;}"
            "QScrollBar::handle:vertical{background:#23606a;border-radius:4px;min-height:24px;}"
            "QScrollBar::handle:vertical:hover{background:#45a999;}"
            "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"
            "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent;}");
        connect(complete, qOverload<const QString&>(&QCompleter::activated), this, [this](const QString& name) { writeCommand(name); });
        method_->insertCompletion = [this](const QString& name) { writeCommand(name); };
        method_->keyAction = [this](int key) { return keyAction(key); };

        connect(execute_, &QPushButton::clicked, this, [this] { execute(); });
        connect(method_, &QLineEdit::returnPressed, this, [this] { execute(); });
        connect(method_, &QLineEdit::textChanged, this, [this] { cancelConfirmation(); refreshHint(); });
        connect(method_, &QLineEdit::textEdited, this, [this] { historyAt_ = -1; });
        connect(method_, &QLineEdit::cursorPositionChanged, this, [this] { refreshHint(); });
        connect(scope_, &QComboBox::currentIndexChanged, this, [this] { cancelConfirmation(); refreshHint(); });
        connect(clear_, &QPushButton::clicked, this, [this] { clear(); });
        connect(copy_, &QPushButton::clicked, this, [this] { copyResult(selectedEntry()); });
        connect(referenceToggle_, &QPushButton::toggled, this, [this](bool on) { reference_->setVisible(on); });
        connect(referenceToggle_, &QPushButton::clicked, this, [this] { referenceChosen_ = true; });
        connect(output_, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& at) { contextMenu(at); });
        connect(output_, &QTreeWidget::currentItemChanged, this, [this] { refreshCopy(); });
        output_->onCopy = [this] { copyValue(output_->currentItem()); };
        auto* clearShortcut = new QShortcut(QKeySequence("Ctrl+L"), this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
        connect(clearShortcut, &QShortcut::activated, this, [this] { if (!busy_) clear(); });
        welcome();
        refreshHint();
    }

    void execute()
    {
        if (busy_) return;
        const auto line = method_->text();
        const auto parsed = parseConsoleCommandLine(line);
        if (parsed.method.isEmpty()) { setStatus("Type a command first, for example getblockchaininfo.", true); return; }
        if (!parsed.error.isEmpty()) { setStatus(parsed.error + ". Nothing was sent.", true); return; }
        const auto error = pgn::wallet::validateConsoleCommand(parsed.method, parsed.parameters);
        if (!error.isEmpty()) { setStatus(error + ". Nothing was sent.", true); return; }
        const bool wallet = scope_->currentIndex() == 1;
        const auto change = consoleCommandWarning(parsed.method, parsed.parameters);
        const auto confirmation = QString::number(wallet) + '\n' + line;
        if (!change.isEmpty() && pendingConfirmation_ != confirmation) {
            pendingConfirmation_ = confirmation;
            execute_->setText("Confirm");
            setStatus(QString("%1 %2. Press Execute again to run it, or change the command to cancel.").arg(parsed.method, change), true);
            return;
        }
        cancelConfirmation();
        remember(line);
        run(parsed.method, parsed.parameters, wallet);
    }

private:
    // ---- command line -------------------------------------------------------------------------------------------
    void setCatalogue(QStringList names)
    {
        names.removeDuplicates();
        names.sort(Qt::CaseInsensitive);
        names_ = names;
        completionModel_->clear();
        for (const auto& name : names) {
            auto* item = new QStandardItem(name);
            if (const auto* help = consoleCommandHelp(name)) {
                item->setData(help->summary, ConsoleSummaryRole);
                item->setData(help->pgn, ConsolePgnRole);
            } else item->setData(name.startsWith("getpgn") || name.startsWith("pgn"), ConsolePgnRole);
            completionModel_->appendRow(item);
        }
    }
    // Writes a command name; a space follows when the command takes arguments.
    void writeCommand(const QString& name)
    {
        const auto* help = consoleCommandHelp(name);
        method_->setText(help && !help->arguments.empty() ? name + ' ' : name);
        method_->setCursorPosition(method_->text().size());
    }
    bool keyAction(int key)
    {
        if (key == Qt::Key_Up || key == Qt::Key_Down) { recall(key == Qt::Key_Up ? -1 : 1); return true; }
        if (key == Qt::Key_F1) { showHelp(); return true; }
        if (key == Qt::Key_Tab) {
            const auto parsed = parseConsoleCommandLine(method_->text());
            if (parsed.method.isEmpty() || !parsed.arguments.empty() || method_->cursorPosition() > parsed.methodSpan.end) return false;
            method_->completer()->setCompletionPrefix(parsed.method);
            if (method_->completer()->completionCount() == 1) { writeCommand(method_->completer()->currentCompletion()); return true; }
            if (method_->completer()->completionCount() > 1) method_->completer()->complete();
            return true;
        }
        return false;
    }
    void showHelp()
    {
        if (busy_) return;
        const auto method = parseConsoleCommandLine(method_->text()).method;
        run("help", method.isEmpty() ? QByteArray("[]") : "[" + consoleJsonString(method) + "]", false);
    }
    void remember(const QString& line)
    {
        const auto kept = consoleHistoryLine(line);
        if (!kept.isEmpty() && (history_.isEmpty() || history_.last() != kept)) history_.append(kept);
        while (history_.size() > HistoryLimit) history_.removeFirst();
        historyAt_ = -1;
    }
    void recall(int step)
    {
        if (history_.isEmpty()) return;
        if (historyAt_ < 0) {
            if (step > 0) return;
            draft_ = method_->text();
            historyAt_ = int(history_.size());
        }
        historyAt_ += step;
        if (historyAt_ < 0) historyAt_ = 0;
        if (historyAt_ >= history_.size()) { historyAt_ = -1; method_->setText(draft_); return; }
        method_->setText(history_[historyAt_]);
        method_->setCursorPosition(method_->text().size());
    }
    void cancelConfirmation()
    {
        if (pendingConfirmation_.isEmpty()) return;
        pendingConfirmation_.clear();
        execute_->setText("Execute");
        setStatus("Commands run only when you press Enter or Execute.");
    }
    static QString signatureText(const ConsoleCommandHelp& help)
    {
        QString text = help.name;
        for (const auto& argument : help.arguments) text += ' ' + argument.name;
        return text;
    }
    // The help of the command being typed, the argument under the cursor in the accent colour.
    void refreshHint()
    {
        const auto line = method_->text();
        const auto parsed = parseConsoleCommandLine(line);
        const auto esc = [](const QString& text) { return text.toHtmlEscaped(); };
        const auto mono = [&](const QString& text, const char* colour) {
            return QString("<span style=\"font-family:'Cascadia Mono','Consolas',monospace;color:%1\">%2</span>").arg(colour, esc(text));
        };
        const auto quiet = [&](const QString& text) { return QString("<span style=\"color:#6f9296\">%1</span>").arg(esc(text)); };
        const auto warn = [&](const QString& text) { return QString("<span style=\"color:#ffad4a\">%1</span>").arg(esc(text)); };
        QString first, second;
        if (parsed.method.isEmpty()) {
            first = "Type a command, then its arguments separated by spaces. "
                    "<b>Tab</b> completes, <b>↑ ↓</b> bring back earlier commands, <b>F1</b> shows a command's full help.";
            second = quiet("Words are sent as text, numbers as numbers: put a number in quotes to send it as text. "
                           "Never run a command someone sent you unless you understand it.");
        } else {
            const auto* help = consoleCommandHelp(parsed.method);
            const auto cursor = method_->cursorPosition();
            int current = -1;
            if (cursor > parsed.methodSpan.end) {
                current = 0;
                for (const auto& span : parsed.arguments) { if (cursor > span.end) ++current; else break; }
            }
            if (help) {
                first = mono(help->name, "#e8fffb");
                for (int i = 0; i < int(help->arguments.size()); ++i)
                    first += "&nbsp;&nbsp;" + (i == current ? QString("<b>%1</b>").arg(mono(help->arguments[i].name, "#69efc5"))
                                                            : mono(help->arguments[i].name, "#9fc4c4"));
                first += "&nbsp;&nbsp;—&nbsp;" + esc(help->summary);
                if (current >= 0 && current < int(help->arguments.size()))
                    second = mono(help->arguments[current].name, "#69efc5") + "&nbsp;&nbsp;" + esc(help->arguments[current].detail);
                else if (current >= int(help->arguments.size()) && !help->arguments.empty())
                    second = quiet(QString("%1 takes no more arguments.").arg(help->name));
                else if (help->arguments.empty())
                    second = quiet(consoleCommandChange(help->name).isEmpty() ? "No arguments. Press Enter to run it." : "No arguments.");
                else second = quiet(QString("%1 argument%2. Press F1 for the full help.").arg(help->arguments.size()).arg(help->arguments.size() > 1 ? "s" : ""));
                if (help->wallet && scope_->currentIndex() == 0) second += "&nbsp;&nbsp;" + warn("Wallet command: choose Displayed wallet at the left.");
            } else if (names_.contains(parsed.method)) {
                first = mono(parsed.method, "#e8fffb") + "&nbsp;&nbsp;—&nbsp;Core command.";
                second = quiet("Press F1 for its full help, read from your node.");
            } else if (std::any_of(names_.cbegin(), names_.cend(), [&](const QString& name) { return name.startsWith(parsed.method); })) {
                first = mono(parsed.method, "#e8fffb") + "&nbsp;&nbsp;" + quiet("Keep typing, or press Tab to complete.");
            } else {
                const auto close = consoleSuggestion(parsed.method, names_);
                first = warn(QString("No command is called %1.").arg(parsed.method)) +
                        (close.isEmpty() ? QString() : "&nbsp;&nbsp;Did you mean " + mono(close, "#e8fffb") + "?");
                second = quiet("Type help, or press F1, to list every command.");
            }
            if (!parsed.error.isEmpty()) second = warn(parsed.error);
            const auto change = consoleCommandWarning(parsed.method, parsed.parameters);
            if (!change.isEmpty()) second = warn(QString("This command %1: Execute asks you to confirm.").arg(change)) +
                                            (second.isEmpty() ? QString() : "&nbsp;&nbsp;" + second);
            else if (consoleCommandHasSecrets(parsed.method)) second += "&nbsp;&nbsp;" + quiet("Its arguments are never kept in the history.");
        }
        hint_->setText(first + (second.isEmpty() ? QString() : "<br>" + second));
    }
    void setStatus(const QString& text, bool warning = false)
    {
        status_->setText(text);
        if (status_->property("tone").toString() != (warning ? "warning" : "")) {
            status_->setProperty("tone", warning ? "warning" : "");
            status_->style()->unpolish(status_);
            status_->style()->polish(status_);
        }
    }
    void setBusy(bool busy)
    {
        busy_ = busy;
        const bool focused = method_->hasFocus();
        for (auto* widget : std::array<QWidget*, 4>{scope_, method_, execute_, clear_}) widget->setEnabled(!busy);
        for (auto* chip : quick_) chip->setEnabled(!busy);
        if (!busy && focused) method_->setFocus();
        refreshCopy();
    }

    // ---- running --------------------------------------------------------------------------------------------------
    void run(const QString& method, const QByteArray& parameters, bool wallet)
    {
        setBusy(true);
        setStatus("Running " + method + "…");
        const bool fullHelp = method == "help" && QJsonDocument::fromJson(parameters).array().isEmpty();
        auto* entry = new QTreeWidgetItem(output_);
        entry->setData(0, ConsoleKindRole, int(ConsoleLine::Entry));
        entry->setData(0, ConsoleKeyRole, method);
        entry->setData(0, ConsoleStateRole, int(ConsoleEntryState::Running));
        entry->setData(0, ConsoleMetaRole, QString("%1 · %2 · running…").arg(wallet ? "Displayed wallet" : "Node", QTime::currentTime().toString("HH:mm:ss")));
        entry->setText(0, method);
        for (int i = 0; i + 1 < output_->topLevelItemCount(); ++i) output_->topLevelItem(i)->setExpanded(false);
        output_->scrollToItem(entry);
        lines_->sent(output_->indexFromItem(entry));
        ++heldLines_;
        QElapsedTimer elapsed;
        elapsed.start();
        QPointer<WalletConsoleView> weak(this);
        request_(method, parameters, wallet, [weak, entry, method, wallet, fullHelp, elapsed](QByteArray bytes, QString error) {
            if (!weak) return;
            weak->finish(entry, method, wallet, fullHelp, elapsed.elapsed(), bytes, error);
        });
    }
    void finish(QTreeWidgetItem* entry, const QString& method, bool wallet, bool fullHelp, qint64 ms, const QByteArray& bytes, const QString& error)
    {
        setBusy(false);
        const auto meta = QString("%1 · %2 · %3 ms").arg(wallet ? "Displayed wallet" : "Node", QTime::currentTime().toString("HH:mm:ss")).arg(ms);
        entry->setData(0, ConsoleMetaRole, meta);
        auto result = error.isEmpty() ? consoleReplyResult(bytes) : std::nullopt;
        // Core 1.0.31 answers "Unreachable code" to help alone (24 Dec 2026): the list Horizon holds stands in for it.
        if (!result && fullHelp && error.contains("Unreachable code")) result = consoleJsonString(knownCommandsHelp());
        if (!result) {
            const auto failure = error.isEmpty() ? ConsoleFailure{"The node's answer could not be read.", {}}
                                                 : explainConsoleFailure(method, error.left(4000), names_);
            entry->setData(0, ConsoleStateRole, int(ConsoleEntryState::Failed));
            entry->setData(0, ConsoleValueRole, failure.title);
            entry->setText(0, method + " failed: " + failure.title);
            for (const auto& line : failure.detail.split('\n', Qt::SkipEmptyParts)) {
                auto* note = new QTreeWidgetItem(entry);
                note->setData(0, ConsoleKindRole, int(ConsoleLine::Note));
                note->setData(0, ConsoleStateRole, 1);
                note->setText(0, line);
                ++heldLines_;
            }
            entry->setExpanded(true);
            setStatus("Command failed: " + failure.title, true);
        } else {
            entry->setData(0, ConsoleStateRole, int(ConsoleEntryState::Done));
            entry->setData(0, ConsoleRawRole, *result);
            heldBytes_ += result->size();
            present(entry, *result);
            setStatus(QString("%1 completed in %2 ms. Right-click a line to copy it.").arg(method).arg(ms));
            if (fullHelp) refreshCatalogueFromHelp(*result);
        }
        trim();
        output_->setCurrentItem(entry);
        output_->scrollToItem(entry, QAbstractItemView::PositionAtTop);
        lines_->answered(output_->indexFromItem(entry), !result);
        refreshCopy();
        setProperty("pgn_console_held_bytes", heldBytes_);
        setProperty("pgn_console_held_lines", heldLines_);
    }
    QString knownCommandsHelp() const
    {
        QStringList pgn{"== PGN =="}, core{"", "== Core =="};
        for (const auto& name : names_) {
            const auto* known = consoleCommandHelp(name);
            const auto line = known ? name + "  " + known->summary : name;
            (known && known->pgn ? pgn : core) << line;
        }
        return (pgn + core).join('\n');
    }
    void refreshCatalogueFromHelp(const QByteArray& result)
    {
        ConsoleJsonNode node;
        ConsoleJsonReader reader(result, 1);
        if (!reader.read(node) || node.kind != ConsoleJsonNode::String || node.text.size() > 262144) return;
        QStringList names;
        const QRegularExpression pattern("^([a-z][a-z0-9_]{0,63})(?:\\s|$)");
        for (const auto& line : node.text.split('\n')) {
            const auto match = pattern.match(line);
            if (match.hasMatch()) names.append(match.captured(1));
            if (names.size() > 1024) return;
        }
        if (!names.isEmpty()) setCatalogue(names);
    }
    static QString valueText(const ConsoleJsonNode& node)
    {
        switch (node.kind) {
        case ConsoleJsonNode::Object: return node.count ? QString("{ %1 key%2 }").arg(node.count).arg(node.count > 1 ? "s" : "") : QString("{ }");
        case ConsoleJsonNode::Array: return node.count ? QString("[ %1 item%2 ]").arg(node.count).arg(node.count > 1 ? "s" : "") : QString("[ ]");
        case ConsoleJsonNode::String: {
            auto text = node.text.section('\n', 0, 0);
            const bool more = text.size() != node.text.size() || text.size() > 400;
            return '"' + text.left(400) + (more ? "…" : "") + '"';
        }
        default: return node.text;
        }
    }
    void addNode(QTreeWidgetItem* parent, const ConsoleJsonNode& node)
    {
        auto* item = new QTreeWidgetItem(parent);
        const auto value = valueText(node);
        item->setData(0, ConsoleKindRole, int(ConsoleLine::Member));
        item->setData(0, ConsoleKeyRole, node.key);
        item->setData(0, ConsoleValueRole, value);
        item->setData(0, ConsoleJsonKindRole, int(node.kind));
        item->setData(0, ConsoleBeginRole, node.begin);
        item->setData(0, ConsoleEndRole, node.end);
        item->setText(0, node.key + ": " + value);
        if (node.kind == ConsoleJsonNode::String && (node.text.size() > 80 || node.text.contains('\n'))) item->setToolTip(0, plainTip(node.text.left(4000))); // a peer chooses the name of its software
        ++heldLines_;
        for (const auto& child : node.children) addNode(item, child);
        addOmitted(item, node);
    }
    void addOmitted(QTreeWidgetItem* parent, const ConsoleJsonNode& node)
    {
        const auto omitted = node.count - qsizetype(node.children.size());
        if (omitted <= 0 || (node.kind != ConsoleJsonNode::Object && node.kind != ConsoleJsonNode::Array)) return;
        auto* note = new QTreeWidgetItem(parent);
        note->setData(0, ConsoleKindRole, int(ConsoleLine::Note));
        note->setText(0, QString("… %1 more not shown here. Copy the result to get all of it.").arg(omitted));
        ++heldLines_;
    }
    void present(QTreeWidgetItem* entry, const QByteArray& result)
    {
        ConsoleJsonNode root;
        ConsoleJsonReader reader(result);
        if (!reader.read(root)) {
            auto* text = new QTreeWidgetItem(entry);
            text->setData(0, ConsoleKindRole, int(ConsoleLine::Text));
            text->setText(0, pgn::wallet::formatConsoleJson(result).left(4000));
            ++heldLines_;
            entry->setExpanded(true);
            return;
        }
        entry->setData(0, ConsoleJsonKindRole, int(root.kind));
        if (root.kind == ConsoleJsonNode::String) {
            const auto lines = root.text.split('\n');
            entry->setData(0, ConsoleValueRole, lines.size() > 1 ? QString("text · %1 lines").arg(lines.size()) : valueText(root));
            if (lines.size() > 1) {
                entry->setData(0, ConsoleJsonKindRole, int(ConsoleJsonNode::Object));  // quiet colour for the count
                for (int i = 0; i < lines.size() && i < 4000; ++i) {
                    auto* text = new QTreeWidgetItem(entry);
                    text->setData(0, ConsoleKindRole, int(ConsoleLine::Text));
                    text->setText(0, lines[i]);
                    ++heldLines_;
                }
            }
        } else if (root.kind == ConsoleJsonNode::Object || root.kind == ConsoleJsonNode::Array) {
            entry->setData(0, ConsoleValueRole, valueText(root));
            for (const auto& child : root.children) addNode(entry, child);
            addOmitted(entry, root);
        } else entry->setData(0, ConsoleValueRole, root.text);
        entry->setText(0, entry->data(0, ConsoleKeyRole).toString() + " " + entry->data(0, ConsoleValueRole).toString());
        // Small answers open completely; large ones show their first level.
        if (countLines(entry) <= 80) expandAll(entry);
        else entry->setExpanded(true);
    }
    void expandAll(QTreeWidgetItem* item)
    {
        item->setExpanded(true);
        for (int i = 0; i < item->childCount(); ++i) expandAll(item->child(i));
    }
    void collapseAll(QTreeWidgetItem* item)
    {
        for (int i = 0; i < item->childCount(); ++i) collapseAll(item->child(i));
        item->setExpanded(false);
    }
    static int countLines(QTreeWidgetItem* item)
    {
        int lines = 1;
        for (int i = 0; i < item->childCount(); ++i) lines += countLines(item->child(i));
        return lines;
    }
    // Oldest answers go first when the output passes its bounds; the newest always stays.
    void trim()
    {
        bool trimmed = false;
        while ((heldBytes_ > HeldBytesLimit || heldLines_ > HeldLinesLimit) && output_->topLevelItemCount() > 1) {
            auto* oldest = output_->takeTopLevelItem(0);
            heldBytes_ -= oldest->data(0, ConsoleRawRole).toByteArray().size();
            heldLines_ -= countLines(oldest);
            delete oldest;
            trimmed = true;
        }
        if (trimmed && !output_->topLevelItem(0)->data(0, ConsoleMetaRole).toString().isEmpty()) {
            auto* note = new QTreeWidgetItem;
            note->setData(0, ConsoleKindRole, int(ConsoleLine::Note));
            note->setText(0, "Earlier output cleared to keep this session within its memory limit.");
            output_->insertTopLevelItem(0, note);
            ++heldLines_;
        }
    }

    // ---- output: copy, menu, clear ----------------------------------------------------------------------------------
    static QTreeWidgetItem* entryOf(QTreeWidgetItem* item)
    {
        while (item && item->parent()) item = item->parent();
        return item;
    }
    QTreeWidgetItem* selectedEntry() const
    {
        if (auto* entry = entryOf(output_->currentItem()); entry && !entry->data(0, ConsoleRawRole).toByteArray().isEmpty()) return entry;
        for (int i = output_->topLevelItemCount() - 1; i >= 0; --i)
            if (!output_->topLevelItem(i)->data(0, ConsoleRawRole).toByteArray().isEmpty()) return output_->topLevelItem(i);
        return nullptr;
    }
    void refreshCopy() { copy_->setEnabled(!busy_ && selectedEntry()); }
    void copyText(const QString& text, const QString& what)
    {
        QGuiApplication::clipboard()->setText(text);
        setProperty("pgn_console_copied", text);
        setStatus(QString("%1 copied · %2 characters.").arg(what, QLocale().toString(text.size())));
    }
    void copyResult(QTreeWidgetItem* entry)
    {
        if (!entry) return;
        const auto raw = entry->data(0, ConsoleRawRole).toByteArray();
        if (raw.isEmpty()) return;
        ConsoleJsonNode node;
        ConsoleJsonReader reader(raw, 1);
        if (reader.read(node) && node.kind == ConsoleJsonNode::String) copyText(node.text, "Result");
        else copyText(pgn::wallet::formatConsoleJson(raw), "Result");
    }
    // A JSON line copies its exact value; a text or note line copies its text; a command line copies its result.
    void copyValue(QTreeWidgetItem* item)
    {
        if (!item) return;
        const auto kind = ConsoleLine(item->data(0, ConsoleKindRole).toInt());
        if (kind == ConsoleLine::Entry) {
            if (!item->data(0, ConsoleRawRole).toByteArray().isEmpty()) copyResult(item);
            else copyText(item->text(0), "Line");
            return;
        }
        if (kind != ConsoleLine::Member) { copyText(item->text(0), "Line"); return; }
        const auto raw = entryOf(item)->data(0, ConsoleRawRole).toByteArray();
        const auto begin = item->data(0, ConsoleBeginRole).toLongLong(), end = item->data(0, ConsoleEndRole).toLongLong();
        if (begin < 0 || end > raw.size() || end <= begin) return;
        const auto slice = raw.mid(begin, end - begin);
        const auto json = ConsoleJsonNode::Kind(item->data(0, ConsoleJsonKindRole).toInt());
        if (json == ConsoleJsonNode::String) {
            ConsoleJsonNode node;
            ConsoleJsonReader reader(slice, 1);
            if (reader.read(node)) copyText(node.text, "Value");
        } else copyText(json == ConsoleJsonNode::Object || json == ConsoleJsonNode::Array ? pgn::wallet::formatConsoleJson(slice) : QString::fromUtf8(slice), "Value");
    }
    void contextMenu(const QPoint& at)
    {
        auto* item = output_->itemAt(at);
        if (!item) return;
        output_->setCurrentItem(item);
        auto* entry = entryOf(item);
        const bool result = !entry->data(0, ConsoleRawRole).toByteArray().isEmpty();
        QMenu menu(this);
        menu.addAction(ConsoleLine(item->data(0, ConsoleKindRole).toInt()) == ConsoleLine::Member ? "Copy value" : "Copy line", this, [this, item] { copyValue(item); });
        menu.addAction("Copy result", this, [this, entry] { copyResult(entry); })->setEnabled(result);
        menu.addSeparator();
        menu.addAction("Expand all", this, [this, entry] { expandAll(entry); });
        menu.addAction("Collapse all", this, [this, entry] { collapseAll(entry); });
        menu.exec(output_->viewport()->mapToGlobal(at));
    }
    void welcome()
    {
        for (const auto& line : {QString("PGN Core console. Type a command and press Enter; each answer appears here as a tree you can fold and copy."),
                                 QString("Every Core command runs here, on your own node. One that changes something or shows private keys asks you to confirm first."),
                                 QString("Warning: scammers tell people to type commands here to steal their coins. Never run a command someone sent you unless you understand it.")}) {
            auto* note = new QTreeWidgetItem(output_);
            note->setData(0, ConsoleKindRole, int(ConsoleLine::Note));
            note->setFlags(Qt::ItemIsEnabled);
            note->setText(0, line);
            ++heldLines_;
        }
        setProperty("pgn_console_held_lines", heldLines_);
    }
    void clear()
    {
        output_->clear();
        method_->clear();
        heldBytes_ = 0;
        heldLines_ = 0;
        setProperty("pgn_console_held_bytes", heldBytes_);
        setProperty("pgn_console_held_lines", heldLines_);
        welcome();
        refreshCopy();
        setStatus("Output cleared.");
    }
protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        if (!referenceChosen_) {
            const bool wide = width() >= 1040;
            reference_->setVisible(wide);
            const QSignalBlocker block(referenceToggle_);
            referenceToggle_->setChecked(wide);
        }
    }
private:
    Request request_;
    QStandardItemModel* completionModel_{};
    QStringList names_, history_;
    QString draft_, pendingConfirmation_;
    int historyAt_{-1};
    QComboBox* scope_{};
    ConsoleMethodEdit* method_{};
    QLabel *hint_{}, *status_{};
    QPushButton *execute_{}, *copy_{}, *clear_{}, *referenceToggle_{};
    std::vector<QPushButton*> quick_;
    ConsoleOutputTree* output_{};
    ConsoleOutputDelegate* lines_{};
    QFrame* reference_{};
    qsizetype heldBytes_{};
    int heldLines_{};
    bool busy_{}, referenceChosen_{};
};
}
