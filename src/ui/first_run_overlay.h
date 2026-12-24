#pragma once
// First-start assistant (Alex, 9 Dec 2026): the window.
//
// A rounded card in front of a dimmed, greyed sketch of the application. Four
// pages (role, data, name, ready), dots to move between them, Back everywhere.
// Nothing is written and nothing starts here: the card only collects answers
// (app/horizon_first_run.h applies them). Closing the card counts as finished.
#include "ui/render/launch_thread.h"
#include "ui/calm_motion.h"
#include "app/horizon_first_run.h"
#include "ui/public_profile_store.h"
#include "ui/render/horizon_workspace_style.h"

#include <QAbstractButton>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QEnterEvent>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <optional>
#include <QParallelAnimationGroup>
#include <QPointer>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRadialGradient>
#include <QRegularExpressionValidator>
#include <QResizeEvent>
#include <QScreen>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyle>
#include <QThread>
#include <QToolButton>
#include <QVBoxLayout>
#include <functional>

namespace pgn::ui {

struct FirstRunHardware {
    bool searched{};             // false: the search has not answered yet
    QStringList graphicsCards;   // "NVIDIA GeForce RTX 4070 · 12 GB"
    int processorThreads{};
};

// Everything the card needs from the application. Each function may be absent.
struct FirstRunContext {
    app::FirstRunFindings findings;
    // An installation already used: the pages open on these choices. Absent: the defaults.
    std::optional<app::FirstRunAnswers> current;
    QString defaultCorpusFolder;
    std::function<QString(const QString&)> validateCorpusFolder;  // an empty text accepts the folder
    std::function<QString(const QString&)> validateCoreFolder;    // an empty text accepts the folder
    std::function<QString(QWidget*, const QString&, const QString&)> pickFolder;  // title, start folder
    std::function<void(QObject*, std::function<void(FirstRunHardware)>)> probeHardware;
    bool animations{true};
};

enum class FirstRunResult { Completed, Closed };

namespace first_run {
// Horizon's own colours (window, top bar, panels, startup window, role switch).
inline constexpr auto inkBright = "#e8fffb";
inline constexpr auto inkSoft = "#a7c8d1";
inline constexpr auto inkMute = "#81aeb7";
inline constexpr auto mint = "#69efc5";
inline constexpr auto mintDone = "#2f8f84";
inline constexpr auto mintIdle = "#1d4850";
inline constexpr auto amber = "#ffad4a";
inline constexpr auto amberSoft = "#ffbd69";
inline constexpr auto edge = "#347076";
inline constexpr auto focus = "#90edda";
inline constexpr int pageCount = 4;

inline QString style()
{
    return HorizonWorkspaceControlStyle() + QStringLiteral(R"QSS(
        QLabel { color:#c9eee7; background:transparent; font:13px 'Segoe UI'; }
        QLabel[frRole="eyebrow"] { font:700 12px 'Segoe UI'; color:#69efc5; }
        QLabel[frRole="title"] { font:600 23px 'Segoe UI'; color:#e8fffb; }
        QLabel[frRole="sub"] { font:13px 'Segoe UI'; color:#a7c8d1; }
        QLabel[frRole="hint"] { font:12px 'Segoe UI'; color:#81aeb7; }
        QLabel[frRole="rowTitle"] { font:600 14px 'Segoe UI'; color:#e8fffb; }
        QLabel[frRole="rowText"] { font:12px 'Segoe UI'; color:#a7c8d1; }
        QLabel[frRole="pill"] { font:700 12px 'Segoe UI'; color:#69efc5; border:1px solid #2f8f84;
                                border-radius:10px; padding:2px 9px; }
        QLabel[frRole="pillAmber"] { font:700 12px 'Segoe UI'; color:#ffbd69; border:1px solid #8a6a35;
                                     border-radius:10px; padding:2px 9px; }
        QLabel[frRole="good"] { font:12px 'Segoe UI'; color:#69efc5; }
        QLabel[frRole="warn"] { font:12px 'Segoe UI'; color:#ffbd69; }
        QLabel[frRole="cardTitle"] { font:600 17px 'Segoe UI'; color:#e8fffb; }
        QLabel[frRole="cardTitleBig"] { font:600 21px 'Segoe UI'; color:#ffffff; }
        QLabel[frRole="cardText"] { font:13px 'Segoe UI'; color:#c9eee7; }
        QLabel[frRole="bullet"] { font:12px 'Segoe UI'; color:#a7c8d1; }
        QLabel[frRole="cell"] { font:700 12px 'Segoe UI'; color:#81aeb7; }
        QLabel[frRole="cellValue"] { font:600 14px 'Segoe UI'; color:#e8fffb; }
        QFrame[frRole="row"] { background:#08242d; border:1px solid #1d4850; border-radius:10px; }
        QFrame[frRole="option"] { background:#061b22; border:1px dashed #2a5a63; border-radius:10px; }
        QCheckBox { font:600 13px 'Segoe UI'; color:#e8fffb; spacing:10px; padding:2px 0; }
        QCheckBox:focus { color:#9ef5dc; }
        QCheckBox::indicator:focus { border-color:#e8fffb; }
        QPushButton { min-height:30px; background:#0a333a; color:#bdfbea; border:1px solid #337e85;
                      border-radius:8px; padding:0 14px; font:600 12px 'Segoe UI'; }
        QPushButton:hover { background:#13545a; color:#ffffff; border-color:#69efc5; }
        QPushButton:focus { border:1px solid #90edda; }
        QPushButton:disabled { color:#658387; border-color:#244248; background:#06171e; }
        QPushButton#pgn-first-run-next, QPushButton#pgn-first-run-leave-stay {
            min-height:40px; min-width:200px; font:700 14px 'Segoe UI'; color:#03231c; border:2px solid transparent;
            border-radius:10px; background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #9ef5dc,stop:1 #45cfa7); }
        QPushButton#pgn-first-run-next:hover, QPushButton#pgn-first-run-leave-stay:hover { background:#b9fbe8; color:#03231c; }
        QPushButton#pgn-first-run-next:focus, QPushButton#pgn-first-run-leave-stay:focus { border:2px solid #ffffff; }
        QPushButton#pgn-first-run-back { min-height:36px; background:transparent; border:1px solid transparent;
                                         color:#a7c8d1; font:600 13px 'Segoe UI'; }
        QPushButton#pgn-first-run-back:hover { color:#ffffff; border-color:#337e85; background:#0a2a31; }
        QPushButton#pgn-first-run-back:focus { border-color:#90edda; }
        QPushButton#pgn-first-run-leave { min-height:40px; font:600 13px 'Segoe UI'; }
        QToolButton#pgn-first-run-close { color:#81aeb7; background:transparent; border:1px solid transparent;
                                          border-radius:8px; font:14px 'Segoe UI'; min-width:30px; min-height:30px; }
        QToolButton#pgn-first-run-close:hover, QToolButton#pgn-first-run-close:focus {
            color:#ffffff; background:#0e2228; border-color:#397781; }
        QLineEdit#pgn-first-run-name { min-height:44px; font:600 18px 'Segoe UI'; border-radius:10px; padding:0 14px; }
    )QSS");
}

inline QLabel* label(const QString& text, const char* role, QWidget* parent, bool wrap = true)
{
    auto* item = new QLabel(text, parent);
    item->setProperty("frRole", QString::fromLatin1(role));
    item->setWordWrap(wrap);
    item->setTextFormat(Qt::PlainText);
    return item;
}

inline void restyle(QWidget* widget)
{
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}
}  // namespace first_run

// A small drawn pictogram: no image file to ship or keep up to date.
class FirstRunGlyph final : public QWidget {
public:
    enum Kind { Node, Light, Wallet, Chain, Folder, Corpus, Gpu, Cpu, Name };
    FirstRunGlyph(Kind kind, int size, QWidget* parent, const char* tint = first_run::mint)
        : QWidget(parent), kind_(kind), tint_(QString::fromLatin1(tint))
    {
        setFixedSize(size, size);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal s = width();
        QColor wash(tint_);
        wash.setAlpha(30);
        p.setPen(Qt::NoPen);
        p.setBrush(wash);
        p.drawRoundedRect(QRectF(0, 0, s, s), s * .26, s * .26);
        p.setPen(QPen(tint_, qMax<qreal>(1.6, s / 20), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        const auto at = [s](qreal x, qreal y) { return QPointF(x * s, y * s); };
        switch (kind_) {
        case Node: {  // one node linked to three others
            const QPointF centre = at(.5, .5), a = at(.24, .28), b = at(.78, .3), c = at(.5, .82);
            for (const auto& other : {a, b, c}) p.drawLine(centre, other);
            p.setBrush(tint_);
            p.drawEllipse(centre, s * .12, s * .12);
            for (const auto& other : {a, b, c}) p.drawEllipse(other, s * .065, s * .065);
            break;
        }
        case Light: {  // a lightning bolt
            QPolygonF bolt;
            bolt << at(.56, .16) << at(.3, .56) << at(.48, .56) << at(.42, .84) << at(.7, .42) << at(.52, .42);
            p.setBrush(tint_);
            p.drawPolygon(bolt);
            break;
        }
        case Wallet:
            p.drawRoundedRect(QRectF(at(.2, .3), at(.8, .74)), s * .07, s * .07);
            p.drawLine(at(.2, .42), at(.8, .42));
            p.setBrush(tint_);
            p.drawEllipse(at(.66, .58), s * .045, s * .045);
            break;
        case Chain:
            for (int i = 0; i < 3; ++i) p.drawRoundedRect(QRectF(at(.18 + i * .23, .4), QSizeF(s * .18, s * .2)), s * .04, s * .04);
            p.drawLine(at(.36, .5), at(.41, .5));
            p.drawLine(at(.59, .5), at(.64, .5));
            break;
        case Folder: {
            QPainterPath path;
            path.moveTo(at(.2, .34));
            path.lineTo(at(.42, .34));
            path.lineTo(at(.5, .42));
            path.lineTo(at(.8, .42));
            path.lineTo(at(.8, .74));
            path.lineTo(at(.2, .74));
            path.closeSubpath();
            p.drawPath(path);
            break;
        }
        case Corpus:
            for (int i = 0; i < 3; ++i) p.drawEllipse(QRectF(at(.24, .24 + i * .17), QSizeF(s * .52, s * .16)));
            break;
        case Gpu:
            p.drawRoundedRect(QRectF(at(.16, .34), at(.84, .68)), s * .05, s * .05);
            p.drawEllipse(at(.38, .51), s * .09, s * .09);
            p.drawEllipse(at(.64, .51), s * .09, s * .09);
            break;
        case Cpu:
            p.drawRoundedRect(QRectF(at(.3, .3), at(.7, .7)), s * .05, s * .05);
            for (int i = 0; i < 3; ++i) {
                const qreal t = .38 + i * .12;
                p.drawLine(at(t, .2), at(t, .3));
                p.drawLine(at(t, .7), at(t, .8));
                p.drawLine(at(.2, t), at(.3, t));
                p.drawLine(at(.7, t), at(.8, t));
            }
            break;
        case Name:
            p.drawEllipse(at(.5, .38), s * .13, s * .13);
            p.drawArc(QRectF(at(.26, .56), at(.74, .98)), 0, 180 * 16);
            break;
        }
    }

private:
    Kind kind_;
    QColor tint_;
};

// The page dots: the current one is longer, the visited ones can be clicked.
class FirstRunDots final : public QWidget {
public:
    explicit FirstRunDots(QWidget* parent) : QWidget(parent)
    {
        setObjectName("pgn-first-run-dots");
        setFixedSize(first_run::pageCount * 22 + 20, 30);
        setCursor(Qt::PointingHandCursor);
        setPage(0, 0, {});
    }
    std::function<void(int)> onPick;
    int current() const { return current_; }
    int reached() const { return reached_; }
    void setPage(int current, int reached, const QString& title)
    {
        current_ = current;
        reached_ = qMax(reached, current);
        setAccessibleName(QStringLiteral("Page %1 of %2").arg(current + 1).arg(first_run::pageCount));
        setAccessibleDescription(title);
        setToolTip(QStringLiteral("Page %1 of %2 · %3").arg(current + 1).arg(first_run::pageCount).arg(title));
        update();
    }
    // The page under a point, or -1.
    int pageAt(const QPoint& point) const
    {
        for (int i = 0; i < first_run::pageCount; ++i)
            if (dot(i).adjusted(-4, -9, 4, 9).contains(point)) return i;
        return -1;
    }
    QRectF dot(int index) const
    {
        qreal x = 4;
        for (int i = 0; i < index; ++i) x += (i == current_ ? 30 : 10) + 10;
        return QRectF(x, height() / 2. - 5, index == current_ ? 30 : 10, 10);
    }

protected:
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        const int page = pageAt(event->position().toPoint());
        // Back to a page already seen, never ahead of the answers.
        if (page >= 0 && page <= reached_ && page != current_ && onPick) onPick(page);
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        for (int i = 0; i < first_run::pageCount; ++i) {
            p.setBrush(QColor(i == current_ ? first_run::mint : i <= reached_ ? first_run::mintDone : first_run::mintIdle));
            p.drawRoundedRect(dot(i), 5, 5);
        }
    }

private:
    int current_{}, reached_{};
};

// One of the two role choices. A checkable button, so keyboard, screen readers
// and tests use it like any other; the labels inside only decorate it.
class FirstRunRoleCard final : public QAbstractButton {
public:
    FirstRunRoleCard(app::HorizonRole role, bool prominent, QWidget* parent)
        : QAbstractButton(parent), role_(role), prominent_(prominent)
    {
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(prominent ? 22 : 18, prominent ? 18 : 16, 18, prominent ? 16 : 14);
        box->setSpacing(prominent ? 8 : 7);
        auto* head = new QHBoxLayout;
        head->setSpacing(12);
        head->addWidget(new FirstRunGlyph(role == app::HorizonRole::FullNode ? FirstRunGlyph::Node : FirstRunGlyph::Light,
                                          prominent ? 46 : 36, this, prominent ? first_run::mint : first_run::inkSoft));
        auto* title = first_run::label(app::horizonRoleLabel(role), prominent ? "cardTitleBig" : "cardTitle", this, false);
        head->addWidget(title, 1);
        if (prominent) {
            badge_ = first_run::label(QStringLiteral("RECOMMENDED"), "pillAmber", this, false);
            head->addWidget(badge_, 0, Qt::AlignTop);
        }
        box->addLayout(head);
        text_ = first_run::label({}, "cardText", this);
        box->addWidget(text_);
        bullets_ = new QVBoxLayout;
        bullets_->setSpacing(3);
        box->addLayout(bullets_);
        box->addStretch(1);
        for (auto* child : findChildren<QWidget*>()) child->setAttribute(Qt::WA_TransparentForMouseEvents);
        connect(this, &QAbstractButton::toggled, this, [this] { update(); });
    }
    app::HorizonRole role() const { return role_; }
    void setTexts(const QString& text, const QStringList& bullets)
    {
        text_->setText(text);
        for (const auto& line : bullets) {
            auto* item = first_run::label(QStringLiteral("•  ") + line, "bullet", this);
            item->setAttribute(Qt::WA_TransparentForMouseEvents);
            bullets_->addWidget(item);
        }
        setAccessibleName(app::horizonRoleLabel(role_) + (prominent_ ? QStringLiteral(", recommended") : QString{}));
        setAccessibleDescription(text + QStringLiteral(" ") + bullets.join(QStringLiteral(". ")) + QStringLiteral("."));
    }
    QSize sizeHint() const override { return layout()->sizeHint(); }
    QSize minimumSizeHint() const override { return layout()->minimumSize(); }
    bool hasHeightForWidth() const override { return layout()->hasHeightForWidth(); }
    int heightForWidth(int width) const override { return layout()->heightForWidth(width); }

protected:
    bool hitButton(const QPoint& point) const override { return rect().contains(point); }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto bounds = QRectF(rect()).adjusted(1, 1, -1, -1);
        QLinearGradient fill(bounds.topLeft(), bounds.bottomLeft());
        if (isChecked()) {
            fill.setColorAt(0, QColor(prominent_ ? "#0d3a3f" : "#0b3035"));
            fill.setColorAt(1, QColor("#072229"));
        } else {
            fill.setColorAt(0, QColor(underMouse() ? "#0a2a31" : "#071d24"));
            fill.setColorAt(1, QColor("#05161c"));
        }
        QPainterPath shape;
        shape.addRoundedRect(bounds, 14, 14);
        p.fillPath(shape, fill);
        if (isChecked()) {  // the amber band of Horizon's active tab
            p.save();
            p.setClipPath(shape);
            p.fillRect(QRectF(bounds.left(), bounds.top(), 5, bounds.height()), QColor(first_run::amber));
            p.restore();
        }
        const bool focused = hasFocus();
        p.setPen(QPen(QColor(focused ? first_run::focus : isChecked() ? first_run::mint : underMouse() ? "#3e8a8f" : "#1f4f57"),
                      focused || isChecked() ? 2 : 1));
        p.setBrush(Qt::NoBrush);
        p.drawPath(shape);
        if (focused) {
            p.setPen(QPen(QColor(first_run::focus), 1, Qt::DotLine));
            p.drawRoundedRect(bounds.adjusted(4, 4, -4, -4), 10, 10);
        }
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }

private:
    app::HorizonRole role_;
    bool prominent_{};
    QLabel* text_{};
    QLabel* badge_{};
    QVBoxLayout* bullets_{};
};

// "Where it shows": the typed name appears, live, in a sample leaderboard.
class FirstRunNamePreview final : public QWidget {
public:
    explicit FirstRunNamePreview(QWidget* parent) : QWidget(parent)
    {
        setMinimumSize(210, 168);
        setAccessibleName(QStringLiteral("Preview: your name in the leaderboard"));
    }
    void setName(const QString& name)
    {
        name_ = name;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF bounds = QRectF(rect()).adjusted(.5, .5, -.5, -.5);
        p.setPen(QColor("#1d4850"));
        p.setBrush(QColor("#051820"));
        p.drawRoundedRect(bounds, 10, 10);
        QFont small(QStringLiteral("Segoe UI"));
        small.setPixelSize(12);
        small.setBold(true);
        p.setFont(small);
        p.setPen(QColor(first_run::inkMute));
        p.drawText(QRectF(14, 8, width() - 28, 22), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("WHERE IT SHOWS · LEADERBOARD"));
        const QStringList others{QStringLiteral("gap_hunter"), {}, QStringLiteral("PGN"), QStringLiteral("primes4ever")};
        QFont row(QStringLiteral("Segoe UI"));
        row.setPixelSize(13);
        for (int i = 0; i < others.size(); ++i) {
            const QRectF line(8, 36 + i * 31, width() - 16, 27);
            const bool mine = i == 1;
            if (mine) {
                p.setPen(QColor(first_run::mint));
                p.setBrush(QColor("#0d3a3f"));
                p.drawRoundedRect(line, 7, 7);
            }
            row.setBold(mine);
            p.setFont(row);
            p.setPen(QColor(mine ? first_run::inkBright : first_run::inkMute));
            p.drawText(line.adjusted(10, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, QString::number(i + 1));
            const auto shown = mine ? (name_.isEmpty() ? QStringLiteral("Your name") : name_) : others.at(i);
            p.drawText(line.adjusted(34, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft,
                       QFontMetricsF(row).elidedText(shown, Qt::ElideRight, line.width() - 44));
        }
    }

private:
    QString name_;
};

// The pages side by side: going forward slides to the left, Back to the right.
class FirstRunPager final : public QWidget {
public:
    explicit FirstRunPager(bool animations, QWidget* parent) : QWidget(parent), animations_(animations) {}
    void addPage(QWidget* page)
    {
        page->setParent(this);
        page->setVisible(pages_.isEmpty());
        pages_.append(page);
    }
    int current() const { return current_; }
    QWidget* page(int index) const { return pages_.value(index); }
    void setCurrent(int index)
    {
        if (index == current_ || index < 0 || index >= pages_.size()) return;
        auto* from = pages_[current_];
        auto* to = pages_[index];
        const int direction = index > current_ ? 1 : -1;
        current_ = index;
        if (slide_) { slide_->stop(); delete slide_.data(); }
        for (auto* other : pages_) if (other != from && other != to) other->hide();
        to->setGeometry(rect());
        to->show();
        const bool calm = !animations_ || !isVisible() || calmMotion();
        if (calm) {
            from->hide();
            return;
        }
        auto* group = new QParallelAnimationGroup(this);
        const auto move = [&](QWidget* page, QPoint start, QPoint end) {
            auto* animation = new QPropertyAnimation(page, "pos", group);
            animation->setDuration(360);
            animation->setEasingCurve(QEasingCurve::OutCubic);
            animation->setStartValue(start);
            animation->setEndValue(end);
            group->addAnimation(animation);
        };
        move(from, QPoint(0, 0), QPoint(-direction * width(), 0));
        move(to, QPoint(direction * width(), 0), QPoint(0, 0));
        slide_ = group;
        connect(group, &QAbstractAnimation::finished, this, [this, from] {
            if (pages_.value(current_) != from) from->hide();
        });
        group->start();
    }
    QSize minimumSizeHint() const override
    {
        QSize size;
        for (auto* page : pages_) size = size.expandedTo(page->minimumSizeHint());
        return size;
    }
    QSize sizeHint() const override
    {
        QSize size;
        for (auto* page : pages_) size = size.expandedTo(page->sizeHint());
        return size;
    }

protected:
    void resizeEvent(QResizeEvent*) override
    {
        if (slide_ && slide_->state() == QAbstractAnimation::Running) slide_->setCurrentTime(slide_->totalDuration());
        if (auto* page = pages_.value(current_)) page->setGeometry(rect());
    }

private:
    QVector<QWidget*> pages_;
    QPointer<QParallelAnimationGroup> slide_;
    int current_{};
    bool animations_{};
};

// The card itself: header, pages, footer.
class FirstRunCard final : public QFrame {
public:
    FirstRunCard(FirstRunContext context, QWidget* parent) : QFrame(parent), context_(std::move(context))
    {
        setObjectName("pgn-first-run-card");
        setAccessibleName(QStringLiteral("Welcome to PGN Horizon"));
        setStyleSheet(first_run::style());
        setFocusPolicy(Qt::NoFocus);
        corpusFolder_ = context_.defaultCorpusFolder;

        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(30, 18, 30, 20);
        box->setSpacing(10);

        auto* head = new QHBoxLayout;
        step_ = first_run::label({}, "eyebrow", this, false);
        step_->setObjectName("pgn-first-run-step");
        head->addWidget(step_, 1);
        close_ = new QToolButton(this);
        close_->setObjectName("pgn-first-run-close");
        close_->setText(QStringLiteral("✕"));
        close_->setCursor(Qt::PointingHandCursor);
        close_->setAccessibleName(QStringLiteral("Skip the setup"));
        close_->setToolTip(QStringLiteral("Skip the setup (Esc)"));
        head->addWidget(close_);
        box->addLayout(head);

        views_ = new QStackedWidget(this);
        pager_ = new FirstRunPager(context_.animations, views_);
        pager_->addPage(rolePage());
        pager_->addPage(dataPage());
        pager_->addPage(namePage());
        pager_->addPage(readyPage());
        views_->addWidget(pager_);
        views_->addWidget(leaveView());
        views_->addWidget(launchView());
        box->addWidget(views_, 1);

        footer_ = new QWidget(this);
        auto* foot = new QHBoxLayout(footer_);
        foot->setContentsMargins(0, 4, 0, 0);
        back_ = new QPushButton(QStringLiteral("←  Back"), footer_);
        back_->setObjectName("pgn-first-run-back");
        back_->setCursor(Qt::PointingHandCursor);
        back_->setAccessibleName(QStringLiteral("Back to the previous page"));
        back_->setMinimumWidth(110);
        dots_ = new FirstRunDots(footer_);
        next_ = new QPushButton(footer_);
        next_->setObjectName("pgn-first-run-next");
        next_->setCursor(Qt::PointingHandCursor);
        foot->addWidget(back_);
        foot->addStretch(1);
        foot->addWidget(dots_);
        foot->addStretch(1);
        foot->addWidget(next_);
        box->addWidget(footer_);

        connect(close_, &QToolButton::clicked, this, [this] { askToLeave(); });
        connect(back_, &QPushButton::clicked, this, [this] { goTo(pager_->current() - 1); });
        connect(next_, &QPushButton::clicked, this, [this] {
            if (pager_->current() + 1 < first_run::pageCount) goTo(pager_->current() + 1);
            else finish(FirstRunResult::Completed);
        });
        dots_->onPick = [this](int page) { goTo(page); };

        setTabOrder(full_, corpus_);
        setTabOrder(corpus_, light_);
        openOnCurrentChoices();
        present();
        presentHardware();
        // The search starts now, so the answer is there when the last page is reached.
        if (context_.probeHardware) {
            const QPointer<FirstRunCard> weak(this);
            context_.probeHardware(this, [weak](FirstRunHardware hardware) {
                if (!weak) return;
                hardware.searched = true;
                weak->hardware_ = std::move(hardware);
                weak->presentHardware();
            });
        } else {
            hardware_.searched = true;
            presentHardware();
        }
    }

    // Called once, with the answers (the defaults when the card was closed).
    std::function<void(FirstRunResult, app::FirstRunAnswers)> onDone;

    int page() const { return pager_->current(); }
    bool finished() const { return finished_; }
    bool leaving() const { return views_->currentIndex() == 1; }

    app::FirstRunAnswers answers() const
    {
        app::FirstRunAnswers answers;
        answers.role = light_->isChecked() ? app::HorizonRole::LightMiner : app::HorizonRole::FullNode;
        const bool fullNode = answers.role == app::HorizonRole::FullNode;
        answers.extraCorpusWanted = fullNode && corpus_->isChecked();
        if (answers.extraCorpusWanted && corpusFolder_ != context_.defaultCorpusFolder) answers.extraCorpusFolder = corpusFolder_;
        if (fullNode) answers.existingCoreFolder = coreFolder_;
        const auto name = validName();
        answers.name = name.isEmpty() ? QString{} : name_->text();
        answers.publishName = !name.isEmpty() && publish_->isChecked();
        answers.autoMine = autoMine_->isChecked();
        answers.mineAtEveryOpening = everyOpening_->isChecked();
        return answers;
    }

    // The steps of the real start, shown while the main window is being built.
    void setLaunchStep(const QString& text)
    {
        // Horizon passes its steps here once the choices are written; what could not be written is in the notice.
        using State = LaunchThread::State;
        if (launchThread_->steps().value(0).state == State::Running) {
            const bool noted = !launchNotice_->text().isEmpty();
            launchThread_->set(0, noted ? State::Noted : State::Done, noted ? QStringLiteral("See the note below") : QStringLiteral("Saved"));
        }
        const bool ready = text == QStringLiteral("Interface ready");
        launchThread_->set(1, ready ? State::Done : State::Running, ready ? QStringLiteral("Ready") : QStringLiteral("Opening…"));
        launchDetail_->setText(text);
        launchDetail_->repaint();
    }
    void addLaunchNotice(const QString& text)
    {
        launchNotice_->setText(launchNotice_->text().isEmpty() ? text : launchNotice_->text() + QStringLiteral("\n") + text);
        launchNotice_->setVisible(true);
    }

    // The window's own close button, or Esc.
    void askToLeave()
    {
        if (finished_) return;
        if (leaving()) { finish(FirstRunResult::Closed); return; }
        views_->setCurrentIndex(1);
        footer_->hide();
        close_->hide();
        step_->setText(QStringLiteral("SKIP THE SETUP?"));
        stay_->setFocus();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto bounds = QRectF(rect()).adjusted(1, 1, -1, -1);
        QLinearGradient fill(bounds.topLeft(), bounds.bottomLeft());
        fill.setColorAt(0, QColor("#07202a"));
        fill.setColorAt(1, QColor("#04141b"));
        p.setPen(QPen(QColor(first_run::edge), 1.2));
        p.setBrush(fill);
        p.drawRoundedRect(bounds, 20, 20);
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        if (finished_) { event->accept(); return; }
        const auto* focused = QApplication::focusWidget();
        const bool typing = qobject_cast<const QLineEdit*>(focused) != nullptr;
        const int key = event->key();
        if (key == Qt::Key_Escape) {
            if (leaving()) keepGoing(); else askToLeave();
        } else if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            if (event->isAutoRepeat()) { event->accept(); return; }
            // A focused secondary button answers for itself; anything else confirms the page.
            auto* button = qobject_cast<QPushButton*>(QApplication::focusWidget());
            if (leaving()) (button ? button : stay_)->click();
            else if (button && isAncestorOf(button)) button->click();
            else next_->click();
        } else if (leaving()) {
            QFrame::keyPressEvent(event);
            return;
        } else if ((key == Qt::Key_Left && (event->modifiers() & Qt::AltModifier)) || (key == Qt::Key_Backspace && !typing)) {
            if (pager_->current() > 0) goTo(pager_->current() - 1);
        } else if ((key == Qt::Key_Left || key == Qt::Key_Right) && !typing && pager_->current() == 0) {
            auto* target = key == Qt::Key_Left ? full_ : light_;
            if (target->isEnabled()) {  // a card the chain refuses is never chosen, not even by keyboard
                target->setChecked(true);
                target->setFocus();
            }
        } else {
            QFrame::keyPressEvent(event);
            return;
        }
        event->accept();
    }

private:
    void openOnCurrentChoices()
    {
        if (!context_.current) return;
        const auto current = *context_.current;
        if (current.role == app::HorizonRole::LightMiner && light_->isEnabled()) light_->setChecked(true);
        if (!current.extraCorpusFolder.isEmpty()) corpusFolder_ = current.extraCorpusFolder;
        corpus_->setChecked(current.extraCorpusWanted);
        if (!current.name.isEmpty() && !current.publishName) publishChoice_ = false;  // refused before: not ticked by itself
        name_->setText(current.name);
        autoMine_->setChecked(current.autoMine);
        everyOpening_->setChecked(current.mineAtEveryOpening);
    }

    FirstRunContext context_;
    FirstRunHardware hardware_;
    QString coreFolder_, corpusFolder_;
    bool finished_{};
    int reached_{};

    QLabel* step_{};
    QToolButton* close_{};
    QStackedWidget* views_{};
    FirstRunPager* pager_{};
    QWidget* footer_{};
    QPushButton* back_{};
    QPushButton* next_{};
    FirstRunDots* dots_{};
    // Page 1
    FirstRunRoleCard* full_{};
    FirstRunRoleCard* light_{};
    QCheckBox* corpus_{};
    QFrame* corpusOption_{};
    // Page 2
    QLabel* dataTitle_{};
    QLabel* dataSub_{};
    QLabel* walletTitle_{};
    QLabel* walletText_{};
    QLabel* walletPill_{};
    QPushButton* walletPick_{};
    QLabel* coreError_{};
    QLabel* chainTitle_{};
    QLabel* chainText_{};
    QLabel* chainPill_{};
    QFrame* corpusRow_{};
    QLabel* corpusText_{};
    QLabel* corpusError_{};
    QLabel* dataNote_{};
    // Page 3
    QLineEdit* name_{};
    QLabel* nameState_{};
    QCheckBox* publish_{};
    std::optional<bool> publishChoice_;  // the user's last click on the box; unticked by them = never ticked for them
    QLabel* publishText_{};
    FirstRunNamePreview* preview_{};
    // Page 4
    QLabel* gpuTitle_{};
    QLabel* gpuText_{};
    QLabel* gpuPill_{};
    QLabel* cpuTitle_{};
    QCheckBox* autoMine_{};
    QCheckBox* everyOpening_{};
    QLabel* autoMineText_{};
    QLabel* recapMode_{};
    QLabel* recapWallet_{};
    QLabel* recapChain_{};
    QLabel* recapName_{};
    // Leave and launch
    QPushButton* stay_{};
    QPushButton* leave_{};
    QLabel* launchTitle_{};
    QLabel* launchDetail_{};
    QLabel* launchNotice_{};
    LaunchThread* launchThread_{};

    static QStringList pageTitles()
    {
        return {QStringLiteral("Your role"), QStringLiteral("Your data"), QStringLiteral("Your name"), QStringLiteral("Ready")};
    }

    QWidget* pageShell(const QString& title, const QString& subtitle, QVBoxLayout*& content, QLabel** titleOut = nullptr,
                       QLabel** subtitleOut = nullptr)
    {
        auto* page = new QWidget;
        content = new QVBoxLayout(page);
        content->setContentsMargins(0, 0, 0, 0);
        content->setSpacing(10);
        auto* heading = first_run::label(title, "title", page);
        auto* sub = first_run::label(subtitle, "sub", page);
        content->addWidget(heading);
        content->addWidget(sub);
        content->addSpacing(4);
        if (titleOut) *titleOut = heading;
        if (subtitleOut) *subtitleOut = sub;
        return page;
    }

    // A framed line: pictogram, two lines of text, a state pill, an optional button.
    QFrame* row(QWidget* parent, FirstRunGlyph::Kind glyph, QLabel*& title, QLabel*& text, QLabel** pill = nullptr,
                QPushButton** button = nullptr)
    {
        auto* frame = new QFrame(parent);
        frame->setProperty("frRole", "row");
        auto* line = new QHBoxLayout(frame);
        line->setContentsMargins(14, 9, 14, 9);
        line->setSpacing(12);
        line->addWidget(new FirstRunGlyph(glyph, 34, frame));
        auto* texts = new QVBoxLayout;
        texts->setSpacing(1);
        title = first_run::label({}, "rowTitle", frame);
        text = first_run::label({}, "rowText", frame);
        texts->addWidget(title);
        texts->addWidget(text);
        line->addLayout(texts, 1);
        if (pill) {
            *pill = first_run::label({}, "pill", frame, false);
            line->addWidget(*pill, 0, Qt::AlignVCenter);
        }
        if (button) {
            *button = new QPushButton(frame);
            (*button)->setCursor(Qt::PointingHandCursor);
            line->addWidget(*button, 0, Qt::AlignVCenter);
        }
        return frame;
    }

    // ---- Page 1: the role ---------------------------------------------------
    QWidget* rolePage()
    {
        QVBoxLayout* content{};
        auto* page = pageShell(QStringLiteral("How do you want to join the network?"),
                               QStringLiteral("Pick one. You can switch later from the top bar, with one click."), content);
        auto* cards = new QHBoxLayout;
        cards->setSpacing(14);

        auto* main = new QVBoxLayout;
        main->setSpacing(8);
        full_ = new FirstRunRoleCard(app::HorizonRole::FullNode, true, page);
        full_->setObjectName("pgn-first-run-role-full");
        full_->setTexts(QStringLiteral("Your own copy of the chain. You check everything yourself, you mine, "
                                       "and you make the network stronger."),
                        {QStringLiteral("Mines, verifies and serves other miners"),
                         QStringLiteral("Nobody to trust, nobody to wait for"),
                         QStringLiteral("Needs disk space and a first sync")});
        main->addWidget(full_, 1);

        // The extra corpus belongs to the Full Node: an option of that card, not a third role.
        corpusOption_ = new QFrame(page);
        corpusOption_->setProperty("frRole", "option");
        auto* option = new QVBoxLayout(corpusOption_);
        option->setContentsMargins(14, 8, 14, 9);
        option->setSpacing(3);
        auto* optionHead = new QHBoxLayout;
        optionHead->setSpacing(10);
        optionHead->addWidget(new FirstRunGlyph(FirstRunGlyph::Corpus, 26, corpusOption_, first_run::amberSoft));
        corpus_ = new QCheckBox(QStringLiteral("Extra corpus: I want it when it is ready"), corpusOption_);
        corpus_->setObjectName("pgn-first-run-corpus");
        corpus_->setCursor(Qt::PointingHandCursor);
        corpus_->setAccessibleName(QStringLiteral("Extra corpus, coming soon: I want it when it is ready"));
        optionHead->addWidget(corpus_, 1);
        optionHead->addWidget(first_run::label(QStringLiteral("COMING SOON"), "pillAmber", corpusOption_, false));
        option->addLayout(optionHead);
        const auto corpusText = QStringLiteral("The research data behind Number Lens, much larger than the chain. "
                                               "Nothing is downloaded today: Horizon only remembers your wish.");
        option->addWidget(first_run::label(corpusText, "hint", corpusOption_));
        corpus_->setAccessibleDescription(corpusText);
        main->addWidget(corpusOption_);
        cards->addLayout(main, 11);

        light_ = new FirstRunRoleCard(app::HorizonRole::LightMiner, false, page);
        light_->setObjectName("pgn-first-run-role-light");
        light_->setTexts(QStringLiteral("Mine in a few seconds. Nothing to download: a full node hands you the work."),
                         {QStringLiteral("Wallet created for you"), QStringLiteral("Tiny disk use"),
                          QStringLiteral("Relies on a full node being reachable")});
        cards->addWidget(light_, 7);
        content->addLayout(cards, 1);

        auto* notes = new QHBoxLayout;
        notes->addWidget(first_run::label(QStringLiteral("Testnet: coins have no value"), "hint", page, false));
        notes->addStretch(1);
        notes->addWidget(first_run::label(QStringLiteral("Nothing starts until the last page"), "hint", page, false));
        content->addLayout(notes);

        auto* group = new QButtonGroup(page);
        group->setExclusive(true);
        group->addButton(full_);
        group->addButton(light_);
        full_->setChecked(true);
        connect(group, &QButtonGroup::buttonToggled, this, [this](QAbstractButton*, bool on) { if (on) present(); });
        connect(corpus_, &QCheckBox::toggled, this, [this] { present(); });
        return page;
    }

    // ---- Page 2: the data ---------------------------------------------------
    QWidget* dataPage()
    {
        QVBoxLayout* content{};
        auto* page = pageShell({}, {}, content, &dataTitle_, &dataSub_);
        content->setSpacing(8);
        content->addWidget(row(page, FirstRunGlyph::Wallet, walletTitle_, walletText_, &walletPill_, &walletPick_));
        walletPick_->setObjectName("pgn-first-run-wallet-pick");
        coreError_ = first_run::label({}, "warn", page);
        coreError_->setObjectName("pgn-first-run-core-error");
        coreError_->hide();
        content->addWidget(coreError_);
        content->addWidget(row(page, FirstRunGlyph::Chain, chainTitle_, chainText_, &chainPill_));

        QLabel* homeTitle{};
        QLabel* homeText{};
        content->addWidget(row(page, FirstRunGlyph::Folder, homeTitle, homeText));
        homeTitle->setText(QStringLiteral("Stored in the Horizon folder"));
        const auto space = app::firstRunFreeSpaceText(context_.findings.freeBytes);
        homeText->setText(QDir::toNativeSeparators(context_.findings.home) + (space.isEmpty() ? QString{} : QStringLiteral("  ·  ") + space));
        homeText->setObjectName("pgn-first-run-home");

        QLabel* corpusTitle{};
        QPushButton* corpusPick{};
        corpusRow_ = row(page, FirstRunGlyph::Corpus, corpusTitle, corpusText_, nullptr, &corpusPick);
        corpusRow_->setObjectName("pgn-first-run-corpus-row");
        corpusTitle->setText(QStringLiteral("Extra corpus folder · used when the corpus is ready"));
        corpusPick->setText(QStringLiteral("Change…"));
        corpusPick->setObjectName("pgn-first-run-corpus-pick");
        corpusPick->setAccessibleName(QStringLiteral("Change the extra corpus folder"));
        content->addWidget(corpusRow_);
        corpusError_ = first_run::label({}, "warn", page);
        corpusError_->hide();
        content->addWidget(corpusError_);

        content->addStretch(1);
        dataNote_ = first_run::label({}, "hint", page);
        content->addWidget(dataNote_);

        connect(walletPick_, &QPushButton::clicked, this, [this] {
            if (!coreFolder_.isEmpty()) {  // undo
                coreFolder_.clear();
                coreError_->hide();
                present();
                return;
            }
            const auto folder = pickFolder(QStringLiteral("Choose your existing PGN Core data folder"), {});
            if (folder.isEmpty()) return;
            const auto error = context_.validateCoreFolder ? context_.validateCoreFolder(folder) : QString{};
            coreError_->setText(error);
            coreError_->setVisible(!error.isEmpty());
            if (error.isEmpty()) coreFolder_ = folder;
            present();
        });
        connect(corpusPick, &QPushButton::clicked, this, [this] {
            const auto folder = pickFolder(QStringLiteral("Choose a folder for the extra corpus"), corpusFolder_);
            if (folder.isEmpty()) return;
            const auto error = context_.validateCorpusFolder ? context_.validateCorpusFolder(folder) : QString{};
            corpusError_->setText(error);
            corpusError_->setVisible(!error.isEmpty());
            if (error.isEmpty()) corpusFolder_ = folder;
            present();
        });
        return page;
    }

    QString pickFolder(const QString& title, const QString& start)
    {
        const auto folder = context_.pickFolder ? context_.pickFolder(this, title, start)
                                                : QFileDialog::getExistingDirectory(window(), title, start);
        return folder.isEmpty() ? QString{} : QDir::cleanPath(folder);
    }

    // ---- Page 3: the name ---------------------------------------------------
    QWidget* namePage()
    {
        QVBoxLayout* content{};
        auto* page = pageShell(QStringLiteral("What should we call you?"),
                               QStringLiteral("The name credited with your discoveries. A pseudonym is welcome."), content);
        auto* columns = new QHBoxLayout;
        columns->setSpacing(18);
        auto* left = new QVBoxLayout;
        left->setSpacing(7);
        name_ = new QLineEdit(page);
        name_->setObjectName("pgn-first-run-name");
        name_->setMaxLength(publicNameMaximumLength);
        name_->setValidator(new QRegularExpressionValidator(publicNameCharacters(), name_));
        name_->setPlaceholderText(QStringLiteral("Your name"));
        name_->setAccessibleName(QStringLiteral("Your public name"));
        name_->setAccessibleDescription(QStringLiteral("Up to 48 characters: letters, digits, spaces and . _ ' -"));
        left->addWidget(name_);
        nameState_ = first_run::label({}, "hint", page);
        nameState_->setObjectName("pgn-first-run-name-state");
        left->addWidget(nameState_);
        left->addSpacing(8);

        // A published name is permanent, and it says so. The box ticks itself as soon as a name is typed
        // (Alex, 10 Dec: "s'il saisit son pseudo, le pseudo est publié"); unticking it is respected.
        auto* agreement = new QFrame(page);
        agreement->setProperty("frRole", "row");
        auto* agree = new QVBoxLayout(agreement);
        agree->setContentsMargins(14, 10, 14, 11);
        agree->setSpacing(4);
        publish_ = new QCheckBox(QStringLiteral("Publish this name on the network"), agreement);
        publish_->setObjectName("pgn-first-run-publish");
        publish_->setCursor(Qt::PointingHandCursor);
        publish_->setAccessibleName(QStringLiteral("Publish this name on the network, permanently"));
        agree->addWidget(publish_);
        publishText_ = first_run::label({}, "rowText", agreement);
        publishText_->setObjectName("pgn-first-run-publish-text");
        agree->addWidget(publishText_);
        left->addWidget(agreement);
        left->addStretch(1);
        left->addWidget(first_run::label(QStringLiteral("Leave the field empty to stay anonymous as \"PGN\". "
                                                        "You can choose or change your name later from PROFILE."), "hint", page));
        columns->addLayout(left, 3);
        preview_ = new FirstRunNamePreview(page);
        columns->addWidget(preview_, 2, Qt::AlignTop);
        content->addLayout(columns, 1);

        connect(name_, &QLineEdit::textChanged, this, [this] { present(); });
        // Horizon ticks or unticks the box only under a QSignalBlocker: a toggled signal is always the user's own.
        connect(publish_, &QCheckBox::toggled, this, [this](bool on) { publishChoice_ = on; present(); });
        return page;
    }

    // The canonical name, or an empty text when the field is empty, invalid or "PGN".
    QString validName() const
    {
        const auto name = canonicalPublicName(name_->text());
        return name && !name_->text().trimmed().isEmpty() && *name != QStringLiteral("PGN") ? *name : QString{};
    }

    // ---- Page 4: ready ------------------------------------------------------
    QWidget* readyPage()
    {
        QVBoxLayout* content{};
        auto* page = pageShell(QStringLiteral("Ready to mine"),
                               QStringLiteral("Here is what Horizon found on this computer, and what it will do."), content);
        content->setSpacing(8);
        auto* tiles = new QHBoxLayout;
        tiles->setSpacing(10);
        tiles->addWidget(row(page, FirstRunGlyph::Gpu, gpuTitle_, gpuText_, &gpuPill_), 3);
        gpuTitle_->setObjectName("pgn-first-run-gpu");
        QLabel* cpuText{};
        tiles->addWidget(row(page, FirstRunGlyph::Cpu, cpuTitle_, cpuText), 2);
        cpuText->setText(QStringLiteral("Used for verification"));
        content->addLayout(tiles);

        auto* mining = new QFrame(page);
        mining->setProperty("frRole", "row");
        auto* mine = new QVBoxLayout(mining);
        mine->setContentsMargins(14, 10, 14, 11);
        mine->setSpacing(3);
        autoMine_ = new QCheckBox(QStringLiteral("Start mining as soon as Horizon is ready"), mining);
        autoMine_->setObjectName("pgn-first-run-automine");
        autoMine_->setCursor(Qt::PointingHandCursor);
        autoMine_->setChecked(true);
        autoMine_->setAccessibleName(autoMine_->text());
        mine->addWidget(autoMine_);
        autoMineText_ = first_run::label({}, "rowText", mining);
        mine->addWidget(autoMineText_);
        // Alex 20 Dec 2026 (Robert): the box above is for this time only; this one is for every opening.
        everyOpening_ = new QCheckBox(QStringLiteral("Start mining every time Horizon opens"), mining);
        everyOpening_->setObjectName("pgn-first-run-every-opening");
        everyOpening_->setCursor(Qt::PointingHandCursor);
        everyOpening_->setAccessibleName(everyOpening_->text());
        everyOpening_->setAccessibleDescription(QStringLiteral("The devices that were mining when Horizon closed start again. Change it later from your profile badge."));
        // One line only: page 4 must still fit 800x600 (first_run_overlay_test).
        everyOpening_->setToolTip(QStringLiteral("The cards that were mining when Horizon closed start again. Change it later from your profile badge, top right."));
        mine->addWidget(everyOpening_);
        content->addWidget(mining);

        auto* recap = new QFrame(page);
        recap->setProperty("frRole", "row");
        recap->setObjectName("pgn-first-run-recap");
        auto* grid = new QGridLayout(recap);
        grid->setContentsMargins(14, 9, 14, 10);
        grid->setHorizontalSpacing(16);
        grid->setVerticalSpacing(1);
        const auto cell = [&](int column, const QString& caption, const char* name) {
            grid->addWidget(first_run::label(caption, "cell", recap, false), 0, column);
            auto* value = first_run::label({}, "cellValue", recap);
            value->setObjectName(QString::fromLatin1(name));
            grid->addWidget(value, 1, column, Qt::AlignTop);
            grid->setColumnStretch(column, 1);
            return value;
        };
        recapMode_ = cell(0, QStringLiteral("MODE"), "pgn-first-run-recap-mode");
        recapWallet_ = cell(1, QStringLiteral("WALLET"), "pgn-first-run-recap-wallet");
        recapChain_ = cell(2, QStringLiteral("CHAIN"), "pgn-first-run-recap-chain");
        recapName_ = cell(3, QStringLiteral("NAME"), "pgn-first-run-recap-name");
        content->addWidget(recap);
        content->addStretch(1);
        content->addWidget(first_run::label(QStringLiteral("This assistant shows once for each version. Mode, name and folders stay editable "
                                                           "from the top bar, PROFILE and Wallet."), "hint", page));
        connect(autoMine_, &QCheckBox::toggled, this, [this] { present(); });
        return page;
    }

    // ---- Leaving before the end --------------------------------------------
    QWidget* leaveView()
    {
        auto* view = new QWidget;
        auto* box = new QVBoxLayout(view);
        box->setContentsMargins(40, 0, 40, 0);
        box->setSpacing(12);
        box->addStretch(2);
        box->addWidget(first_run::label(QStringLiteral("Skip the setup?"), "title", view));
        auto* text = first_run::label(
            (context_.current ? QStringLiteral("Horizon keeps your current choices: nothing is changed.")
                              : QStringLiteral("Horizon will start now as a Full Node, with the default choices: no name is "
                                               "published and mining waits for you.")) +
            QStringLiteral("\n\nThis assistant will not come back for this version. Mode, name and folders stay editable from "
                           "the top bar, PROFILE and Wallet."), "sub", view);
        text->setObjectName("pgn-first-run-leave-text");
        box->addWidget(text);
        box->addSpacing(10);
        auto* buttons = new QHBoxLayout;
        leave_ = new QPushButton(QStringLiteral("Skip and start Horizon"), view);
        leave_->setObjectName("pgn-first-run-leave");
        leave_->setCursor(Qt::PointingHandCursor);
        stay_ = new QPushButton(QStringLiteral("Keep going"), view);
        stay_->setObjectName("pgn-first-run-leave-stay");
        stay_->setCursor(Qt::PointingHandCursor);
        stay_->setAccessibleName(QStringLiteral("Keep going with the setup"));
        leave_->setAccessibleName(leave_->text());
        buttons->addWidget(leave_);
        buttons->addStretch(1);
        buttons->addWidget(stay_);
        box->addLayout(buttons);
        box->addStretch(3);
        connect(stay_, &QPushButton::clicked, this, [this] { keepGoing(); });
        connect(leave_, &QPushButton::clicked, this, [this] { finish(FirstRunResult::Closed); });
        return view;
    }

    void keepGoing()
    {
        if (finished_ || !leaving()) return;
        views_->setCurrentIndex(0);
        footer_->show();
        close_->show();
        present();
        focusPage();
    }

    // ---- The start itself ---------------------------------------------------
    QWidget* launchView()
    {
        auto* view = new QWidget;
        auto* box = new QVBoxLayout(view);
        box->setContentsMargins(40, 0, 40, 0);
        box->setSpacing(10);
        box->addStretch(2);
        launchTitle_ = first_run::label({}, "title", view);
        launchTitle_->setObjectName("pgn-first-run-launch-title");
        box->addWidget(launchTitle_);
        launchDetail_ = first_run::label(QStringLiteral("Horizon opens in a moment."), "sub", view);
        launchDetail_->setObjectName("pgn-first-run-launch-detail");
        box->addWidget(launchDetail_);
        box->addSpacing(8);
        launchThread_ = new LaunchThread(view);
        box->addWidget(launchThread_);
        launchNotice_ = first_run::label({}, "warn", view);
        launchNotice_->setObjectName("pgn-first-run-launch-notice");
        launchNotice_->hide();
        box->addWidget(launchNotice_);
        box->addStretch(3);
        return view;
    }

    void finish(FirstRunResult result)
    {
        if (finished_) return;  // a double click answers once
        finished_ = true;
        const bool unchanged = result == FirstRunResult::Closed && context_.current;
        const auto chosen = result == FirstRunResult::Completed ? answers()
                            : unchanged ? *context_.current : app::firstRunDefaults();
        const bool fullNode = chosen.role == app::HorizonRole::FullNode;
        launchTitle_->setText(QStringLiteral("Starting your %1").arg(app::horizonRoleLabel(chosen.role)));
        // A step to come is never checked here: it says Pending, and what it will do.
        using State = LaunchThread::State;
        QList<LaunchThread::Step> steps{
            unchanged ? LaunchThread::Step{QStringLiteral("Your choices"), QStringLiteral("Unchanged"), State::Done}
                      : LaunchThread::Step{QStringLiteral("Your choices"), QStringLiteral("Saving…"), State::Running},
            {QStringLiteral("Horizon"), QStringLiteral("Pending")},
            fullNode ? LaunchThread::Step{QStringLiteral("Your node"), QStringLiteral("Pending · it starts, then syncs the chain")}
                     : LaunchThread::Step{QStringLiteral("Your wallet"), QStringLiteral("Pending · Horizon creates it if there is none")}};
        if (chosen.publishName && !(context_.current && context_.current->publishName && context_.current->name == chosen.name))
            steps.append({QStringLiteral("Your name"), QStringLiteral("Pending · published when the network is ready")});
        if (!unchanged) steps.append({QStringLiteral("Mining"), chosen.autoMine ? QStringLiteral("Pending · it starts by itself") : QStringLiteral("Waits for you")});
        launchThread_->setSteps(std::move(steps));
        step_->setText(QStringLiteral("PGN HORIZON"));
        footer_->hide();
        close_->hide();
        views_->setCurrentIndex(2);
        setAccessibleDescription(launchTitle_->text());
        repaint();
        if (onDone) onDone(result, chosen);
    }

    void goTo(int page)
    {
        if (finished_ || page < 0 || page >= first_run::pageCount || page == pager_->current()) return;
        reached_ = qMax(reached_, page);
        pager_->setCurrent(page);
        present();
        focusPage();
    }

    // The eye and the keyboard land on the first useful thing of each page.
    void focusPage()
    {
        switch (pager_->current()) {
        case 0: (light_->isChecked() ? light_ : full_)->setFocus(); break;
        case 2: name_->setFocus(); break;
        default: next_->setFocus(); break;
        }
    }

    void presentHardware()
    {
        const int threads = hardware_.processorThreads > 0 ? hardware_.processorThreads : QThread::idealThreadCount();
        cpuTitle_->setText(QStringLiteral("Processor · %1 threads").arg(threads));
        if (!hardware_.searched) {
            gpuTitle_->setText(QStringLiteral("Looking for your graphics card…"));
            gpuText_->setText(QStringLiteral("This takes a few seconds."));
            gpuPill_->hide();
        } else if (hardware_.graphicsCards.isEmpty()) {
            gpuTitle_->setText(QStringLiteral("No compatible graphics card found"));
            gpuText_->setText(QStringLiteral("Horizon will look again once it has started."));
            gpuPill_->hide();
        } else {
            gpuTitle_->setText(hardware_.graphicsCards.first());
            gpuText_->setText(hardware_.graphicsCards.size() > 1
                                  ? QStringLiteral("and %1 more · detected by the mining engine").arg(hardware_.graphicsCards.size() - 1)
                                  : QStringLiteral("Detected by the mining engine"));
            gpuPill_->setText(QStringLiteral("FOUND"));
            gpuPill_->show();
        }
    }

    // Every text that depends on an answer is set here, so Back and the dots
    // always show the pages in step with the current answers.
    void present()
    {
        const bool lightMiner = light_->isChecked();
        const int page = pager_->current();
        const auto titles = pageTitles();
        if (!leaving() && !finished_)
            step_->setText(page == 0 ? QStringLiteral("WELCOME TO PGN HORIZON")
                                     : QStringLiteral("STEP %1 OF %2 · %3").arg(page + 1).arg(first_run::pageCount).arg(titles[page].toUpper()));
        setAccessibleDescription(QStringLiteral("Step %1 of %2, %3").arg(page + 1).arg(first_run::pageCount).arg(titles[page]));
        dots_->setPage(page, reached_, titles[page]);
        back_->setVisible(page > 0);
        const auto roleLabel = app::horizonRoleLabel(lightMiner ? app::HorizonRole::LightMiner : app::HorizonRole::FullNode);
        next_->setText(page == 0 ? QStringLiteral("Continue as %1").arg(roleLabel)
                                 : page + 1 == first_run::pageCount ? QStringLiteral("Start Horizon") : QStringLiteral("Continue"));
        next_->setAccessibleName(next_->text());

        // Page 1: the corpus is an option of the Full Node only.
        corpus_->setEnabled(!lightMiner);
        corpusOption_->setEnabled(!lightMiner);
        const bool corpusWanted = !lightMiner && corpus_->isChecked();

        // Page 2
        const auto& found = context_.findings;
        dataTitle_->setText(lightMiner ? QStringLiteral("Nothing to prepare") : QStringLiteral("Anything to bring along?"));
        dataSub_->setText(lightMiner ? QStringLiteral("A Light Miner needs no chain. Horizon creates and protects your wallet on this computer.")
                                     : QStringLiteral("Horizon looked in the usual places. Nothing is moved or changed until you start."));
        const auto pill = [](QLabel* label, const QString& text) {
            label->setText(text);
            label->setVisible(!text.isEmpty());
        };
        walletPick_->setVisible(!lightMiner && (found.walletFolder.isEmpty() || !coreFolder_.isEmpty()));
        if (lightMiner) {
            walletTitle_->setText(QStringLiteral("Wallet · created automatically"));
            walletText_->setText(QStringLiteral("Its keys stay on this computer, protected by your user account."));
            pill(walletPill_, QStringLiteral("AUTOMATIC"));
            chainTitle_->setText(QStringLiteral("Work comes from the network"));
            chainText_->setText(QStringLiteral("A full node hands you the work. No chain to download."));
            pill(chainPill_, QStringLiteral("NO DOWNLOAD"));
            coreError_->hide();
        } else if (!coreFolder_.isEmpty()) {
            walletTitle_->setText(QStringLiteral("Wallet · from your PGN Core folder"));
            walletText_->setText(QDir::toNativeSeparators(coreFolder_));
            pill(walletPill_, QStringLiteral("YOURS"));
            walletPick_->setText(QStringLiteral("Undo"));
            walletPick_->setAccessibleName(QStringLiteral("Do not use this PGN Core folder"));
            chainTitle_->setText(QStringLiteral("Blockchain · from the same folder"));
            chainText_->setText(QStringLiteral("Only the missing blocks are downloaded."));
            pill(chainPill_, QStringLiteral("YOURS"));
        } else {
            const bool wallet = !found.walletFolder.isEmpty(), chain = !found.chainFolder.isEmpty();
            walletTitle_->setText(wallet ? QStringLiteral("Wallet · found, it will be reused") : QStringLiteral("Wallet · a new one will be created"));
            walletText_->setText(wallet ? found.walletFolder : QStringLiteral("No PGN wallet was found on this computer."));
            pill(walletPill_, wallet ? QStringLiteral("FOUND") : QStringLiteral("NEW"));
            walletPick_->setText(QStringLiteral("I have one…"));
            walletPick_->setAccessibleName(QStringLiteral("I have a wallet: choose my existing PGN Core folder"));
            chainTitle_->setText(chain ? QStringLiteral("Blockchain · found, sync resumes") : QStringLiteral("Blockchain · will sync from the network"));
            chainText_->setText(chain ? QStringLiteral("Only the missing blocks are downloaded.")
                                      : QStringLiteral("No chain data found. The first sync starts when you finish."));
            pill(chainPill_, chain ? QStringLiteral("FOUND") : QString{});
        }
        corpusRow_->setVisible(corpusWanted);
        corpusText_->setText(QDir::toNativeSeparators(corpusFolder_));
        if (!corpusWanted) corpusError_->hide();
        dataNote_->setText(lightMiner ? QStringLiteral("Already use Horizon on another computer? You can link this one later from PROFILE.")
                                      : QStringLiteral("Your wallet always stays in its own folder, apart from the chain: a chain reset can never reach it."));

        // Page 3
        const auto typed = name_->text();
        const auto name = validName();
        const bool empty = typed.trimmed().isEmpty();
        const bool anonymous = !empty && name.isEmpty() && canonicalPublicName(typed).has_value();  // typed exactly "PGN"
        const bool invalid = !empty && name.isEmpty() && !anonymous;
        nameState_->setProperty("frRole", invalid ? "warn" : name.isEmpty() ? "hint" : "good");
        nameState_->setText(invalid ? QStringLiteral("Not valid: use letters, digits, spaces and . _ ' - only, with at least one letter or digit. "
                                                     "This name will not be saved.")
                            : anonymous ? QStringLiteral("\"PGN\" is the anonymous name: nothing to save or publish.")
                            : name.isEmpty() ? QStringLiteral("Up to 48 characters: letters, digits, spaces and . _ ' -")
                                             : QStringLiteral("✓ Looks good."));
        first_run::restyle(nameState_);
        publish_->setEnabled(!name.isEmpty());
        // Ticked by itself unless the user's last choice was to untick it: a typo that emptied the name never
        // turns a box the user ticked into a refusal (auditor note on c38437c).
        if (!name.isEmpty() && publishChoice_.value_or(true) && !publish_->isChecked()) {
            const QSignalBlocker quiet(publish_);
            publish_->setChecked(true);
        }
        if (name.isEmpty() && publish_->isChecked()) {
            const QSignalBlocker quiet(publish_);
            publish_->setChecked(false);
        }
        publishText_->setText(name.isEmpty()
                ? QStringLiteral("Type a name first. Publishing is your choice, and it is permanent.")
                : publish_->isChecked()
                    ? QStringLiteral("Agreed: Horizon will sign and send \"%1\" by itself when the network is ready, after checking that no "
                                     "other miner shows this name. A published name stays on the network for good.").arg(name)
                    : QStringLiteral("Permanent: a published name stays on the network for good. Leave the box empty to keep \"%1\" "
                                     "on this computer only; you can publish it later from PROFILE.").arg(name));
        publish_->setAccessibleDescription(publishText_->text());
        preview_->setName(name);

        // Page 4
        autoMineText_->setText(!autoMine_->isChecked() ? QStringLiteral("Mining waits for you: start it from the device card when you want.")
                               : lightMiner ? QStringLiteral("Mining begins a few seconds after you press Start.")
                                            : QStringLiteral("Mining begins by itself when the first sync is done."));
        autoMine_->setAccessibleDescription(autoMineText_->text());
        recapMode_->setText(roleLabel + (corpusWanted ? QStringLiteral("\n+ extra corpus wish") : QString{}));
        recapWallet_->setText(lightMiner ? QStringLiteral("New, automatic")
                              : !coreFolder_.isEmpty() ? QStringLiteral("From your folder")
                              : !found.walletFolder.isEmpty() ? QStringLiteral("Existing, reused") : QStringLiteral("New, automatic"));
        recapChain_->setText(lightMiner ? QStringLiteral("Not needed")
                             : !coreFolder_.isEmpty() || !found.chainFolder.isEmpty() ? QStringLiteral("Existing, sync resumes")
                                                                                      : QStringLiteral("Sync from network"));
        recapName_->setText(name.isEmpty() ? QStringLiteral("Anonymous (PGN)")
                            : name + (publish_->isChecked() ? QStringLiteral("\nPublished when ready") : QStringLiteral("\nKept on this computer")));
    }
};

// The window: a greyed, dimmed sketch of the application with the card in front.
// It stays up, on its last screen, until the real main window is shown.
class FirstRunWindow final : public QWidget {
public:
    explicit FirstRunWindow(FirstRunContext context, QWidget* parent = nullptr) : QWidget(parent)
    {
        setObjectName("pgn-first-run-overlay");
        setWindowTitle(QStringLiteral("PGN Horizon · Welcome"));
        setWindowIcon(QApplication::windowIcon());
        setMinimumSize(640, 480);
        setAutoFillBackground(false);
        if (parent) {  // over the window of an update just installed, which keeps working behind
            setWindowFlag(Qt::Window);
            setWindowModality(Qt::WindowModal);
        }
        card_ = new FirstRunCard(std::move(context), this);
        if (const auto* display = screen()) {
            const auto size = display->availableGeometry().size();
            resize(qMin(1380, qMax(800, size.width() - 32)), qMin(970, qMax(600, size.height() - 48)));
        } else resize(1380, 970);
        if (parent) setGeometry(parent->geometry());
        placeCard();
    }
    FirstRunCard* card() const { return card_; }

    static constexpr int cardWidth = 860, cardHeight = 610, cardMargin = 16;

protected:
    void resizeEvent(QResizeEvent*) override { placeCard(); }
    void closeEvent(QCloseEvent* event) override
    {
        // Closing never quits half-way: it asks, then starts Horizon with the defaults.
        // Once answered, the window stays until the main window replaces it.
        // Over a window that has just closed, it must never hold Horizon back.
        if (parentWidget() && !parentWidget()->isVisible()) { event->accept(); return; }
        event->ignore();
        card_->askToLeave();
    }
    void showEvent(QShowEvent*) override
    {
        if (auto* first = card_->findChild<QWidget*>("pgn-first-run-role-full")) first->setFocus();
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        // The application behind, as grey shapes: top bar, tabs, device strip, graph.
        p.fillRect(rect(), QColor("#0b0d0e"));
        p.fillRect(QRect(0, 0, width(), 43), QColor("#08090a"));
        p.fillRect(QRect(0, 43, width(), 1), QColor("#24292b"));
        p.setPen(Qt::NoPen);
        for (int i = 0; i < 5; ++i) {
            p.setBrush(QColor(i == 0 ? "#3a4144" : "#1a1e20"));
            p.drawRoundedRect(QRectF(14 + i * 166, 5, 158, 33), 7, 7);
        }
        p.setBrush(QColor("#1a1e20"));
        p.drawRoundedRect(QRectF(width() - 150, 7, 136, 30), 14, 14);
        const QRectF body(14, 58, width() - 28, height() - 72);
        const qreal strip = qMin<qreal>(190, body.height() * .28);
        for (int i = 0; i < 4; ++i) {
            const qreal w = (body.width() - 3 * 12) / 4;
            p.setBrush(QColor("#131718"));
            p.drawRoundedRect(QRectF(body.left() + i * (w + 12), body.top(), w, strip), 9, 9);
            p.setBrush(QColor("#22282a"));
            p.drawRoundedRect(QRectF(body.left() + i * (w + 12) + 14, body.top() + 14, w * .5, 12), 5, 5);
            p.drawRoundedRect(QRectF(body.left() + i * (w + 12) + 14, body.top() + 36, w * .32, 9), 4, 4);
        }
        const QRectF graph(body.left(), body.top() + strip + 12, body.width(), body.height() - strip - 12);
        p.setBrush(QColor("#101314"));
        p.drawRoundedRect(graph, 9, 9);
        p.setPen(QPen(QColor("#1d2224"), 1));
        for (int i = 1; i < 6; ++i) {
            const qreal y = graph.top() + graph.height() * i / 6.;
            p.drawLine(QPointF(graph.left() + 12, y), QPointF(graph.right() - 12, y));
        }
        p.setPen(QPen(QColor("#343c3f"), 2));
        QPainterPath curve;
        curve.moveTo(graph.left() + 12, graph.bottom() - graph.height() * .2);
        for (int i = 1; i <= 24; ++i) {
            const qreal t = i / 24.;
            curve.lineTo(graph.left() + 12 + (graph.width() - 24) * t,
                         graph.bottom() - graph.height() * (.2 + .5 * t + .07 * ((i * 7) % 5 - 2) / 2.));
        }
        p.drawPath(curve);

        // The veil, a little lighter behind the card so the eye goes there.
        p.fillRect(rect(), QColor(0, 4, 6, 150));
        QRadialGradient glow(QPointF(card_->geometry().center()), qMax(card_->width(), card_->height()) * .85);
        glow.setColorAt(0, QColor(30, 90, 96, 70));
        glow.setColorAt(1, QColor(0, 0, 0, 0));
        p.fillRect(rect(), glow);
        // The card's shadow.
        p.setPen(Qt::NoPen);
        for (int i = 8; i >= 1; --i) {
            p.setBrush(QColor(0, 0, 0, 14));
            p.drawRoundedRect(QRectF(card_->geometry()).adjusted(-i * 2, -i * 2 + 6, i * 2, i * 2 + 8), 20 + i * 2, 20 + i * 2);
        }
    }

private:
    FirstRunCard* card_{};
    void placeCard()
    {
        const QSize size(qMin(cardWidth, width() - 2 * cardMargin), qMin(cardHeight, height() - 2 * cardMargin));
        card_->setGeometry(QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter, size, rect()));
    }
};

}  // namespace pgn::ui
