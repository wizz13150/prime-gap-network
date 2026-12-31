#pragma once
// "Link your computers": which computers are one person, which cards each may see or command here, and how a new one joins.
// Both computers agree, each on its own screen (the comparison of ZRTP, RFC 6189, and of Matrix); nothing is ticked for
// the person; "Stop all remote access" needs neither the network nor the other computer.
#include "ui/computers_state.h"
#include "ui/dialog_style.h"
#include "ui/live_flow.h"
#include "ui/motion_material.h"
#include "ui/motion_paint.h"
#include "ui/render/pill_switch.h"

#include <QClipboard>
#include <QDialog>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QLineEdit>
#include <QPainter>
#include <QPointer>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace pgn::ui {

inline void drawComputer(QPainter& p, QPointF at, qreal size, const QColor& line, const QColor& fill, bool known = true)
{
    p.setPen(QPen(line, size * .055, known ? Qt::SolidLine : Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(at.x() - size / 2, at.y() - size * .42, size, size * .64), size * .08, size * .08);
    p.drawLine(QPointF(at.x(), at.y() + size * .22), QPointF(at.x(), at.y() + size * .38));
    p.drawLine(QPointF(at.x() - size * .2, at.y() + size * .4), QPointF(at.x() + size * .2, at.y() + size * .4));
}

// The two computers and what is between them: nothing yet, a question, an answer that both people saw, a link.
class ComputersLink final : public QWidget {
public:
    static constexpr int LinkMs = 900;
    explicit ComputersLink(QWidget* parent = nullptr) : QWidget(parent), closing_(this), waiting_(this)
    {
        setObjectName("pgn-computers-link");
        setFixedHeight(112);
        waiting_.onStep = [this] { update(); };
    }
    void tell(ComputersState::Step step, const QString& here, const QString& other)
    {
        const auto before = std::exchange(step_, step);
        here_ = here;
        other_ = other;
        // One dot a second while this computer really asks the network for the other one.
        const auto asks = [](ComputersState::Step at) { return at == ComputersState::Step::Code || at == ComputersState::Step::Waiting; };
        if (asks(step)) waiting_.setRates({60.});
        else if (asks(before)) waiting_.reset();
        if (step == ComputersState::Step::Linked && before != step) closing_.play(LinkMs, QEasingCurve::Linear);
        setAccessibleName(other.isEmpty() ? here + " waits for another computer" : here + " and " + other);
        update();
    }
    motion::Motion& movement() { return closing_; }
    LiveFlow& flow() { return waiting_; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor mint(panelColor::Accent), dim(panelColor::Secondary), edge(panelColor::Edge), amber("#ffad4a"), rust("#ff6474");
        const bool linked = step_ == ComputersState::Step::Linked, failed = step_ == ComputersState::Step::Failed;
        const bool met = !other_.isEmpty();
        const qreal u = linked ? closing_.at() : 0;
        const QPointF left(width() * .22, 42), right(width() * .78, 42);
        const QPointF from(left.x() + 44, left.y() - 6), to(right.x() - 44, right.y() - 6);
        drawComputer(p, left, 58, mint, QColor("#0a2f30"));
        drawComputer(p, right, 58, met ? motion::between(dim, mint, linked ? motion::soft(motion::part(u, .45, .8)) : 0.) : edge,
                     met ? QColor("#0a2830") : QColor("#061b22"), met);
        p.setPen(QPen(failed ? rust : edge, 1.6, linked ? Qt::SolidLine : Qt::DashLine, Qt::RoundCap));
        p.drawLine(from, to);
        waiting_.each([&](const LiveFlow::Dot&, qreal at) {
            const qreal half = at < .5 ? at * 2 : 2 - at * 2; // it goes and comes back: nobody has answered
            material::bead(p, QPointF(motion::between(from.x(), to.x(), motion::soft(half)), from.y()), 3, motion::faded(mint, .9 * motion::bump(at, 0, 1) + .1));
        });
        const QPointF middle((from.x() + to.x()) / 2, from.y());
        if (step_ == ComputersState::Step::Compare || step_ == ComputersState::Step::Allow) {
            const auto tone = step_ == ComputersState::Step::Compare ? amber : mint;
            p.setPen(QPen(tone, 1.6));
            p.setBrush(QColor("#010b10"));
            p.drawEllipse(middle, 13, 13);
            if (step_ == ComputersState::Step::Allow) motion::drawCheck(p, middle, 1.25, 1, mint, 2);
            else {
                p.setFont(face(15, true));
                p.setPen(tone);
                p.drawText(QRectF(middle.x() - 13, middle.y() - 13, 26, 26), Qt::AlignCenter, "?");
            }
        }
        if (linked) {
            const qreal reach = motion::soft(motion::part(u, 0, .5));
            p.setPen(QPen(mint, 2.4, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(from, QPointF(motion::between(from.x(), to.x(), reach), from.y()));
            const qreal seal = motion::part(u, .5, 1);
            if (seal > 0) {
                motion::drawGlow(p, middle, 30, mint, .5 * motion::bump(seal, 0, 1));
                p.setPen(QPen(mint, 1.8));
                p.setBrush(QColor("#0a3a34"));
                p.drawEllipse(middle, 14, 14);
                motion::drawCheck(p, middle, 1.35, seal, mint, 2.2);
                if (closing_.moving()) material::ripple(p, middle, 14, 34, mint, seal);
            }
        }
        if (failed) {
            p.setPen(QPen(rust, 2.2, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(middle + QPointF(-6, -6), middle + QPointF(6, 6));
            p.drawLine(middle + QPointF(-6, 6), middle + QPointF(6, -6));
        }
        const auto name = [&](QPointF at, const QString& title, const QString& below, const QColor& tone) {
            p.setFont(face(14, true));
            p.setPen(tone);
            const auto box = QRectF(at.x() - 120, 72, 240, 20);
            p.drawText(box, Qt::AlignCenter, p.fontMetrics().elidedText(title, Qt::ElideRight, 236));
            p.setFont(face(12));
            p.setPen(dim);
            p.drawText(box.translated(0, 18), Qt::AlignCenter, below);
        };
        name(left, here_, "This computer", QColor(panelColor::Text));
        name(right, met ? other_ : QStringLiteral("Your other computer"), met ? QStringLiteral("The other one") : QStringLiteral("Not found yet"),
             met ? QColor(panelColor::Text) : dim);
    }

private:
    static QFont face(int pixels, bool bold = false)
    {
        QFont font("Segoe UI");
        font.setPixelSize(pixels);
        if (bold) font.setWeight(QFont::DemiBold);
        return font;
    }
    ComputersState::Step step_ = ComputersState::Step::List;
    QString here_, other_;
    motion::Motion closing_;
    LiveFlow waiting_;
};

class ComputersDialog final : public QDialog {
public:
    using Step = ComputersState::Step;
    ComputersDialog(ComputersActions actions, QWidget* parent) : QDialog(parent), actions_(std::move(actions))
    {
        setObjectName("pgn-computers");
        setWindowTitle("Link your computers");
        setAttribute(Qt::WA_DeleteOnClose);
        setFixedWidth(640);
        setStyleSheet(dialogStyle() + QStringLiteral(
            "QLabel{font-family:'Segoe UI';font-size:13px;}"
            "QLabel[computers=\"code\"]{font-family:'Consolas';font-size:34px;font-weight:600;color:%1;}"
            "QLabel[computers=\"number\"]{font-family:'Consolas';font-size:44px;font-weight:600;color:%2;}"
            "QLabel[computers=\"name\"]{font-size:15px;font-weight:600;}"
            "QLineEdit{font-family:'Consolas';font-size:17px;}").arg(panelColor::Accent, panelColor::Text));
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(24, 20, 24, 18);
        box->setSpacing(12);
        box->setSizeConstraint(QLayout::SetFixedSize);
        title_ = text({}, "title");
        box->addWidget(title_);
        lead_ = text({}, "secondary");
        box->addWidget(lead_);
        link_ = new ComputersLink;
        link_->setFixedWidth(592);
        box->addWidget(link_);
        body_ = new QWidget;
        body_->setFixedWidth(592);
        auto* room = new QVBoxLayout(body_);
        room->setContentsMargins(0, 0, 0, 0);
        room->setSpacing(8);
        box->addWidget(body_);
        problem_ = text({}, "secondary");
        problem_->setObjectName("pgn-computers-problem");
        problem_->setStyleSheet("color:#ffad4a;");
        box->addWidget(problem_);
        auto* foot = new QHBoxLayout;
        foot->setSpacing(8);
        danger_ = key("Stop all remote access", "pgn-computers-stop", DialogButton::Dangerous);
        cancel_ = key("Close", "pgn-computers-cancel");
        go_ = key("Add another computer", "pgn-computers-go", DialogButton::Primary);
        foot->addWidget(danger_);
        foot->addStretch();
        foot->addWidget(cancel_);
        foot->addWidget(go_);
        box->addLayout(foot);
        connect(danger_, &QPushButton::clicked, this, [this] {
            if (state_.step == Step::Compare) call(actions_.compared, false);
            else call(actions_.stopAll);
        });
        connect(cancel_, &QPushButton::clicked, this, [this] {
            if (!changing_) { reject(); return; }
            choice_ = editing_.allowed;
            back();
        });
        connect(go_, &QPushButton::clicked, this, [this] { next(); });
        present({});
    }

    // The window draws what the service of this computer says, and never guesses the next step.
    void present(ComputersState state)
    {
        if (shown_ && state == state_) return;
        const bool sameBody = shown_ && state.step == state_.step && state.computers == state_.computers && state.cards == state_.cards
            && state.code == state_.code && state.number == state_.number && state.accessOff == state_.accessOff;
        state_ = std::move(state);
        shown_ = true;
        // The rights of a computer are being changed here: what the network says meanwhile does not undo the choice.
        if (changing_ && state_.step == Step::List) { state_.step = Step::Allow; state_.other = editing_.name; state_.otherId = editing_.id; state_.cards = choice_; return; }
        if (!sameBody) rebuild();
        link_->setVisible(state_.step != Step::List);
        link_->tell(state_.step, hereName(), state_.other);
        problem_->setText(state_.problem);
        problem_->setVisible(!state_.problem.isEmpty());
        keys();
    }
    ComputersLink* picture() const { return link_; }

    // Leaving while a computer is being added gives it up on both sides; nothing half done stays.
    void reject() override
    {
        if (!changing_ && state_.step != Step::List) call(state_.step == Step::Linked ? actions_.finish : actions_.cancel);
        QDialog::reject();
    }

private:
    template <class F, class... A> static void call(const F& f, A&&... a) { if (f) f(std::forward<A>(a)...); }
    static QLabel* text(const QString& words, const char* role = nullptr)
    {
        auto* out = new QLabel(words);
        out->setTextFormat(Qt::PlainText);
        out->setWordWrap(true);
        out->setFixedWidth(592);
        if (role) out->setProperty("horizonDialogText", role);
        out->setVisible(!words.isEmpty());
        return out;
    }
    static QLabel* plain(const QString& words, const char* kind)
    {
        auto* out = new QLabel(words);
        out->setTextFormat(Qt::PlainText);
        out->setProperty(QByteArray(kind) == "secondary" ? "horizonDialogText" : "computers", kind);
        return out;
    }
    static QPushButton* key(const QString& words, const char* name, DialogButton kind = DialogButton::Discreet)
    {
        auto* out = new QPushButton(words);
        out->setObjectName(name);
        dressDialogButton(out, kind);
        return out;
    }
    static QFrame* panel()
    {
        auto* out = new QFrame;
        out->setProperty("horizonDialogPanel", true);
        return out;
    }
    void say(const QString& title, const QString& lead)
    {
        title_->setText(title);
        title_->show();
        lead_->setText(lead);
        lead_->setVisible(!lead.isEmpty());
    }
    QString hereName() const
    {
        for (const auto& each : state_.computers) if (each.here) return each.name;
        return QStringLiteral("This computer");
    }

    class Mark final : public QWidget {
    public:
        explicit Mark(bool live) : live_(live) { setFixedSize(40, 36); setStyleSheet("background:transparent;"); }
    protected:
        void paintEvent(QPaintEvent*) override
        {
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing);
            drawComputer(p, {20, 18}, 32, QColor(live_ ? panelColor::Accent : panelColor::Secondary), QColor(live_ ? "#0a2f30" : "#0a2028"));
        }
    private:
        bool live_;
    };

    QWidget* row(const Computer& one)
    {
        auto* out = panel();
        out->setObjectName("pgn-computer-" + one.id);
        auto* line = new QHBoxLayout(out);
        line->setContentsMargins(14, 10, 12, 10);
        line->setSpacing(12);
        line->addWidget(new Mark(one.here || one.online), 0, Qt::AlignTop);
        auto* words = new QVBoxLayout;
        words->setSpacing(2);
        auto* first = new QHBoxLayout;
        first->setSpacing(10);
        first->addWidget(plain(one.name, "name"));
        auto* now = plain(one.here ? QStringLiteral("This computer") : one.online ? QStringLiteral("Online") : one.seen.isEmpty() ? QStringLiteral("Offline") : "Offline · last seen " + one.seen, "secondary");
        if (one.here || one.online) now->setStyleSheet(QStringLiteral("color:%1;").arg(panelColor::Accent));
        first->addWidget(now);
        first->addStretch();
        words->addLayout(first);
        words->addWidget(plain(one.cards.isEmpty() ? QStringLiteral("No mining card") : one.cards, "secondary"));
        if (!one.here && !state_.accessOff) {
            QStringList can;
            for (const auto& card : one.allowed)
                if (card.see || card.command) can << card.name + (card.command ? (card.see ? QStringLiteral(" (see, start and stop)") : QStringLiteral(" (start and stop)")) : QStringLiteral(" (see)"));
            auto* rights = plain(can.isEmpty() ? QStringLiteral("Sees nothing of this computer") : "Here it may use " + can.join(QStringLiteral(", ")), "secondary");
            rights->setObjectName("pgn-computer-rights");
            rights->setWordWrap(true);
            words->addWidget(rights);
            if (!one.asked.isEmpty()) words->addWidget(plain("Last order: " + one.asked, "secondary"));
        }
        line->addLayout(words, 1);
        if (!one.here) {
            if (!one.allowed.isEmpty() && !state_.accessOff) {
                auto* change = key("Change", "pgn-computer-change");
                connect(change, &QPushButton::clicked, this, [this, one] { choose(one); });
                line->addWidget(change, 0, Qt::AlignTop);
            }
            auto* away = key("Remove", "pgn-computer-remove", DialogButton::Dangerous);
            connect(away, &QPushButton::clicked, this, [this, one] {
                auto* ask = new QMessageBox(QMessageBox::NoIcon, "Remove a computer",
                    "Remove " + one.name + "?\nIt can no longer see or command your computers. Its tickets and its coins stay its own. To bring it back, add it again.",
                    QMessageBox::Cancel, this);
                auto* sure = ask->addButton("Remove", QMessageBox::DestructiveRole);
                ask->setAttribute(Qt::WA_DeleteOnClose);
                dressQuestion(ask);
                connect(ask, &QMessageBox::buttonClicked, this, [this, sure, id = one.id](QAbstractButton* pressed) { if (pressed == sure) call(actions_.remove, id); });
                ask->open();
            });
            line->addWidget(away, 0, Qt::AlignTop);
        }
        return out;
    }

    // What one computer may do with each card of this one. Every switch is off until the person turns it on.
    QWidget* permissions(const QVector<ComputerCard>& cards)
    {
        auto* out = panel();
        auto* grid = new QGridLayout(out);
        grid->setContentsMargins(16, 12, 16, 12);
        grid->setHorizontalSpacing(10);
        grid->setVerticalSpacing(10);
        grid->setColumnStretch(0, 1);
        choice_ = cards;
        for (int i = 0; i < cards.size(); ++i) {
            grid->addWidget(plain(cards[i].name, "name"), i, 0);
            auto* see = new PillSwitch;
            auto* command = new PillSwitch;
            see->setText("See");
            command->setText("Start and stop");
            see->setObjectName("pgn-computers-see-" + cards[i].id);
            command->setObjectName("pgn-computers-command-" + cards[i].id);
            see->setAccessibleName("See " + cards[i].name);
            command->setAccessibleName("Start and stop " + cards[i].name);
            see->setChecked(cards[i].see);
            command->setChecked(cards[i].command);
            // Nobody commands what they cannot see.
            connect(see, &QCheckBox::toggled, this, [this, i, command](bool on) { choice_[i].see = on; if (!on) command->setChecked(false); keys(); });
            connect(command, &QCheckBox::toggled, this, [this, i, see](bool on) { choice_[i].command = on; if (on) see->setChecked(true); keys(); });
            grid->addWidget(see, i, 1);
            grid->addWidget(command, i, 2);
        }
        return out;
    }
    void choose(const Computer& one)
    {
        state_.step = Step::Allow;
        state_.other = one.name;
        state_.otherId = one.id;
        state_.cards = one.allowed;
        changing_ = true;
        editing_ = one;
        rebuild();
        link_->show();
        link_->tell(state_.step, hereName(), state_.other);
        keys();
    }

    void back()
    {
        changing_ = false;
        state_.step = Step::List;
        for (auto& each : state_.computers) if (each.id == editing_.id) each.allowed = choice_;
        rebuild();
        link_->hide();
        keys();
    }

    void rebuild()
    {
        auto* room = static_cast<QVBoxLayout*>(body_->layout());
        while (auto* item = room->takeAt(0)) { if (item->widget()) { item->widget()->hide(); item->widget()->deleteLater(); } delete item; }
        code_ = nullptr;
        switch (state_.step) {
        case Step::List: {
            say("Your computers", state_.computers.size() < 2
                ? "Link your other computers: one name in Chat, in the rankings and on the network, and their cards in tab 01."
                : "One person everywhere: one name in Chat, in the rankings and on the network.");
            for (const auto& each : state_.computers) room->addWidget(row(each));
            if (state_.accessOff) {
                auto* off = panel();
                auto* line = new QHBoxLayout(off);
                line->setContentsMargins(14, 10, 12, 10);
                auto* said = plain("Remote access is off here. Nobody sees or commands the cards of this computer.", "secondary");
                said->setStyleSheet("color:#ffad4a;");
                said->setWordWrap(true);
                line->addWidget(said, 1);
                auto* again = key("Allow again", "pgn-computers-allow-again");
                connect(again, &QPushButton::clicked, this, [this] { call(actions_.allowAgain); });
                line->addWidget(again);
                room->addWidget(off);
            }
            break;
        }
        case Step::Code: {
            say("Add another computer", "On the other computer, open Horizon, click your profile, then Link your computers and Add another computer.");
            auto* give = panel();
            auto* line = new QVBoxLayout(give);
            line->setContentsMargins(16, 12, 16, 12);
            line->setSpacing(4);
            line->addWidget(plain("Type this code there", "secondary"), 0, Qt::AlignHCenter);
            auto* shown = plain(state_.code.isEmpty() ? QStringLiteral("· · · ·") : state_.code, "code");
            shown->setObjectName("pgn-computers-code");
            line->addWidget(shown, 0, Qt::AlignHCenter);
            line->addWidget(plain("It works once, for 10 minutes. It gives no right by itself.", "secondary"), 0, Qt::AlignHCenter);
            room->addWidget(give);
            auto* take = panel();
            auto* entry = new QHBoxLayout(take);
            entry->setContentsMargins(16, 12, 16, 12);
            entry->setSpacing(12);
            entry->addWidget(plain("Or type here the code shown there", "secondary"), 1);
            code_ = new QLineEdit;
            code_->setObjectName("pgn-computers-typed");
            code_->setAccessibleName("Code shown on the other computer");
            code_->setPlaceholderText("XXXX-XXXX");
            code_->setMaxLength(9);
            code_->setFixedSize(150, 34);
            code_->setAlignment(Qt::AlignCenter);
            connect(code_, &QLineEdit::textEdited, this, [this](const QString& typed) {
                // Letters and digits only, in two groups, however they were typed or pasted.
                QString kept;
                for (const auto letter : typed.toUpper()) if (letter.isLetterOrNumber() && letter.unicode() < 128) kept += letter;
                kept = kept.left(8);
                if (kept.size() > 4) kept.insert(4, '-');
                code_->setText(kept);
                keys();
            });
            connect(code_, &QLineEdit::returnPressed, this, [this] { if (go_->isEnabled()) next(); });
            entry->addWidget(code_);
            room->addWidget(take);
            break;
        }
        case Step::Compare: {
            say("Is it the same number on both screens?", "Look at " + state_.other + ". The same number proves that nobody stands between your two computers.");
            auto* number = plain(state_.number, "number");
            number->setObjectName("pgn-computers-number");
            number->setAlignment(Qt::AlignCenter);
            auto* tile = panel();
            auto* line = new QVBoxLayout(tile);
            line->setContentsMargins(16, 14, 16, 16);
            line->addWidget(number);
            room->addWidget(tile);
            break;
        }
        case Step::Allow:
            if (state_.cards.isEmpty()) {
                say(state_.other + " joins your computers", "This computer has no mining card: there is nothing to allow here. What you may see on " + state_.other + " is chosen there.");
                choice_.clear();
                break;
            }
            say("What may " + state_.other + " do here?", "Choose card by card. You can change it at any time, and only from this computer.");
            room->addWidget(permissions(state_.cards));
            room->addWidget(text("Stop always lets the ticket and its audits end. Power and fans can only be set on this computer.", "secondary"));
            break;
        case Step::Waiting:
            say("Finish on " + state_.other, "This computer agrees. Choose there what this computer may do, and they are linked.");
            break;
        case Step::Linked:
            say(state_.other + " is linked", "You are one person everywhere: Chat and its roles, the rankings, the network and the peers. The cards you may see are in tab 01.");
            break;
        case Step::Failed:
            say("Not linked", {});
            break;
        }
    }

    void keys()
    {
        const bool list = state_.step == Step::List;
        bool someone = false;
        for (const auto& each : state_.computers) for (const auto& card : each.allowed) someone |= card.see || card.command;
        danger_->setVisible((list && someone && !state_.accessOff) || state_.step == Step::Compare);
        danger_->setText(state_.step == Step::Compare ? QStringLiteral("They differ") : QStringLiteral("Stop all remote access"));
        cancel_->setText(list ? QStringLiteral("Close") : QStringLiteral("Cancel"));
        cancel_->setVisible(state_.step != Step::Linked);
        go_->setText(list ? QStringLiteral("Add another computer") : state_.step == Step::Code ? QStringLiteral("Continue") :
                     state_.step == Step::Compare ? QStringLiteral("Same number") : state_.step == Step::Allow ? (changing_ ? QStringLiteral("Save") : QStringLiteral("Allow")) :
                     state_.step == Step::Linked ? QStringLiteral("Done") : QStringLiteral("Try again"));
        if (state_.step == Step::Allow && !changing_) {
            bool any = false;
            for (const auto& card : choice_) any |= card.see || card.command;
            go_->setText(any ? QStringLiteral("Allow and link") : choice_.isEmpty() ? QStringLiteral("Link") : QStringLiteral("Link, allow nothing"));
        }
        go_->setVisible(state_.step != Step::Waiting);
        go_->setEnabled(!state_.busy && (state_.step != Step::Code || (code_ && code_->text().size() == 9)));
        danger_->setEnabled(!state_.busy || list);
    }
    void next()
    {
        switch (state_.step) {
        case Step::List: case Step::Failed: call(actions_.add); break;
        case Step::Code: if (code_) call(actions_.join, code_->text()); break;
        case Step::Compare: call(actions_.compared, true); break;
        case Step::Allow:
            call(actions_.allow, state_.otherId, choice_);
            if (changing_) back();
            break;
        case Step::Waiting: break;
        case Step::Linked: call(actions_.finish); accept(); break;
        }
    }

    ComputersActions actions_;
    ComputersState state_;
    QVector<ComputerCard> choice_;
    Computer editing_;
    bool shown_{}, changing_{};
    QLabel *title_{}, *lead_{}, *problem_{};
    QWidget* body_{};
    ComputersLink* link_{};
    QLineEdit* code_{};
    QPushButton *danger_{}, *cancel_{}, *go_{};
};

} // namespace pgn::ui
