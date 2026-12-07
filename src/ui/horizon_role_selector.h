#pragma once

#include "app/horizon_startup_role.h"
#include "ui/gateway_exchange_window.h"
#include <QCheckBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVariantAnimation>
#include <functional>

namespace pgn::ui {
// Shows how the full node answered: measured by this Horizon, never a capacity.
class HorizonGatewayLabel final : public QLabel {
public:
    using QLabel::QLabel;
    QSize minimumSizeHint() const override { return {0, QLabel::minimumSizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setPen(palette().color(foregroundRole()));
        p.drawText(contentsRect(), Qt::AlignVCenter | Qt::AlignLeft,
                   fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
    }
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
        connect(this, &QAbstractButton::pressed, this, [this]{ pulse_.start(); });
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
                        QLabel* notice, QWidget* parent, const QString& lightUnavailable = {})
        : QWidget(parent), active_(startup.role) {
        setObjectName("pgn-startup-role-control");
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        exchanges_ = new HorizonGatewayLabel(this);
        exchanges_->setObjectName("pgn-startup-gateway-exchanges");
        row->addWidget(exchanges_, 0, Qt::AlignVCenter);
        clock_.start();
        // Exchanges older than 10 minutes leave the label even when no new one arrives.
        auto* refresh = new QTimer(this);
        refresh->setInterval(15000);
        refresh->setTimerType(Qt::CoarseTimer);
        connect(refresh, &QTimer::timeout, this, [this] { presentExchanges(); });
        refresh->start();
        presentExchanges();
        auto* mode = new HorizonRoleSwitch(active_, this);
        const auto target = active_ == app::HorizonRole::FullNode ? app::HorizonRole::LightMiner : app::HorizonRole::FullNode;
        const bool available = target != app::HorizonRole::LightMiner || lightUnavailable.isEmpty();
        const auto hint = available ? QStringLiteral("Switch to %1 with a restart.").arg(app::horizonRoleLabel(target))
                                    : lightUnavailable;
        mode->setEnabled(available);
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

private:
    void presentExchanges() {
        const auto text = gatewayExchangeText(window_.nodes(clock_.elapsed()), window_.measured());
        exchanges_->setStyleSheet(QStringLiteral("QLabel{color:%1;font-size:11px;}")
                                      .arg(text.refusals ? QStringLiteral("#e8bf72") : QStringLiteral("#81aeb7")));
        exchanges_->setText(text.label);
        exchanges_->setAccessibleName(text.label);
        exchanges_->setToolTip(text.tooltip);
    }

    void addExchangeHint(QHBoxLayout* row) {
        const auto summary = QStringLiteral("How quickly the full node answers this miner.");
        const auto detail = QStringLiteral(
            "Horizon times each exchange with a full node and keeps the last 10 minutes. "
            "A slow answer can come from the internet connection or from a busy full node; "
            "this measure cannot tell which.");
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
    QLabel* exchanges_{};
    GatewayExchangeWindow window_;
    QElapsedTimer clock_;
};
}
