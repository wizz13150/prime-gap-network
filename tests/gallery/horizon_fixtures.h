#pragma once

#include "ui/horizon_tray.h"
#include "ui/render/horizon_notification_dot.h"
#include "ui/render/horizon_primary_navigation.h"
#include "ui/render/primary_tab_light.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QPushButton>

namespace gallery {

class PrimaryTabsFixture {
public:
    explicit PrimaryTabsFixture(QFrame* bar)
    {
        bar->setObjectName("horizonCoinNavigation");
        bar->setStyleSheet(HorizonPrimaryNavigationStyle());
        row = new QHBoxLayout(bar);
        row->setContentsMargins(14, 5, 14, 5);
        row->setSpacing(8);
        wallet = addTab(QStringLiteral("WALLET\nPGN CORE CLIENT"));
        social = addTab(QStringLiteral("SOCIAL\nCOMMUNITY SPACE"));
        wallet->setObjectName("wallet");
        social->setObjectName("social");
        wallet->setIconSize({14, 14});
        dot = pgn::ui::attachNotificationBadge(social);
        walletLight = new pgn::ui::PrimaryTabLight(wallet);
        socialLight = new pgn::ui::PrimaryTabLight(social);
    }

    void online(bool on) const
    {
        wallet->setIcon(on ? green : red);
        wallet->setProperty("pgn_core_online", on);
    }

    void unread(int count) const { pgn::ui::showNotification(social, dot, count, "Chat", "messages"); }

    QHBoxLayout* row{};
    QPushButton *wallet{}, *social{};
    QLabel* dot{};
    pgn::ui::PrimaryTabLight *walletLight{}, *socialLight{};
    QIcon red = icon("#ff5d6c"), green = icon("#39dc8a");

private:
    QPushButton* addTab(const QString& text) const
    {
        auto* button = new QPushButton(text);
        button->setFixedSize(172, 33);
        button->setCheckable(true);
        row->addWidget(button);
        return button;
    }

    static QIcon icon(const char* color)
    {
        QPixmap pixels(14, 14);
        pixels.fill(Qt::transparent);
        QPainter painter(&pixels);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(color));
        painter.drawEllipse(QRectF(3, 3, 8, 8));
        painter.end();
        return QIcon(pixels);
    }
};

inline pgn::ui::TrayCardState traySample(int height, int peers, qint64 ticket, double first)
{
    return pgn::ui::trayCardState({
        {"mining_control", QJsonObject{{"desired_on", true}}}, {"ticket", QJsonObject{{"phase", "Searching"}}},
        {"network", QJsonObject{{"height", height}, {"peers", peers}}},
        {"workers", QJsonArray{
            QJsonObject{{"name", "GPU 0 · RTX 3090"}, {"ticket_number", ticket}, {"progress", first}, {"rate", 3e5}, {"load", 96}},
            QJsonObject{{"name", "GPU 1 · RTX 3060"}, {"ticket_number", 2415}, {"progress", .31}, {"rate", 1.9e5}, {"load", 88}}
        }}
    });
}

}  // namespace gallery
