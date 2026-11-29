#pragma once

#include "app/horizon_startup_role.h"
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QToolButton>
#include <QToolTip>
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

class HorizonRoleSelector final : public QWidget {
public:
    HorizonRoleSelector(app::HorizonRoleSelection startup, std::function<bool(app::HorizonRole)> stageRole,
                        QLabel* notice, QWidget* parent, const QString& lightUnavailable = {})
        : QWidget(parent), active_(startup.role), preferred_(startup.role) {
        setObjectName("pgn-startup-role-control");
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        capacity_ = new QLabel(this);
        capacity_->setObjectName("pgn-startup-coordination-capacity");
        row->addWidget(capacity_, 0, Qt::AlignVCenter);
        setCoordinationCapacity({});
        auto* group = new QButtonGroup(this);
        light_ = addChoice(row, group, app::HorizonRole::LightMiner, "pgn-startup-role-light");
        full_ = addChoice(row, group, app::HorizonRole::FullNode, "pgn-startup-role-full");
        if (!lightUnavailable.isEmpty()) {
            light_->setEnabled(false);
            light_->setToolTip(lightUnavailable);
            light_->setAccessibleDescription(lightUnavailable);
        }
        addCapacityHint(row);
        showPreference();
        presentNotice(notice, startup.warning);

        const auto connectChoice = [&](QPushButton* button, app::HorizonRole role) {
            connect(button, &QPushButton::clicked, notice, [this, stageRole, notice, role] {
                if (!stageRole(role)) {
                    showPreference();
                    presentNotice(notice, QStringLiteral("Could not save the startup mode."));
                    return;
                }
                preferred_ = role;
                const auto message = preferred_ != active_
                    ? QStringLiteral("Restart Horizon to switch from %1 to %2.")
                        .arg(app::horizonRoleLabel(active_), app::horizonRoleLabel(preferred_))
                    : QString{};
                presentNotice(notice, message);
            });
        };
        connectChoice(light_, app::HorizonRole::LightMiner);
        connectChoice(full_, app::HorizonRole::FullNode);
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

    static QPushButton* addChoice(QHBoxLayout* row, QButtonGroup* group, app::HorizonRole role,
                                  const char* objectName) {
        auto* button = new QPushButton(app::horizonRoleLabel(role));
        button->setObjectName(QString::fromLatin1(objectName));
        button->setToolTip(QStringLiteral("Choose the mode for the next Horizon launch."));
        button->setCheckable(true);
        button->setFixedHeight(30);
        group->addButton(button);
        row->addWidget(button);
        return button;
    }

    void showPreference() const {
        (preferred_ == app::HorizonRole::LightMiner ? light_ : full_)->setChecked(true);
    }

    static void presentNotice(QLabel* notice, const QString& message) {
        notice->setText(message);
        notice->setVisible(!message.isEmpty());
    }

    const app::HorizonRole active_;
    app::HorizonRole preferred_;
    QPushButton* light_{};
    QPushButton* full_{};
    QLabel* capacity_{};
};
}
