#pragma once

#include "app/horizon_startup_role.h"
#include <QCheckBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QStringList>
#include <QToolButton>
#include <QToolTip>
#include <QVariantAnimation>
#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <utility>

namespace pgn::ui {
struct CoordinationRate {
    double operationsPerSecond;
    double capacityPerSecond;
};

struct CoordinationCapacity {
    std::optional<CoordinationRate> service;
    std::optional<CoordinationRate> validation;
    std::optional<CoordinationRate> settlement;
};

class HorizonCapacityLabel final : public QLabel {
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
        capacity_ = new HorizonCapacityLabel(this);
        capacity_->setObjectName("pgn-startup-coordination-capacity");
        row->addWidget(capacity_, 0, Qt::AlignVCenter);
        setCoordinationCapacity({});
        auto* mode = new HorizonRoleSwitch(active_, this);
        const auto target = active_ == app::HorizonRole::FullNode ? app::HorizonRole::LightMiner : app::HorizonRole::FullNode;
        const bool available = target != app::HorizonRole::LightMiner || lightUnavailable.isEmpty();
        const auto hint = available ? QStringLiteral("Switch to %1 with a restart.").arg(app::horizonRoleLabel(target))
                                    : lightUnavailable;
        mode->setEnabled(available);
        mode->setToolTip(hint);
        mode->setAccessibleDescription(hint);
        addCapacityHint(row);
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

    void setCoordinationCapacity(const CoordinationCapacity& capacity) {
        const std::array entries{
            std::pair{QStringLiteral("Work service"), capacity.service},
            std::pair{QStringLiteral("Common validation"), capacity.validation},
            std::pair{QStringLiteral("Settlement"), capacity.settlement},
        };
        const std::pair<QString, std::optional<CoordinationRate>>* limiting = nullptr;
        double pressure = 0;
        QStringList details;
        int known = 0;
        for (const auto& entry : entries) {
            const auto& [label, sample] = entry;
            if (!sample || !std::isfinite(sample->operationsPerSecond) ||
                !std::isfinite(sample->capacityPerSecond) || sample->operationsPerSecond < 0 ||
                sample->capacityPerSecond <= 0) {
                details.append(QStringLiteral("%1 · Not measured").arg(label));
                continue;
            }
            const auto load = sample->operationsPerSecond / sample->capacityPerSecond;
            if (!std::isfinite(load * 100)) {
                details.append(QStringLiteral("%1 · Not measured").arg(label));
                continue;
            }
            ++known;
            details.append(QStringLiteral("%1 · %2 / %3 ops/s").arg(label)
                .arg(sample->operationsPerSecond, 0, 'f', 1).arg(sample->capacityPerSecond, 0, 'f', 1));
            if (!limiting || load > pressure) {
                pressure = load;
                limiting = &entry;
            }
        }

        QString text = QStringLiteral("Coordination · Not measured");
        const char* color = "#81aeb7";
        if (limiting) {
            const auto& rate = *limiting->second;
            const auto label = known == static_cast<int>(entries.size()) ? QStringLiteral("Coordination")
                : QStringLiteral("Coordination estimate");
            text = QStringLiteral("%1 · %2% · %3 / %4 ops/s").arg(label)
                .arg(100 * pressure, 0, 'f', 0).arg(rate.operationsPerSecond, 0, 'f', 1)
                .arg(rate.capacityPerSecond, 0, 'f', 1);
            color = pressure > 1.0 ? "#ff9d77" : pressure >= 0.80 ? "#e8bf72" : "#8bd7ce";
            if (pressure > 1.0 && limiting == &entries.front()) {
                details.append(QStringLiteral("Work service is overloaded. Serving light miners from another full node can help."));
            }
        }
        capacity_->setStyleSheet(QStringLiteral("QLabel{color:%1;font-size:11px;}").arg(QString::fromLatin1(color)));
        capacity_->setText(text);
        capacity_->setAccessibleName(text);
        capacity_->setToolTip(details.join(u'\n'));
    }

private:
    void addCapacityHint(QHBoxLayout* row) {
        const auto summary = QStringLiteral("Work arriving slowly? The network may need more full nodes.");
        const auto detail = QStringLiteral("Running Full Node and serving light miners can help when public nodes are busy.");
        auto* hint = new QToolButton(this);
        hint->setObjectName("pgn-startup-role-capacity-hint");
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
    QLabel* capacity_{};
};
}
