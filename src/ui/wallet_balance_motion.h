#pragma once
// The balances of the wallet when they change: the figures that differ roll, and the reason is beside the sum for six
// seconds. The new sum is in the label at once; covered or read for the first time, it does not move.
#include "ui/wallet_history_view.h"
#include "ui/wallet_motion.h"
#include <QAbstractTextDocumentLayout>
#include <QLabel>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QTimer>

namespace pgn::ui {
// Where the label draws each of its characters.
inline QList<WalletColumn> walletColumns(const QLabel* label)
{
    QTextDocument text;
    text.setDocumentMargin(0);
    text.setDefaultFont(label->font());
    if (Qt::mightBeRichText(label->text())) text.setHtml(label->text()); else text.setPlainText(label->text());
    text.documentLayout()->documentSize(); // lays it out
    QList<WalletColumn> all;
    const auto* layout = text.firstBlock().layout();
    if (!layout || !layout->lineCount()) return all;
    const auto line = layout->lineAt(0);
    const auto words = text.firstBlock().text();
    for (int i = 0; i < words.size(); ++i) {
        const qreal x = line.cursorToX(i);
        all.append({words.mid(i, 1), label->contentsRect().left() + x, line.cursorToX(i + 1) - x});
    }
    return all;
}
class WalletRoll final : public QObject {
public:
    explicit WalletRoll(QLabel* on) : QObject(on), label_(on)
    {
        gesture_ = new WalletGesture(on, [this](QPainter& p, const QPixmap& before, const QPixmap& after, qreal at) { drawRoll(p, before, after, from_, to_, at, label_->rect()); });
    }
    template <class Apply> void change(Apply&& apply, int ms = 620)
    {
        from_ = walletColumns(label_);
        gesture_->change(apply, ms);
        to_ = walletColumns(label_);
    }
    motion::Motion& movement() { return gesture_->movement(); }
private:
    QLabel* label_;
    WalletGesture* gesture_{};
    QList<WalletColumn> from_, to_;
};

// Why the balance is another one. The reason is given only when the entries read with it add up to the change exactly;
// otherwise the change stands alone.
class WalletBalanceCause final : public QWidget {
public:
    static constexpr int StayMs = 6000;
    explicit WalletBalanceCause(QLabel* balance) : QWidget(balance->parentWidget()), balance_(balance), motion_(this)
    {
        setObjectName("pgn-wallet-balance-cause");
        setAttribute(Qt::WA_TransparentForMouseEvents); // the sum under it stays selectable
        setAttribute(Qt::WA_NoSystemBackground);
        hide();
        stay_.setSingleShot(true);
        connect(&stay_, &QTimer::timeout, this, [this] { leaving_ = true; motion_.play(400, motion::leave()); });
        motion_.onDone = [this] { if (leaving_ || !isVisible()) end(); };
        balance->installEventFilter(this);
    }
    std::function<QString(const QJsonObject&)> nameOf; // of the recipient, when it has one
    void setBalance(std::optional<qint64> available)
    {
        const auto before = std::exchange(available_, available);
        delta_ = before && available ? *available - *before : 0;
        if (delta_) { told_ = delta_; words_.clear(); }
        if (!explain() && delta_) appear();
        if (delta_ || ++age_ > 1) moves_.clear();
    }
    void setEntries(const std::vector<QJsonObject>& entries)
    {
        QHash<QString, qint64> now;
        QSet<QString> sent, charged;
        QList<Move> moves;
        for (const auto& row : entries) if (row.value("category") == "send") sent.insert(row.value("txid").toString());
        for (const auto& row : entries) {
            // Older than the longest wait: it counts already, whether it was listed before or not.
            const auto confirmations = row.value("confirmations").toInteger();
            const auto fee = walletFeeOnce(row, charged);
            if (confirmations > 2 * WalletRewardConfirmations || walletEntryVoid(row)) continue;
            const auto category = row.value("category").toString();
            const bool counts = category == "send" || category == "generate" || (category == "receive" && (confirmations > 0 || sent.contains(row.value("txid").toString())));
            const auto value = counts ? wallet::exactAtomicField(row, "amount").value_or(0) + fee : 0;
            const auto identity = walletHistoryOutput(row) + (category == "send" ? "-" : "+"); // a reward keeps its identity when it ripens
            now.insert(identity, value);
            if (ledger_ && value != ledger_->value(identity)) moves.append({row, value - ledger_->value(identity)});
        }
        ledger_ = std::move(now);
        moves_ = std::move(moves);
        age_ = 0;
        if (explain() || delta_) moves_.clear();
    }
    void forget() { available_.reset(); ledger_.reset(); moves_.clear(); delta_ = told_ = 0; end(); }
    void cover() { end(); }
    const QString& words() const { return words_; }
    motion::Motion& movement() { return motion_; }
protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == balance_ && (event->type() == QEvent::Resize || event->type() == QEvent::Move) && isVisible() && !place()) end();
        return false;
    }
    void hideEvent(QHideEvent*) override { stay_.stop(); }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setOpacity(leaving_ ? 1 - motion_.at() : motion_.at());
        const auto color = told_ > 0 ? ink::Mint : ink::Leaving;
        const qreal middle = height() / 2.;
        // Coins: the kind of a reward is not in the wallet, so no rosette is claimed for it.
        p.setPen(QPen(color, 1.3));
        for (int i = 0; i < 3; ++i) { p.setBrush(motion::faded(color, .16 + .1 * i)); p.drawEllipse(QPointF(12, middle + 5 - i * 5), 10, 4); }
        p.setFont(sum());
        p.setPen(color);
        p.drawText(QRectF(34, middle - 20, width() - 34, 20), Qt::AlignLeft | Qt::AlignVCenter, change());
        p.setFont(reason());
        p.setPen(ink::Second);
        p.drawText(QRectF(34, middle + 1, width() - 34, 18), Qt::AlignLeft | Qt::AlignVCenter, words_);
    }
private:
    struct Move { QJsonObject entry; qint64 value{}; };
    static QFont sum() { QFont font("Segoe UI"); font.setPixelSize(15); font.setWeight(QFont::DemiBold); return font; }
    static QFont reason() { QFont font("Segoe UI"); font.setPixelSize(12); return font; }
    QString change() const { return (told_ > 0 ? QString("+") : QString(QChar(0x2212))) + wallet::formatAtomicPgn(std::abs(told_)); }
    bool explain()
    {
        qint64 sum = 0;
        for (const auto& move : moves_) sum += move.value;
        if (!delta_ || sum != delta_) return false;
        const auto all = [&](WalletEntryKind kind) { return std::ranges::all_of(moves_, [kind](const Move& move) { return walletEntryKind(move.entry) == kind; }); };
        const auto& first = moves_.first().entry;
        const auto one = moves_.size() == 1;
        const auto name = nameOf ? nameOf(first).left(24) : QString{};
        const auto block = first.value("blockheight").toInteger();
        words_ = all(WalletEntryKind::Reward) ? one ? "reward matured" + (block > 0 ? QString(" \u00b7 block %1").arg(block) : QString{}) : QString("%1 rewards matured").arg(moves_.size())
            : all(WalletEntryKind::Received) ? one ? QString("payment received") : QString("%1 payments received").arg(moves_.size())
            : all(WalletEntryKind::Sent) ? one ? "payment sent" + (name.isEmpty() ? QString{} : " to " + name) : QString("payments to %1 recipients").arg(moves_.size())
                                         : QString("%1 movements \u00b7 see History").arg(moves_.size());
        delta_ = 0;
        moves_.clear();
        appear();
        return true;
    }
    void appear()
    {
        if (!balance_->isVisible() || walletAmountsHidden() || !motion::Motion::possible(balance_)) return;
        const bool there = isVisible() && !leaving_;
        if (!place()) return;
        leaving_ = false;
        show();
        raise();
        stay_.start(StayMs);
        if (!there) motion_.play(300, motion::enter());
        update();
    }
    // Beside the figures, when there is the room for it.
    bool place()
    {
        const auto columns = walletColumns(balance_);
        if (columns.isEmpty()) return false;
        const int left = balance_->x() + int(columns.last().x + columns.last().width) + 22;
        const int wide = 36 + int(std::ceil(std::max(QFontMetricsF(sum()).horizontalAdvance(change()), QFontMetricsF(reason()).horizontalAdvance(words_))));
        if (left + wide > balance_->x() + balance_->width()) return false;
        setGeometry(left, balance_->y(), wide, balance_->height());
        return true;
    }
    void end() { stay_.stop(); leaving_ = false; hide(); }
    QLabel* balance_;
    motion::Motion motion_;
    QTimer stay_; // how long it is read, not how it moves
    std::optional<qint64> available_;
    std::optional<QHash<QString, qint64>> ledger_; // what each recent entry counts for in the balance
    QList<Move> moves_;
    qint64 delta_{}, told_{};
    int age_{};
    bool leaving_{};
    QString words_;
};
}
