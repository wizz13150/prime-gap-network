#pragma once

#include "ui/hosted_page.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QUrl>
#include <functional>

namespace pgn::ui {

// Links is one local page (assets/audit3d/links.html): the pages of PGN and of the projects around it. The page holds the
// addresses, signed with the application; this tab opens them in the browser of the computer, and nothing is read before.
class SocialLinksWidget final : public HostedPage {
public:
    explicit SocialLinksWidget(QWidget* parent = nullptr)
        : HostedPage(QStringLiteral("pgn-links"),
                     QStringLiteral("Links cannot be shown on this computer.\nThe community is on Discord: discord.gg/qZ2DerDMXQ"), parent)
    {
    }

    std::function<void(int)> openSection; // Alt+1 to Alt+4 typed in the page

    void command(const QJsonObject& asked) override
    {
        const auto action = asked.value("action").toString();
        if (action == "section") {
            if (openSection) openSection(asked.value("value").toInt());
            return;
        }
        const QUrl url(asked.value("value").toString(), QUrl::StrictMode);
        if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() || !url.userInfo().isEmpty()) return;
        if (action == "open") QDesktopServices::openUrl(url);
        else if (action == "copy") QGuiApplication::clipboard()->setText(url.toString());
    }
};

} // namespace pgn::ui
