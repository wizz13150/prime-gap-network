#pragma once

#include "app/horizon_startup_role.h"
#include "ui/motion_paint.h"
#include "ui/gateway_exchange_window.h"
#include "ui/network_index_view.h"
#include <QCheckBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVariantAnimation>
#include <functional>

namespace pgn::ui {
// The word for the whole network (Beta 136, Alex 18 Dec 2026: it replaces the full node's own waits here, for every
// miner, Light Miners included). A click opens the four cards; the waits this Horizon measured stay in the tooltip.
class HorizonGatewayLabel final : public QLabel {
public:
    using QLabel::QLabel;
    // As wide as the widest word, in its own font: never cut, and it does not move when the word changes.
    QSize minimumSizeHint() const override {
        int width = 0;
        for (const auto* state : {"fluid", "busy", "saturated", "unknown"})
            width = qMax(width, fontMetrics().horizontalAdvance(
                                    QStringLiteral("Network · %1").arg(networkIndexStateName(QString::fromLatin1(state)))));
        const auto margins = contentsMargins();
        return {width + margins.left() + margins.right() + 2, qMax(30, QLabel::minimumSizeHint().height())};
    }
    QSize sizeHint() const override { return minimumSizeHint(); }
    std::function<void()> onClick;
    // Three small bars instead of a dot (Alex, 24 Dec 2026, model 11A): the load is read without reading the word.
    // They move when a reading changes the level; the first level this Horizon learns is simply there.
    void setState(const QString& state, const QString& label) {
        const int level = state == "fluid" ? 1 : state == "busy" ? 2 : state == "saturated" ? 3 : 0;
        const auto was = text();
        setText(label);
        if (level == level_) return;
        const bool first = !known_;
        known_ |= level > 0;
        from_ = std::exchange(level_, level);
        before_ = was;
        colorBefore_ = drawn_;
        if (first) return;
        move_.play(500, QEasingCurve::Linear);
    }
    motion::Motion& motion() { return move_; }

protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint()) && onClick) onClick();
        QLabel::mouseReleaseEvent(event);
    }
    void keyPressEvent(QKeyEvent* event) override {
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) && onClick) {
            onClick();
            event->accept();
            return;
        }
        QLabel::keyPressEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto color = palette().color(foregroundRole());
        p.setPen(QPen(QColor(hasFocus() ? "#90edda" : "#27525b"), hasFocus() ? 1.5 : 1));
        p.setBrush(QColor(underMouse() ? "#12373d" : "#0c2027"));
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 8, 8);
        const auto at = move_.at();
        drawn_ = move_.moving() ? motion::between(colorBefore_, color, at) : color;
        const auto rise = motion::eased(motion::standard(), at);
        p.setPen(Qt::NoPen);
        for (int i = 0; i < 3; ++i) {
            const double tall = 5 + 3.5 * i, x = 7.5 + 4.5 * i, foot = height() / 2. + 6;
            const double full = motion::between(from_ > i, level_ > i, move_.moving() ? rise : 1.);
            p.setBrush(QColor("#21454e"));
            p.drawRoundedRect(QRectF(x, foot - tall, 3, tall), 1, 1);
            p.setBrush(drawn_);
            if (full > 0) p.drawRoundedRect(QRectF(x, foot - tall * full, 3, tall * full), 1, 1);
        }
        p.setPen(drawn_);
        const auto place = contentsRect();
        const auto whole = fontMetrics().elidedText(text(), Qt::ElideRight, place.width());
        const auto fixed = QStringLiteral("Network · ");
        if (!move_.moving() || whole != text() || !text().startsWith(fixed) || !before_.startsWith(fixed)) {
            p.drawText(place, Qt::AlignVCenter | Qt::AlignLeft, whole);
            return;
        }
        p.drawText(place, Qt::AlignVCenter | Qt::AlignLeft, fixed);
        motion::swapText(p, QRectF(place).adjusted(QFontMetricsF(font()).horizontalAdvance(fixed), 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft,
                         before_.mid(fixed.size()), text().mid(fixed.size()), motion::part(at, 0, .8), colorBefore_, color);
    }

private:
    int level_{}, from_{};
    bool known_{};
    QString before_;
    QColor drawn_, colorBefore_;
    motion::Motion move_{this};
};

class HorizonRoleSwitch final : public QCheckBox {
public:
    HorizonRoleSwitch(app::HorizonRole active, QWidget* parent)
        : QCheckBox(app::horizonRoleLabel(active), parent) {
        setObjectName("pgn-startup-role-switch");
        setChecked(active == app::HorizonRole::FullNode);
        setFixedHeight(30);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setAccessibleName(QStringLiteral("Startup mode, %1").arg(text()));
        pulse_.setDuration(180);
        pulse_.setStartValue(0.0);
        pulse_.setKeyValueAt(.3, 1.0);
        pulse_.setEndValue(0.0);
        connect(&pulse_, &QVariantAnimation::valueChanged, this, [this]{ update(); });
        connect(this, &QAbstractButton::pressed, this, [this]{ if (!calmMotion()) pulse_.start(); });
    }

    QSize sizeHint() const override {
        return {fontMetrics().horizontalAdvance(text()) + 64, 30};
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    // The restart confirmation and next process own any change to the checked state.
    void nextCheckState() override {}
    bool hitButton(const QPoint& pos) const override { return rect().contains(pos); }
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            if (!event->isAutoRepeat()) click();
            event->accept();
            return;
        }
        QCheckBox::keyPressEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto bounds = QRectF(rect()).adjusted(1, 1, -1, -1);
        p.setBrush(QColor(underMouse() && isEnabled() ? "#122b33" : "#0c2027"));
        p.setPen(QPen(QColor(hasFocus() ? "#90edda" : "#3e6973"), hasFocus() ? 1.5 : 1));
        p.drawRoundedRect(bounds, 14, 14);

        const auto track = QRectF(10, (height() - 16) / 2., 32, 16);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(isChecked() ? "#2c7269" : "#375c6d"));
        p.drawRoundedRect(track, 8, 8);
        const auto pulse = pulse_.currentValue().toReal();
        const auto thumb = isChecked() ? track.right() - 8 - 1.5 * pulse : track.left() + 8 + 1.5 * pulse;
        p.setBrush(QColor(isEnabled() ? (isChecked() ? "#9ef5dc" : "#c3dce6") : "#87a0a9"));
        p.drawEllipse(QPointF(thumb, track.center().y()), 5 + pulse, 5 + pulse);
        p.setPen(QColor(isEnabled() ? "#d2eee9" : "#91aeb4"));
        p.drawText(rect().adjusted(49, 0, -12, 0), Qt::AlignVCenter | Qt::AlignLeft, text());
    }

private:
    QVariantAnimation pulse_;
};

class HorizonRoleSelector final : public QWidget {
public:
    HorizonRoleSelector(app::HorizonRoleSelection startup, std::function<bool(app::HorizonRole)> restartInRole,
                        QLabel* notice, QWidget* parent)
        : QWidget(parent), active_(startup.role) {
        setObjectName("pgn-startup-role-control");
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        exchanges_ = new HorizonGatewayLabel(this);
        exchanges_->setObjectName("pgn-startup-gateway-exchanges");
        exchanges_->setContentsMargins(26, 0, 6, 0);  // the bars end at 19.5: 6 px of air before the word, same width
        exchanges_->setAttribute(Qt::WA_Hover);
        exchanges_->setCursor(Qt::PointingHandCursor);
        exchanges_->setFocusPolicy(Qt::StrongFocus);
        exchanges_->onClick = [this] { openNetworkIndex(); };
        row->addWidget(exchanges_, 0, Qt::AlignVCenter);
        clock_.start();
        // Exchanges older than 10 minutes leave the label even when no new one arrives.
        auto* refresh = new QTimer(this);
        refresh->setInterval(15000);
        refresh->setTimerType(Qt::CoarseTimer);
        connect(refresh, &QTimer::timeout, this, [this] {
            presentExchanges();
            if (details_ && details_->isVisible())
                details_->present(index_, received_.isValid() ? received_.elapsed() : -1);
        });
        refresh->start();
        presentExchanges();
        auto* mode = new HorizonRoleSwitch(active_, this);
        const auto target = active_ == app::HorizonRole::FullNode ? app::HorizonRole::LightMiner : app::HorizonRole::FullNode;
        const auto hint = QStringLiteral("Switch to %1 with a restart.").arg(app::horizonRoleLabel(target));
        mode->setToolTip(hint);
        mode->setAccessibleDescription(hint);
        addExchangeHint(row);
        row->addWidget(mode);
        presentNotice(notice, startup.warning);

        connect(mode, &QAbstractButton::clicked, this, [this, restartInRole, notice, target] {
            if (confirmation_) return;
            auto* dialog = new QMessageBox(QMessageBox::Question, QStringLiteral("Restart Horizon?"),
                QStringLiteral("Restart Horizon to switch from %1 to %2?")
                    .arg(app::horizonRoleLabel(active_), app::horizonRoleLabel(target)),
                QMessageBox::Cancel, window());
            confirmation_ = dialog;
            dialog->setObjectName("pgn-startup-role-confirmation");
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            auto* restart = dialog->addButton(QStringLiteral("Restart"), QMessageBox::AcceptRole);
            restart->setObjectName("pgn-startup-role-restart");
            dialog->button(QMessageBox::Cancel)->setObjectName("pgn-startup-role-cancel");
            dialog->setDefaultButton(QMessageBox::Cancel);
            dialog->setEscapeButton(QMessageBox::Cancel);
            connect(dialog, &QDialog::finished, this, [this, dialog, restart, restartInRole, notice, target] {
                confirmation_.clear();
                if (dialog->clickedButton() == restart && restartInRole(target)) {
                    presentNotice(notice, QStringLiteral("Restarting Horizon…"));
                }
            });
            dialog->QDialog::open();
        });
    }

    // One exchange with a full node, measured where the miner or Horizon waited for it.
    void recordGatewayExchange(const GatewayExchange& exchange) {
        if (window_.record(exchange, clock_.elapsed())) presentExchanges();
    }

    // The full node's /v1/network-index ("index" of PGN_LIGHT_NETWORK_INDEX_V1), or {"unsupported": true} from an
    // older full node. An empty object leaves the last one in place.
    void setNetworkIndex(const QJsonObject& index) {
        asking_ = false;
        if (details_) details_->setUnanswered(index.isEmpty());
        if (index.isEmpty()) return;
        index_ = word_ = index;
        received_.start();
        wordReceived_.start();
        presentExchanges();
        if (details_) details_->present(index_, received_.elapsed());
    }
    // The Peers tab and the dashboard use the same dated snapshot.
    QString networkLightPlaces() {
        refreshIfDue();
        const auto shown = networkIndexShown(index_, received_.isValid() ? received_.elapsed() : -1);
        const auto capacity = shown.value("capacity").toObject();
        const auto used = capacity.value("light_used").toInteger(-1);
        const auto total = capacity.value("light_places").toInteger(-1);
        if (networkIndexPlaceholder(shown) || shown.value("reason") == "stale" ||
            shown.value("proof_source") == "unavailable" || shown.value("coverage").toObject().value("proven").toInt() < 2 ||
            used < 0 || total <= 0 || used > total)
            return QStringLiteral("Network · Light places unavailable");
        return QStringLiteral("Reporting nodes · Light places used %1 / %2").arg(used).arg(total);
    }

    // The word alone, from the status this Horizon reads every 20 seconds ({"state", "reason", "coverage"}).
    void setNetworkSummary(const QJsonObject& summary) {
        if (summary.isEmpty()) return;
        word_ = summary;
        wordReceived_.start();
        summaryReceived_.start();
        presentExchanges();
        // Cards left open follow too: asked again once a minute at most, never more often than the status comes.
        if (details_ && details_->isVisible()) refreshIfDue();
    }
    // True while the status brings the word (a full node that adds it there): no need to read the whole index for it.
    bool networkSummaryFresh() const { return summaryReceived_.isValid() && summaryReceived_.elapsed() < 90 * 1000; }
    void refreshNetworkWord() {
        if (!networkSummaryFresh()) refreshIfDue();
    }
    // Asked when the cards open, so they show a fresh index.
    std::function<void()> refreshNetworkIndex;
    // The public name of the miner whose script ends so, empty when unknown.
    std::function<QString(const QString&)> networkNodeName;
    // The folder of this computer's full node, empty for a Light Miner.
    QString lightMinerLimitDirectory;

private:
    void refreshIfDue() {
        if (refreshNetworkIndex && (!received_.isValid() || received_.elapsed() >= 60000) &&
            (!requested_.isValid() || requested_.elapsed() >= 60000)) {
            requested_.start();
            askNetworkIndex();
        }
    }
    void askNetworkIndex() {
        if (!refreshNetworkIndex) return;
        asking_ = true;
        refreshNetworkIndex();
    }

    void presentExchanges() {
        const auto shown = networkIndexShown(word_, wordReceived_.isValid() ? wordReceived_.elapsed() : 0);
        const auto word = networkIndexWord(shown);
        const auto measured = gatewayExchangeText(window_.nodes(clock_.elapsed()), window_.measured());
        exchanges_->setStyleSheet(QStringLiteral("QLabel{color:%1;font:600 12px 'Segoe UI';}").arg(word.color));
        exchanges_->setState(shown.value("state").toString(), word.label);
        exchanges_->setAccessibleName(word.label);
        exchanges_->setAccessibleDescription(word.tooltip);
        exchanges_->setToolTip(word.tooltip + QStringLiteral("\n\nThis computer: ") + measured.label + u'\n' + measured.tooltip);
    }

    void openNetworkIndex() {
        if (!details_) {
            details_ = new NetworkIndexDialog(window());
            details_->setAttribute(Qt::WA_DeleteOnClose);
            details_->setNodeName(networkNodeName);
            details_->onRefresh = [this] { askNetworkIndex(); };
            details_->reading = [this] { return asking_; };
            details_->setLightMinerLimit(lightMinerLimitDirectory);
        }
        details_->present(index_, received_.isValid() ? received_.elapsed() : -1);
        details_->show();
        details_->raise();
        details_->activateWindow();
        askNetworkIndex();
    }

    void addExchangeHint(QHBoxLayout* row) {
        const auto summary = QStringLiteral("How the whole network is doing: Fluid, Busy, Saturated or Unknown.");
        const auto detail = QStringLiteral(
            "Full nodes sign their usage and refusal counts once a minute. "
            "The index counts this node and others seen in the chain over 24 hours. With fewer than two, it shows Unknown. "
            "The waits in the tooltip are this computer's own: a slow answer can come from the internet connection "
            "or from a busy full node.");
        auto* hint = new QToolButton(this);
        hint->setObjectName("pgn-startup-gateway-exchanges-hint");
        hint->setText("?");
        hint->setFixedSize(24, 24);
        hint->setFocusPolicy(Qt::StrongFocus);
        hint->setAccessibleName(summary);
        hint->setAccessibleDescription(detail);
        hint->setStatusTip(summary);
        hint->setToolTip(summary + "\n" + detail);
        hint->setStyleSheet(
            "QToolButton{color:#81aeb7;background:transparent;border:1px solid transparent;border-radius:5px;}"
            "QToolButton:hover,QToolButton:focus{color:#c9eee7;background:#0e2228;border-color:#397781;}");
        connect(hint, &QToolButton::clicked, hint, [hint]{
            QToolTip::showText(hint->mapToGlobal(QPoint(0, hint->height())), hint->toolTip(), hint);
        });
        row->addWidget(hint, 0, Qt::AlignVCenter);
    }

    static void presentNotice(QLabel* notice, const QString& message) {
        notice->setText(message);
        notice->setVisible(!message.isEmpty());
    }

    const app::HorizonRole active_;
    QPointer<QMessageBox> confirmation_;
    HorizonGatewayLabel* exchanges_{};
    QPointer<NetworkIndexDialog> details_;
    bool asking_{};
    QJsonObject index_, word_;
    QElapsedTimer received_, wordReceived_, summaryReceived_, requested_;
    GatewayExchangeWindow window_;
    QElapsedTimer clock_;
};
}
