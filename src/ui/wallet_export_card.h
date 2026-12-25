#pragma once
// The export of the history, told in a corner of the list, away from every button. The lines of the sheet are the pages read from the wallet:
// how many there will be is not known, so nothing pretends to be a share of the whole. The file is written in one go at
// the end, and the check comes only when it is on the disk.
#include "ui/wallet_motion.h"
#include <QLocale>
#include <QTimer>

namespace pgn::ui {
class WalletExportCard final : public QWidget {
public:
    static constexpr int StayMs = 5000, StepMs = 420;
    explicit WalletExportCard(QWidget* over) : QWidget(over), motion_(this)
    {
        setObjectName("pgn-wallet-export-card");
        setAttribute(Qt::WA_TransparentForMouseEvents); // the entries under it stay within reach
        setFixedSize(380, 104);
        hide();
        stay_.setSingleShot(true);
        connect(&stay_, &QTimer::timeout, this, [this] { step(Step::Leaving); });
        motion_.onDone = [this] { if (step_ == Step::Leaving) hide(); };
        over->installEventFilter(this);
    }
    void page(qint64 entries) { ++pages_; entries_ = entries; words_ = QString("Reading older entries\u2026 %1 so far").arg(count(entries)); under_ = "The file is written when all of them are read."; step(Step::Page); }
    void writing(qint64 entries) { entries_ = entries; words_ = QString("Writing %1 entries\u2026").arg(count(entries)); under_.clear(); step(Step::Writing); }
    void saved(const QString& name) { words_ = entries_ == 1 ? QString("1 entry exported") : count(entries_) + " entries exported"; under_ = name; step(Step::Saved); stay_.start(StayMs); }
    void failed() { words_ = "Not exported"; under_ = "The line under the list says why."; step(Step::Failed); stay_.start(StayMs); }
    void forget() { stay_.stop(); pages_ = 0; step_ = Step::None; hide(); }
    const QString& words() const { return words_; }
    motion::Motion& movement() { return motion_; }
protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        if (event->type() == QEvent::Resize) place();
        return false;
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal at = motion_.at();
        if (step_ == Step::Leaving) p.setOpacity(1 - at);
        else if (opens_) p.setOpacity(at);
        const QRectF card = QRectF(rect()).adjusted(.5, .5, -.5, -.5);
        material::plate(p, card, 8, QColor("#2f7a80"), 1, ink::Mint, 0);
        const bool done = done_;
        const qreal ok = done ? step_ == Step::Saved ? at : 1 : 0;
        const QRectF sheet(20, 15, 56, 74);
        material::shadow(p, sheet, 5, 5, .9);
        material::plate(p, sheet, 5, motion::between(QColor("#3a8a92"), ink::Mint, ok), 1.4, ink::Mint, .35 * ok);
        p.setPen(Qt::NoPen);
        // Nine lines at most; after that the last one is written again for each page.
        const int lines = pages_ ? std::min(pages_, 9) : done ? 9 : 0;
        for (int i = 0; i < lines; ++i) {
            const bool now = step_ == Step::Page && i == lines - 1;
            const qreal wide = i % 3 == 2 ? 26 : 40, u = now ? motion::soft(at) : 1;
            const QRectF written(motion::between(150, sheet.left() + 8, u), sheet.top() + 9 + i * 7, wide, 3);
            if (now && u < 1) motion::drawGlow(p, QPointF(written.left(), written.center().y()), 11, ink::Mint, .8 * std::sin(M_PI * u));
            p.setPen(Qt::NoPen);
            p.setBrush(motion::faded(now ? motion::between(QColor("#e8fffb"), ink::Mint, at) : ink::Mint, .65 * u));
            p.drawRoundedRect(written, 1.5, 1.5);
        }
        if (step_ == Step::Saved) { material::gleam(p, sheet, 5, QColor("#c9ffee"), at, .5); material::ripple(p, sheet.bottomRight() + QPointF(2, -6), 6, 22, ink::Mint, at, 2); }
        motion::drawCheck(p, sheet.bottomRight() + QPointF(2, -6), 1.2, ok, ink::Mint, 2.5);
        QFont font("Segoe UI");
        font.setPixelSize(13);
        font.setWeight(QFont::DemiBold);
        p.setFont(font);
        p.setPen(done ? ink::Mint : failed_ ? ink::Amber : ink::Text);
        const QRectF text(98, 0, width() - 110, 0);
        p.drawText(QRectF(text.left(), 30, text.width(), 20), Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(words_, Qt::ElideRight, int(text.width())));
        font.setPixelSize(12);
        font.setWeight(QFont::Normal);
        p.setFont(font);
        p.setPen(ink::Second);
        p.drawText(QRectF(text.left(), 54, text.width(), 20), Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(under_, Qt::ElideMiddle, int(text.width())));
    }
private:
    enum class Step { None, Page, Writing, Saved, Failed, Leaving };
    static QString count(qint64 entries) { return QLocale(QLocale::English).toString(entries).replace(',', ' '); }
    void place() { if (auto* over = parentWidget()) move(over->width() - width() - 28, over->height() - height() - 16); }
    void step(Step step)
    {
        if (step == Step::Leaving && !isVisible()) return hide();
        if (step != Step::Leaving) {
            stay_.stop();
            done_ = step == Step::Saved;
            failed_ = step == Step::Failed;
            if (step_ == Step::None || step_ == Step::Leaving || step_ == Step::Saved || step_ == Step::Failed) { if (step == Step::Page) pages_ = 1; else if (step == Step::Writing) pages_ = 0; }
            opens_ = !isVisible();
            place();
            if (parentWidget()->isVisible()) { show(); raise(); }
        } else opens_ = false;
        step_ = step;
        motion_.play(walletAmountsHidden() ? 0 : StepMs, step == Step::Leaving ? motion::leave() : motion::enter());
        update();
    }
    Step step_ = Step::None;
    int pages_{};
    qint64 entries_{};
    bool opens_{}, done_{}, failed_{};
    QString words_, under_;
    QTimer stay_; // how long it is read, not how it moves
    motion::Motion motion_;
};
}
