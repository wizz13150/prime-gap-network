#pragma once
#include "ui/wallet_reward_wait.h"
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <optional>

// The coins of a wallet on their way, live: rewards ripen from the left into the balance, payments leave it to the
// right. Everything that moves is a fact the wallet has just read from its node: a block found, a confirmation more, a
// payment seen by another node. What still waits floats; what has arrived is still. Same motion as the Mining tab.
namespace pgn::ui {
// The facts, without a window. Times are milliseconds given by the caller.
class WalletFlowModel {
public:
    static int rewardDepth() { return walletRewardConfirmations(); } // confirmations before a mined coin is spendable
    static constexpr int PaymentDepth = 6;                           // before a payment is settled
    static constexpr int MostPayments = 3;
    static constexpr double DefaultBlockSeconds = 600;
    // One block of rewards: the coins of a same block ripen together.
    struct Reward {
        int coins{}, confirmations{};
        qint64 amount{}, time{};
        QString txid;
        double from{}, to{}; // along the way, 0 to 1
        qint64 movedAt{};
        bool isNew{};
        double place(qint64 now) const;
    };
    // Sent, seen by another node, in a block, settled.
    enum class Step { Sent, Seen, InBlock, Settled };
    struct Payment {
        QString txid, to, address; // to: the name of the contact, empty when it has none
        int color = 7, confirmations{}, out{};
        qint64 amount{}, time{};
        // One transaction may bring several coins, or pay several people: each has its own way.
        bool is(const Payment& other) const { return txid == other.txid && incoming == other.incoming && out == other.out && address == other.address; }
        bool incoming{}, probable{}; // probable: Horizon matched the recipient by the amount and the hour
        Step step{Step::Sent}, was{Step::Sent}; // was, and confirmedBefore: at the reading before
        int confirmedBefore{};
        qint64 height{}; // of its block, when the wallet tells it
        double from{}, place_{};
        qint64 movedAt{};
        // When the last fact about it was read; -1: not since the opening. isNew: it has just left the wallet.
        qint64 toldAt = -1;
        bool isNew{};
        double place(qint64 now) const;
    };
    struct Ripe { Reward reward; qint64 at{}; }; // a reward that has just reached its last confirmation
    struct Arrival { qint64 amount{}, at{}; };
    struct Reading {
        QList<QJsonObject> entries; // as in the History, newest first
        QHash<QString, bool> seen;  // unconfirmed payments another node has asked for
        std::function<std::pair<QString, int>(const QString& address)> nameOf;
        double blockSeconds{}; // already measured on more entries; 0: measured on these
    };
    // The first reading puts everything in its place; the next ones move what changed.
    void read(const Reading& reading, qint64 now);
    void forget();

    const QList<Reward>& rewards() const { return rewards_; }
    const QList<Payment>& payments() const { return payments_; }
    const QList<Ripe>& ripe() const { return ripe_; }
    int morePayments() const { return more_; }
    qint64 ripening() const;
    double blockSeconds() const { return blockSeconds_; } // measured between the blocks of this wallet
    std::optional<qint64> readyAt(const Reward& reward, qint64 nowSeconds) const;
    std::optional<qint64> nextReady(qint64 nowSeconds) const;
    std::optional<Arrival> arrival() const { return arrival_; }
    qint64 blockAt() const { return blockAt_; } // when the last block was noticed; -1: not since the opening
    bool known() const { return known_; }
    // Something changes place now: the picture must be drawn at each frame.
    bool moving(qint64 now) const;
    // Something waits: the picture is alive, and slower. A payment in its block is held by it, and still.
    bool waiting() const { return !rewards_.isEmpty() || waitingPayment(); }

    static constexpr int MoveMs = 1500, BlockMs = 1400, ArrivalMs = 9000, EnterMs = 1800;
    // A payment: its signature closes a ring, it goes one step; what it meets there takes the rest of the time.
    static constexpr int SignMs = 550, StepMs = 650, ToldMs = 3400, NextBlockMs = 160, RipeMs = 1500;

private:
    bool waitingPayment() const;
    QList<Reward> rewards_;
    QList<Payment> payments_;
    QList<Ripe> ripe_;
    std::optional<Arrival> arrival_;
    double blockSeconds_ = DefaultBlockSeconds;
    qint64 blockAt_ = -1;
    QHash<QString, int> confirmations_; // at the last reading: one more on any of them is a new block
    int more_{};
    bool known_{};
};

class WalletFlowView final : public QWidget {
public:
    // paymentsOnly: the right half alone, for the page where one pays.
    explicit WalletFlowView(const QString& unit, bool paymentsOnly = false, QWidget* parent = nullptr);
    void read(WalletFlowModel::Reading reading);
    void forget();
    void redraw() { describe(); update(); }
    void setSums(std::optional<qint64> available, std::optional<qint64> ripening); // as the wallet counts them
    std::function<void(const QString& txid)> onSee; // the entry of the coin that was clicked
    static bool animated(); // the setting of the system, as everywhere in Horizon; and never while the sums are covered
    int frames() const { return frames_; }
    int interval() const { return clock_.isActive() ? clock_.interval() : 0; }
    const WalletFlowModel& model() const { return model_; }
    void setClock(std::function<qint64()> milliseconds) { milliseconds_ = std::move(milliseconds); }
    QSize sizeHint() const override { return {900, 128}; }
    QSize minimumSizeHint() const override { return {320, 112}; }

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void focusOutEvent(QFocusEvent*) override;
    void leaveEvent(QEvent*) override;
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    bool event(QEvent*) override;

private:
    struct Spot { QPointF at; double radius; QString txid, words; }; // no words: a reward, see rewardWords
    QString rewardWords(const QString& txid) const;
    void choose(const QString& txid, const QPoint& where); // the coin under the mouse or the keys
    QString nextWords() const; // when the next reward can be spent; empty when it is not among the entries read
    void pace(); // starts, slows or stops the clock
    void describe();
    static QString money(qint64 amount);
    double leftEnd() const, heart() const, rightStart() const;
    void drawRewards(QPainter&, qint64 now, double seconds, bool live);
    void drawHeart(QPainter&, qint64 now);
    void drawPayments(QPainter&, qint64 now, double seconds, bool live);
    void drawRipe(QPainter&, qint64 now);
    // What a payment sent has met: another node, its block, the five that cover it, the end.
    struct Track { double x0, x1, y, side; bool alone; };
    void drawTrack(QPainter&, const WalletFlowModel::Payment&, const Track&, qint64 now);
    const QImage& light(const QColor& color);

    const QString unit_;
    const bool paymentsOnly_;
    WalletFlowModel model_;
    std::optional<qint64> available_, ripening_;
    QTimer clock_;
    QList<Spot> spots_;
    QHash<QRgb, QImage> lights_;
    QString hovered_;
    std::function<qint64()> milliseconds_;
    int frames_{};
};
}
