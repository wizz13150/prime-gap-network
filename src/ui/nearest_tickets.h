#pragma once
// Tab 02, a ticket number nobody has: the closest tickets that exist, before it and after it, one click away.
// Only tickets the chain or this page really lists are offered; nothing is computed from the number typed.
#include "ui/empty_hint.h"
#include "ui/render/chart_chip.h"
#include "wallet/ticket_atlas_snapshot.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <functional>
#include <set>
#include <utility>

namespace pgn::ui {
class NearestTickets final : public QWidget {
public:
    using Integer = wallet::AtlasInteger;
    using Atlas = std::function<void(const QString& start, const QString& end, int bins, std::function<void(QJsonObject, QString)>)>;
    std::function<void(const QString& number)> onTicket;

    NearestTickets(QWidget* viewport, EmptyHint* sentence, Atlas atlas) : QWidget(viewport), sentence_(sentence), atlas_(std::move(atlas))
    {
        setObjectName("pgn-work-nearest");
        setStyleSheet("QWidget#pgn-work-nearest{background:transparent;}");
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(0, 0, 0, 0);
        box->setSpacing(8);
        caption_ = new QLabel(this);
        caption_->setAlignment(Qt::AlignCenter);
        caption_->setStyleSheet("background:transparent;border:0;color:#8fb9bd;font:12px 'Segoe UI';");
        box->addWidget(caption_);
        auto* line = new QHBoxLayout;
        line->setSpacing(8);
        line->addStretch();
        for (int i = 0; i < 2 * Side; ++i) {
            auto* chip = chips_[i] = new ChartChip({}, false);
            chip->setObjectName(QString("pgn-work-nearest-%1").arg(i));
            chip->hide();
            line->addWidget(chip);
            connect(chip, &QPushButton::clicked, this, [this, chip] {
                if (const auto number = chip->property("pgn_ticket").toString(); onTicket && !number.isEmpty()) onTicket(number);
            });
        }
        line->addStretch();
        box->addLayout(line);
        viewport->installEventFilter(this);
        hide();
    }

    // number is a ticket that does not exist. known: the tickets of the page on screen, the running ones first among them.
    // onlyKnown: the reader asked for its own tickets, which the page holds; the chain is then not asked.
    // The same question is asked once for each new block.
    void offer(const QString& number, const QString& tip, const QStringList& known, bool onlyKnown)
    {
        const auto question = number + '\n' + tip + (onlyKnown ? "\nown" : "");
        const bool sameTicket = number == number_ && onlyKnown == onlyKnown_;
        if (!sameTicket) found_.clear();
        number_ = number;
        onlyKnown_ = onlyKnown;
        offering_ = true;
        caption_->setText(onlyKnown ? "Your nearest tickets" : "Nearest tickets");
        for (const auto& text : known) add(text);
        present();
        if (question == asked_) return;
        asked_ = question;
        const auto turn = ++turn_;
        if (onlyKnown || !atlas_) return;
        const QPointer<NearestTickets> self(this);
        atlas_({}, {}, 1, [self, turn](QJsonObject whole, QString error) {
            if (!self || turn != self->turn_ || !error.isEmpty()) return;
            try {
                const Integer origin = wallet::atlasInteger(whole.value("range_origin")), limit = wallet::atlasInteger(whole.value("range_limit")),
                              width = wallet::atlasInteger(whole.value("ticket_width")), start = origin + (Integer(self->number_.toStdString()) - 1) * width;
                if (width <= 0 || start < origin) return;
                if (start > origin) self->before(origin, std::min(start, limit), turn, 0);
                if (start + width < limit) self->after(start + width, limit, turn);
            } catch (const std::exception&) {
            }
        });
    }
    // What was found is kept: a refresh of the page reads the same number again, and the chain is not asked twice.
    void clear()
    {
        offering_ = false;
        hide();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Resize) present();
        return QWidget::eventFilter(watched, event);
    }

private:
    static constexpr int Side = 2; // tickets offered on each side
    EmptyHint* sentence_;
    Atlas atlas_;
    QLabel* caption_{};
    ChartChip* chips_[2 * Side]{};
    QString number_, asked_;
    bool onlyKnown_{}, offering_{};
    std::set<Integer> found_;
    quint64 turn_{};

    void add(const QString& text)
    {
        static const QRegularExpression whole("\\A[1-9][0-9]{0,79}\\z");
        if (text != number_ && whole.match(text).hasMatch()) found_.insert(Integer(text.toStdString()));
    }
    static QString text(const Integer& value) { return QString::fromStdString(value.str()); }
    void read(const Integer& from, const Integer& to, int bins, quint64 turn, std::function<void(const QJsonObject&)> then)
    {
        const QPointer<NearestTickets> self(this);
        const auto start = text(from), end = text(to);
        atlas_(start, end, bins, [self, turn, start, end, bins, then = std::move(then)](QJsonObject value, QString error) {
            if (!self || turn != self->turn_ || !error.isEmpty() ||
                !wallet::validateTicketAtlas(value, value.value("genesis").toString(), start, end, bins).isEmpty()) return;
            for (const auto& row : value.value("details").toArray()) self->add(row.toObject().value("ticket_number").toString());
            then(value);
            self->present();
        });
    }
    // The map lists the first hundred tickets of an interval in order: after the number, the closest ones are the first.
    void after(const Integer& from, const Integer& limit, quint64 turn)
    {
        read(from, limit, 1, turn, [](const QJsonObject&) {});
    }
    // Before the number they are the last: when more than a hundred stand there, only the last parts that hold some are read again.
    void before(const Integer& from, const Integer& to, quint64 turn, int depth)
    {
        read(from, to, 512, turn, [this, turn, depth](const QJsonObject& value) {
            if (!value.value("details_truncated").toBool() || depth >= 8) return;
            const auto parts = value.value("bins").toArray();
            qint64 seen = 0; // one more than offered: a ticket on the edge of two parts counts in both
            for (auto i = parts.size() - 1; i >= 0 && seen <= Side; --i) {
                const auto part = parts[i].toObject(), stages = part.value("stages").toObject();
                qint64 here = 0;
                for (const auto& stage : stages) here += stage.toObject().value("tickets").toInteger();
                if (here) before(wallet::atlasInteger(part.value("start")), wallet::atlasInteger(part.value("end")), turn, depth + 1);
                seen += here;
            }
        });
    }
    void present()
    {
        if (!offering_) return;
        const Integer asked(number_.toStdString());
        const auto split = found_.lower_bound(asked);
        const int most = parentWidget()->width() < 440 ? 1 : Side;
        QStringList left, right;
        for (auto i = split; i != found_.begin() && left.size() < most;) left.prepend(text(*--i));
        for (auto i = split; i != found_.end() && right.size() < most; ++i) right.append(text(*i));
        const auto put = [](ChartChip* chip, const QString& number, bool before) {
            chip->setVisible(!number.isEmpty());
            if (number.isEmpty() || chip->property("pgn_ticket").toString() == number) return;
            chip->setProperty("pgn_ticket", number);
            chip->setText(before ? QStringLiteral("←  Ticket ") + number : "Ticket " + number + QStringLiteral("  →"));
            chip->setToolTip("Open ticket " + number);
            chip->setAccessibleName(chip->toolTip());
        };
        for (int i = 0; i < Side; ++i) {
            put(chips_[i], left.value(i - (Side - int(left.size()))), true);
            put(chips_[Side + i], right.value(i), false);
        }
        layout()->activate();
        const auto room = parentWidget()->rect();
        const int wide = std::min(room.width(), 520), tall = sizeHint().height();
        // Right under the sentence that says the ticket does not exist, never over it.
        const int top = room.center().y() + sentence_->heightForWidth(wide) / 2;
        setGeometry(room.x(), top, room.width(), tall);
        setVisible(!(left.isEmpty() && right.isEmpty()) && top + tall <= room.bottom());
        raise();
    }
};
} // namespace pgn::ui
