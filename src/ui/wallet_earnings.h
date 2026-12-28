#pragma once
#include "ui/motion.h"
#include "ui/wallet_balance_motion.h"
#include "wallet/earnings.h"
#include <QButtonGroup>
#include <QComboBox>
#include <QDateEdit>
#include <QLabel>
#include <QWidget>
#include <array>
#include <functional>

// What mining brings, day after day, and what for: Golds, rosettes, audits. Read from the blocks the Explorer keeps.
namespace pgn::ui {
class EarningsChart final : public QWidget {
public:
    explicit EarningsChart(const QString& unit, QWidget* parent = nullptr);
    void present(QList<wallet::EarnedBar> bars); // what has just been earned falls on its bar, once
    std::function<void(QDate from, QDate to)> onSee; // the bar that was clicked
    int chosen() const { return chosen_; }
    qsizetype shown() const { return bars_.size(); }
    int frames() const { return frames_; }
    bool animating() const { return motion_.moving(); }
    motion::Motion& movement() { return motion_; }
    QRegion moving() const { return animating() ? falling() : QRegion(); }
    static constexpr int FallMs = 750, MeltsAt = 1250, LandMs = 2000;
    QSize minimumSizeHint() const override { return {320, 150}; }

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void focusInEvent(QFocusEvent*) override;
    void focusOutEvent(QFocusEvent*) override;
    void hideEvent(QHideEvent*) override;

private:
    QRectF area() const;
    QRegion falling() const; // the columns that receive something
    void choose(int index);
    const QString unit_;
    QList<wallet::EarnedBar> bars_;
    QList<wallet::EarnedSum> before_; // the bars before what has just been earned; empty at rest
    motion::Motion motion_;
    int chosen_ = -1, frames_{};
};

class WalletEarningsPage final : public QWidget {
public:
    explicit WalletEarningsPage(const QString& unit, QWidget* parent = nullptr);
    // The file of the Explorer and the chain it belongs to; an empty file: not known yet.
    std::function<std::pair<QString, QString>()> source;
    void setSee(std::function<void(QDate from, QDate to)> see); // a bar was clicked
    std::function<void(const QString&)> onSummary; // one line for the Balances page; empty: nothing to say
    void setScripts(const QStringList& scripts); // of the wallet on screen
    void refresh();                              // reads again, beside the interface
    void redraw();
    bool reading() const { return reading_; }

private:
    void present();
    QList<wallet::EarnedBar> bars(const QDate& today) const; // of the dates chosen
    const QString unit_;
    QStringList scripts_;
    wallet::Earnings all_;
    bool known_{}, reading_{}, again_{};
    QString stamp_; // of the file, as last read
    std::array<QLabel*, 4> sums_{}, counts_{};
    std::array<WalletRoll*, 4> rolls_{};
    std::array<std::optional<qint64>, 4> drawn_{}; // the sums on screen; none before the first reading
    std::array<QLabel*, 3> kinds_{};
    QLabel* hint_{};
    EarningsChart* chart_{};
    QButtonGroup* steps_{};
    QComboBox* period_{};
    QDateEdit *from_{}, *to_{};
};
}
