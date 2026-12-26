#pragma once
#include "ui/date_text.h"
#include "ui/dialog_style.h"
#include "ui/wallet_motion.h"
#include "ui/wallet_style.h"
#include "wallet/exact_rpc_money.h"
#include <QTextDocumentFragment>
#include <QMouseEvent>
#include <QMenu>
#include <QKeyEvent>
#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimer>
#include <QStyle>
#include <QVBoxLayout>
#include <functional>
#include <optional>

// The small pieces the Wallet pages share: cards, notes, an address one can compare, an amount one can read.
namespace pgn::ui {

inline QString shownMoney(const QString& text) { return walletAmountsHidden() ? QStringLiteral("\u2022\u2022\u2022\u2022") : text; }
// The cells keep their sums, for the search and the export; only the screen is covered.
class WalletMoneyDelegate : public QStyledItemDelegate {
public:
    WalletMoneyDelegate(QSet<int> money, QObject* parent) : QStyledItemDelegate(parent), money_(std::move(money)) {}
    bool helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& option, const QModelIndex& index) override
    {
        return walletAmountsHidden() || QStyledItemDelegate::helpEvent(event, view, option, index); // the tips tell sums too
    }

protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (money_.contains(index.column())) option->text = shownMoney(option->text);
    }

private:
    const QSet<int> money_;
};

// An address is written in one piece, whole and in one colour (Alex, 24 Dec 2026). Where the line is too short it goes on
// below, at a break without width: nothing shows between two characters.
inline QString walletBreakable(const QString& address)
{
    QString text;
    for (qsizetype at = 0; at < address.size(); at += 4) text += (at ? QString(QChar(0x200b)) : QString{}) + address.mid(at, 4);
    return text;
}
// A label whose copies leave these breaks out: what is pasted is the address itself.
class WalletCodeLabel final : public QLabel {
public:
    explicit WalletCodeLabel(const QString& text = {}) : QLabel(text)
    {
        setWordWrap(true);
        setTextInteractionFlags(Qt::TextSelectableByMouse);
        setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
            QMenu menu(this);
            QObject::connect(menu.addAction("Copy"), &QAction::triggered, this, [this] { copy(QClipboard::Clipboard); });
            menu.exec(mapToGlobal(at));
        });
    }
    // The chosen part, or all of it when nothing is chosen
    void copy(QClipboard::Mode mode)
    {
        auto chosen = selectedText();
        if (chosen.isEmpty()) chosen = QTextDocumentFragment::fromHtml(text()).toPlainText();
        QGuiApplication::clipboard()->setText(chosen.remove(QChar(0x200b)), mode);
    }
protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        if (!event->matches(QKeySequence::Copy) || !hasSelectedText()) return QLabel::keyPressEvent(event);
        copy(QClipboard::Clipboard);
        event->accept();
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        QLabel::mouseReleaseEvent(event);
        if (hasSelectedText() && QGuiApplication::clipboard()->supportsSelection()) copy(QClipboard::Selection);
    }
};
// The whole coins large with their thousands apart, the ten decimals smaller: the size of a sum is read at a glance
// (bitcoin.design/guide/designing-products/units-and-symbols).
inline QString walletAmountHtml(qint64 atomic, const QString& unit, int large, int small)
{
    const auto text = wallet::formatAtomicPgn(atomic);
    const auto dot = text.indexOf('.');
    auto whole = dot < 0 ? text : text.left(dot);
    const auto decimals = dot < 0 ? QString{} : text.mid(dot);
    const auto gap = QStringLiteral("<span style='font-size:%1px'>&nbsp;</span>").arg(large / 3);
    const int first = whole.startsWith('-') ? 1 : 0;
    for (qsizetype at = whole.size() - 3; at > first; at -= 3) whole.insert(at, gap);
    return QStringLiteral("<span style='font-size:%1px'>%2</span><span style='font-size:%3px;color:#9fc4c4'>%4 %5</span>")
        .arg(large).arg(whole).arg(small).arg(decimals, unit);
}
inline QString walletMonoStyle(int px, const QString& color = QStringLiteral("#e8fffb"))
{
    return QStringLiteral("font:%1px 'Cascadia Mono','Consolas',monospace;color:%2;").arg(px).arg(color);
}
inline QString WalletPanelStyle()
{
    return WalletAccountStyle() + QStringLiteral(
        "QFrame[walletCard=\"true\"]{background:#061b22;border:1px solid #17434d;border-radius:8px;}"
        "QLabel[walletRole=\"title\"]{font:600 13px 'Segoe UI';color:#e8fffb;}"
        "QLabel[walletRole=\"value\"]{color:#e8fffb;}"
        "QLabel[walletRole=\"quiet\"]{font:12px 'Segoe UI';color:#7fa3a7;}"
        "QLabel[walletRole=\"good\"]{color:#69efc5;} QLabel[walletRole=\"attention\"]{color:#ffad4a;}"
        "QLabel[walletRole=\"chip\"],QLabel[walletRole=\"chip-attention\"]{font:12px 'Segoe UI';border:1px solid #23474b;border-radius:10px;padding:2px 9px;}"
        "QLabel[walletRole=\"chip-attention\"]{color:#ffad4a;border-color:#6b4a1f;}"
        "QLabel[walletRole=\"note\"]{color:#ffd9a6;background:#1a1408;border:0;border-left:3px solid #ffad4a;padding:7px 12px;}"
        "QLabel[walletRole=\"note-good\"]{color:#bdf5e2;background:#062420;border:0;border-left:3px solid #69efc5;padding:7px 12px;}"
        "QCheckBox{background:transparent;font:13px 'Segoe UI';color:#c9eee7;}"
        "QTabBar::tab{min-width:120px;}" // the pages of a wallet all show in a window 960 pixels wide
        "QPushButton[walletRole=\"link\"]{border:0;min-height:20px;padding:0 2px;color:#69efc5;}"
        "QPushButton[walletRole=\"choice\"]{border-radius:12px;min-height:22px;padding:0 12px;border:1px solid #23474b;color:#9fc4c4;background:transparent;}"
        "QPushButton[walletRole=\"choice\"]:hover{color:#e8fffb;border-color:#2a737e;}"
        "QPushButton[walletRole=\"choice\"]:checked{color:#e8fffb;border-color:#69efc5;background:#0a2f2e;}"
        "QPushButton[walletRole=\"link\"]:checked{color:#04161b;background:#69efc5;border-radius:4px;}"
        "QPushButton[walletRole=\"link\"]:hover{color:#e8fffb;background:transparent;}"
        "QWidget[walletPlain=\"true\"]{background:transparent;}"
        // border:0 makes every cell keep the padding, so a chosen row does not move its text.
        "QTableWidget::item{padding:5px 8px;border:0;}");
}
// The role chooses the look above; changing it on a visible label needs a new polish.
inline void setWalletRole(QWidget* widget, const char* role)
{
    if (widget->property("walletRole").toString() == QLatin1String(role)) return;
    widget->setProperty("walletRole", role);
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    QEvent changed(QEvent::StyleChange); // the new padding counts in the size of a label only after this
    QCoreApplication::sendEvent(widget, &changed);
    widget->updateGeometry();
}
inline QLabel* walletLabel(const QString& text, const char* role = nullptr)
{
    auto* label = new QLabel(text);
    label->setWordWrap(true);
    if (role) label->setProperty("walletRole", role);
    return label;
}
// The windows of the wallet are the windows of Horizon; only what they show is the wallet's own.
inline QString walletDialogStyle()
{
    return WalletPanelStyle() + dialogStyle() + QStringLiteral(
        "QLabel{font:13px 'Segoe UI';color:%1;}"
        "QLabel[horizonDialogText=\"title\"]{font:600 23px 'Segoe UI';color:%2;}"
        "QPushButton[pgn_primary=\"true\"]{background:%3;color:%4;border-color:%3;padding:0 12px;}"
        "QPushButton[pgn_primary=\"true\"]:hover{background:%5;border-color:%5;}"
        "QPushButton[pgn_primary=\"true\"]:disabled{background:%6;color:%1;border-color:%7;}")
        .arg(panelColor::Secondary, panelColor::Text, panelColor::Accent, panelColor::Surface, panelColor::AccentHover, panelColor::Raised, panelColor::Line);
}
inline QLabel* walletDialogTitle(const QString& text)
{
    auto* label = walletLabel(text);
    label->setProperty("horizonDialogText", "title");
    label->setTextFormat(Qt::PlainText);
    return label;
}
inline QFrame* walletCard()
{
    auto* card = new QFrame;
    card->setProperty("walletCard", true);
    return card;
}
inline QTableWidget* walletTable(const QStringList& labels, const QSet<int>& rightAligned)
{
    auto* table = new QTableWidget(0, labels.size());
    table->setHorizontalHeaderLabels(labels);
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    for (const int column : rightAligned)
        table->horizontalHeaderItem(column)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    table->horizontalHeader()->setHighlightSections(false);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(32);
    table->setShowGrid(false);
    table->setAlternatingRowColors(true);
    table->setWordWrap(false);
    table->setTextElideMode(Qt::ElideMiddle);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setTabKeyNavigation(false);
    table->setItemDelegate(new WalletMoneyDelegate(rightAligned, table));
    return table;
}
inline QString walletWhen(qint64 seconds)
{
    if (!seconds) return QStringLiteral("Time unavailable");
    const auto when = QDateTime::fromSecsSinceEpoch(seconds).toLocalTime();
    const auto days = when.date().daysTo(QDate::currentDate());
    const auto time = when.toString(QStringLiteral("HH:mm"));
    return days == 0 ? QStringLiteral("Today ") + time : days == 1 ? QStringLiteral("Yesterday ") + time
                                                                  : localDateText(seconds);
}
// A clock time today or tomorrow, a day further on: a wait is said in time, never in blocks.
inline QString walletClockWords(qint64 seconds)
{
    const auto at = QDateTime::fromSecsSinceEpoch(seconds).toLocalTime();
    const auto days = QDate::currentDate().daysTo(at.date());
    return days == 0 ? QStringLiteral("about ") + at.toString("HH:mm") : days == 1 ? QStringLiteral("tomorrow about ") + at.toString("HH:mm") : QStringLiteral("about ") + localDateText(seconds);
}
// A date shown as people say it and sorted as time.
class WalletWhenItem final : public QTableWidgetItem {
public:
    bool operator<(const QTableWidgetItem& other) const override { return data(Qt::UserRole).toLongLong() < other.data(Qt::UserRole).toLongLong(); }
};
// One line that says what has just happened, with the gesture that goes further or back. It stays until the next one.
class WalletNotice final : public QFrame {
public:
    WalletNotice()
    {
        setProperty("walletCard", true);
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(14, 5, 8, 5);
        text_ = walletLabel({}, "value");
        text_->setTextFormat(Qt::PlainText);
        text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        text_->setAccessibleName("What has just happened");
        row->addWidget(text_, 1);
        act_ = new QPushButton;
        act_->setObjectName("pgn-wallet-notice-act");
        act_->setProperty("walletRole", "link");
        act_->setCursor(Qt::PointingHandCursor);
        row->addWidget(act_);
        auto* close = new QPushButton(QStringLiteral("\u2715"));
        close->setProperty("walletRole", "link");
        close->setAccessibleName("Close this message");
        close->setCursor(Qt::PointingHandCursor);
        row->addWidget(close);
        connect(act_, &QPushButton::clicked, this, [this] { act(); });
        connect(close, &QPushButton::clicked, this, [this] { then_ = {}; hide(); });
        hide();
    }
    void say(const QString& text, const QString& action = {}, std::function<void()> then = {}, bool problem = false)
    {
        words_ = {};
        then_ = std::move(then);
        setWalletRole(text_, problem ? "attention" : "value");
        text_->setText(text);
        act_->setText(action);
        act_->setVisible(!action.isEmpty());
        show();
    }
    // With a sum in it: written again when the sums are covered or shown.
    void say(std::function<QString()> words, const QString& action = {}, std::function<void()> then = {}, bool problem = false)
    {
        say(words(), action, std::move(then), problem);
        words_ = std::move(words);
    }
    void redraw() { if (words_) text_->setText(words_()); }
    QString text() const { return isHidden() ? QString{} : text_->text(); }
    void act() { if (isHidden() || !then_) return; const auto then = std::exchange(then_, {}); then(); }
private:
    QLabel* text_{};
    QPushButton* act_{};
    std::function<void()> then_;
    std::function<QString()> words_;
};
// Two columns: what it is, and its value, which can be selected.
class WalletFacts final : public QWidget {
public:
    explicit WalletFacts(int captionWidth = 96)
    {
        setProperty("walletPlain", true);
        grid_ = new QGridLayout(this);
        grid_->setContentsMargins(0, 0, 0, 0);
        grid_->setHorizontalSpacing(12);
        grid_->setVerticalSpacing(7);
        grid_->setColumnMinimumWidth(0, captionWidth);
        grid_->setColumnStretch(1, 1);
    }
    QLabel* add(const QString& caption, const QString& value = {}, bool mono = false)
    {
        const int row = grid_->rowCount();
        auto* name = walletLabel(caption);
        name->setWordWrap(false);
        auto* text = mono ? new WalletCodeLabel(value) : walletLabel(value, "value");
        text->setProperty("walletRole", "value");
        text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        text->setAccessibleName(caption);
        if (mono) text->setStyleSheet(walletMonoStyle(13));
        grid_->addWidget(name, row, 0, Qt::AlignTop | Qt::AlignLeft);
        grid_->addWidget(text, row, 1, Qt::AlignTop);
        captions_.insert(text, name);
        return text;
    }
    // A fact that is unknown is not listed, rather than shown empty.
    void present(QLabel* value, const QString& text)
    {
        if (value->text() != text) value->setText(text);
        value->setVisible(!text.isEmpty());
        captions_.value(value)->setVisible(!text.isEmpty());
    }
private:
    QGridLayout* grid_{};
    QHash<QLabel*, QLabel*> captions_;
};
// Copies `text()` and says so on the button itself for a moment.
inline void bindWalletCopy(QPushButton* button, std::function<QString()> text)
{
    auto* outline = new WalletOutline(button);
    QObject::connect(button, &QPushButton::clicked, button, [button, outline, text = std::move(text)] {
        const auto value = text();
        if (value.isEmpty() || button->property("walletCopied").toBool()) return;
        QGuiApplication::clipboard()->setText(value);
        const auto name = button->text();
        button->setMinimumWidth(button->width());
        button->setProperty("walletCopied", true);
        button->setText(QStringLiteral("Copied \u2713"));
        outline->close();
        QTimer::singleShot(1500, button, [button, name] {
            button->setProperty("walletCopied", false);
            button->setText(name);
            button->setMinimumWidth(0);
        });
    });
}

// The last look before coins leave: amount, whole address, wallet, fee, total. Cancel is the default button and Send
// opens after three seconds, as in Bitcoin Core (SendConfirmationDialog, SEND_CONFIRM_DELAY 3).
class WalletPaymentReview final : public QDialog {
public:
    static constexpr int DelaySeconds = 3;
    struct Output {
        QString address;
        qint64 amount{};
        QString name;    // of the contact this address belongs to; empty: not in the address book
        QPixmap badge;
        bool firstTime{}; // Horizon never paid this address
        QString twin;     // "the one of Robert", when the address could be taken for it
        QString waiting;  // "12.5 tPGN, today 14:20", when a payment to this address had no answer and may have left
    };
    struct Payment {
        QString wallet, unit;
        QList<Output> outputs;
        qint64 fee{};
        QString note;
        qint64 amount() const { qint64 sum = 0; for (const auto& output : outputs) sum += output.amount; return sum; }
    };
    WalletPaymentReview(const Payment& payment, QWidget* parent) : QDialog(parent)
    {
        setObjectName("pgn-wallet-review");
        setWindowTitle("Review payment");
        setStyleSheet(walletDialogStyle());
        setModal(true);
        setFixedWidth(580);
        const bool several = payment.outputs.size() > 1;
        const auto sum = payment.amount();
        const auto money = [&payment](qint64 value) { return wallet::formatAtomicPgn(value) + " " + payment.unit; };
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(24, 20, 24, 18);
        box->setSpacing(12);
        auto* title = walletDialogTitle(several ? QString("Send this payment to %1 recipients?").arg(payment.outputs.size()) : QString("Send this payment?"));
        box->addWidget(title);
        auto* amount = new QLabel(walletAmountHtml(sum, payment.unit, 30, 18));
        amount->setObjectName("pgn-wallet-review-amount");
        amount->setStyleSheet(walletMonoStyle(30));
        box->addWidget(amount);
        // The name helps, the address decides: it is always whole, right under the name.
        auto* people = new QWidget;
        people->setProperty("walletPlain", true);
        auto* list = new QVBoxLayout(people);
        list->setContentsMargins(0, 0, 0, 0);
        list->setSpacing(several ? 12 : 8);
        QStringList twins, waiting;
        int strangers = 0;
        for (const auto& output : payment.outputs) {
            if (!output.name.isEmpty() || several) {
                auto* contact = new QHBoxLayout;
                contact->setSpacing(10);
                if (!output.badge.isNull()) {
                    auto* badge = new QLabel;
                    badge->setPixmap(output.badge);
                    contact->addWidget(badge);
                }
                auto* name = walletLabel(output.name.isEmpty() ? QString("Not in your contacts") : output.name);
                name->setObjectName("pgn-wallet-review-name");
                name->setTextFormat(Qt::PlainText);
                name->setStyleSheet(output.name.isEmpty() ? "color:#9fc4c4;" : "font:600 16px 'Segoe UI';color:#e8fffb;");
                contact->addWidget(name, 1);
                if (several) {
                    auto* part = new QLabel(money(output.amount));
                    part->setStyleSheet(walletMonoStyle(13));
                    contact->addWidget(part);
                }
                list->addLayout(contact);
            }
            auto* address = new WalletCodeLabel(walletBreakable(output.address));
            address->setObjectName("pgn-wallet-review-recipient");
            address->setAccessibleName("To");
            address->setTextInteractionFlags(Qt::TextSelectableByMouse);
            address->setStyleSheet(walletMonoStyle(several ? 14 : 16));
            list->addWidget(address);
            if (!output.twin.isEmpty()) twins.append(output.twin);
            if (!output.waiting.isEmpty()) waiting.append(output.waiting);
            strangers += output.firstTime;
        }
        if (payment.outputs.size() > 3) {
            auto* scroll = new QScrollArea;
            scroll->setFrameShape(QFrame::NoFrame);
            scroll->setStyleSheet("QScrollArea{background:transparent;border:0;}");
            scroll->setWidgetResizable(true);
            scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            scroll->setWidget(people);
            scroll->setFixedHeight(232);
            box->addWidget(scroll);
        } else box->addWidget(people);
        auto* facts = new WalletFacts;
        auto* from = facts->add("From", payment.wallet);
        from->setObjectName("pgn-wallet-review-wallet");
        from->setTextFormat(Qt::PlainText);
        const bool heavy = payment.fee > sum / 10;
        auto* fee = facts->add("Network fee", money(payment.fee) + (heavy ? " · high for this amount" : ""));
        fee->setObjectName("pgn-wallet-review-fee");
        if (heavy) setWalletRole(fee, "attention");
        facts->add("Total", money(sum + payment.fee))->setObjectName("pgn-wallet-review-total");
        if (!payment.note.isEmpty()) {
            auto* note = facts->add("Your note", payment.note);
            note->setObjectName("pgn-wallet-review-note");
            note->setTextFormat(Qt::PlainText);
        }
        box->addWidget(facts);
        auto* warning = walletLabel(!twins.isEmpty()
            ? (several ? QString("Careful: an address starts and ends like ") : QString("Careful: this address starts and ends like ")) + twins.join(", ") + ", but it is another one. Swindlers make such addresses to be copied by mistake."
            : !waiting.isEmpty() ? QString("A payment can't be taken back. Compare the address with the one you were given.")
            : strangers == 1 && several ? QString("One of these addresses was never paid from Horizon. A payment can't be taken back: compare every letter with the address you were given.")
            : strangers && several ? QString("%1 of these addresses were never paid from Horizon. A payment can't be taken back: compare every letter with the addresses you were given.").arg(strangers)
            : strangers ? QString("First payment from Horizon to this address. A payment can't be taken back: compare every letter with the address you were given.")
                        : QString("A payment can't be taken back. Compare the address with the one you were given."), "note");
        warning->setObjectName("pgn-wallet-review-warning");
        warning->setTextFormat(Qt::PlainText);
        box->addWidget(warning);
        if (!twins.isEmpty()) {
            compared_ = new QCheckBox("I compared the whole address, letter by letter");
            compared_->setObjectName("pgn-wallet-review-compared");
            connect(compared_, &QCheckBox::toggled, this, [this] { count(); });
            box->addWidget(compared_);
        }
        if (!waiting.isEmpty()) {
            auto* twice = walletLabel("You could pay twice: a payment to this address had no answer (" + waiting.join("; ") + ") and may have left. Look for it in History first.", "note");
            twice->setObjectName("pgn-wallet-review-waiting");
            twice->setTextFormat(Qt::PlainText);
            box->addWidget(twice);
            again_ = new QCheckBox("I looked in History, and I want to send another payment");
            again_->setObjectName("pgn-wallet-review-again");
            connect(again_, &QCheckBox::toggled, this, [this] { count(); });
            box->addWidget(again_);
        }
        auto* row = new QHBoxLayout;
        row->addStretch();
        auto* cancel = new QPushButton("Cancel");
        cancel->setObjectName("pgn-wallet-review-cancel");
        cancel->setDefault(true);
        send_ = new WalletCountdownButton(DelaySeconds * 1000);
        send_->setObjectName("pgn-wallet-review-send");
        send_->setProperty("pgn_primary", true);
        send_->setAutoDefault(false);
        send_->setMinimumWidth(124);
        row->addWidget(cancel);
        row->addWidget(send_);
        box->addLayout(row);
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        connect(send_, &QPushButton::clicked, this, &QDialog::accept);
        connect(&clock_, &QTimer::timeout, this, [this] { --left_; count(); });
        clock_.start(1000);
        count();
        cancel->setFocus();
    }
private:
    void count()
    {
        send_->setEnabled(left_ <= 0 && (!compared_ || compared_->isChecked()) && (!again_ || again_->isChecked()));
        send_->setText(left_ > 0 ? QStringLiteral("Send (%1)").arg(left_) : QStringLiteral("Send"));
        if (left_ <= 0) clock_.stop();
    }
    QTimer clock_;
    int left_{DelaySeconds};
    QPushButton* send_{};
    QCheckBox *compared_{}, *again_{};
};
}
