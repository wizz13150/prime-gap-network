#pragma once
// Where the address of a payment is written. A contact is recognised: the contour closes once around the field and its
// face comes in. An address made to look like a known one: nothing goes round, the contour is amber and stays so, and
// the letters that differ light one after the other, and stay lit.
#include "ui/wallet_motion.h"
#include <QAction>
#include <QLineEdit>
#include <QTextLayout>

namespace pgn::ui {
class WalletAddressEdit final : public QLineEdit {
public:
    enum class Kind { Plain, Known, Twin };
    static constexpr int KnownMs = 1300, NextLetterMs = 130, LetterMs = 220;
    WalletAddressEdit() : motion_(this)
    {
        motion_.onStep = [this] { if (kind_ == Kind::Known) showFace(); update(); };
    }
    // Told again with the same answer, it does not move. `face`: of the contact; `twin`: the known address it looks like.
    void tell(Kind kind, QAction* badge = {}, const QPixmap& face = {}, const QString& twin = {})
    {
        const auto written = text().trimmed();
        const bool same = kind == kind_ && (kind == Kind::Plain || written == about_);
        badge_ = badge;
        face_ = face;
        if (same) return showFace();
        motion_.finish();
        kind_ = kind;
        about_ = written;
        different_.clear();
        const int lead = int(text().indexOf(written));
        if (kind == Kind::Twin) for (int i = 0; i < written.size(); ++i) if (i >= twin.size() || written[i] != twin[i]) different_.append(lead + i);
        if (kind != Kind::Plain && !walletAmountsHidden()) motion_.play(kind == Kind::Known ? KnownMs : length(), QEasingCurve::Linear);
        showFace();
        update();
    }
    Kind kind() const { return kind_; }
    const QList<int>& different() const { return different_; }
    motion::Motion& movement() { return motion_; }
protected:
    void paintEvent(QPaintEvent* event) override
    {
        QLineEdit::paintEvent(event);
        if (kind_ == Kind::Plain || (kind_ == Kind::Known && !motion_.moving()) || text().trimmed() != about_) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
        if (kind_ == Kind::Known) {
            const qreal at = motion_.at() * KnownMs;
            return motion::drawEdge(p, r, 8, 0, motion::soft(motion::part(at, 0, 600)), motion::faded(ink::Mint, 1 - motion::part(at, 850, KnownMs)), 1.8);
        }
        const qreal at = motion_.at() * length();
        p.setPen(QPen(motion::faded(ink::Amber, motion::part(at, 0, 150)), 1.8));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r, 8, 8);
        QTextLayout letters(text(), font());
        letters.beginLayout();
        const auto line = letters.createLine();
        letters.endLayout();
        // The field may have scrolled: it only tells where its cursor is, five pixels inside this rectangle.
        const auto cursor = cursorRect();
        const qreal origin = cursor.x() + 5 - line.cursorToX(cursorPosition());
        const QRectF seen = QRectF(contentsRect()).adjusted(badge_ && badge_->isVisible() ? 30 : 8, 0, -28, 0);
        p.setClipRect(seen);
        p.setPen(Qt::NoPen);
        for (int k = 0; k < different_.size(); ++k) {
            const qreal lit = motion::part(at, 200 + k * NextLetterMs, 200 + k * NextLetterMs + LetterMs), x = line.cursorToX(different_[k]);
            if (lit <= 0) break;
            const QRectF letter(origin + x, cursor.y() - 1, line.cursorToX(different_[k] + 1) - x, cursor.height() + 2);
            p.setBrush(motion::faded(ink::Amber, .38 * lit));
            p.drawRoundedRect(letter, 2.5, 2.5);
            p.fillRect(QRectF(letter.left(), letter.bottom() - 2, letter.width(), 2), motion::faded(ink::Amber, lit));
        }
    }
private:
    int length() const { return 200 + int(different_.size()) * NextLetterMs + LetterMs; }
    void showFace()
    {
        if (!badge_ || face_.isNull()) return;
        const qreal u = kind_ == Kind::Known ? motion::soft(motion::part(motion_.at() * KnownMs, 0, 380)) : 1;
        if (u >= 1) { if (shown_ != face_.cacheKey()) badge_->setIcon(face_); shown_ = face_.cacheKey(); return; }
        QPixmap small(face_.size());
        small.setDevicePixelRatio(face_.devicePixelRatio());
        small.fill(Qt::transparent);
        QPainter p(&small);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setOpacity(u);
        const QSizeF size = face_.deviceIndependentSize() * (.4 + .6 * u);
        p.drawPixmap(QRectF(QPointF((face_.deviceIndependentSize().width() - size.width()) / 2, (face_.deviceIndependentSize().height() - size.height()) / 2), size), face_, QRectF(face_.rect()));
        p.end();
        shown_ = 0;
        badge_->setIcon(small);
    }
    motion::Motion motion_;
    Kind kind_ = Kind::Plain;
    QString about_;        // the address that was judged
    QList<int> different_; // the letters that are not those of the known address
    QPointer<QAction> badge_;
    QPixmap face_;
    qint64 shown_{};
};
}
