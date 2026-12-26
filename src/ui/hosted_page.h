#pragma once

#include "ui/local_page.h"

#include <QLabel>
#include <QResizeEvent>
#include <QVariant>

namespace pgn::ui {

// A tab drawn by one local page: it gives the page its room, starts it when it is first shown, and says in plain words
// when it cannot be drawn. What the page shows and what its commands do belong to the tab.
class HostedPage : public QWidget {
public:
    HostedPage(const QString& name, QString sorry, QWidget* parent) : QWidget(parent), sorry_(std::move(sorry))
    {
        setObjectName(name);
        setAttribute(Qt::WA_StyledBackground);
        setStyleSheet(QStringLiteral("QWidget#%1{background:#010a0f;}").arg(name));
        message_ = new QLabel(this);
        message_->setObjectName(name + QStringLiteral("-message"));
        message_->setAlignment(Qt::AlignCenter);
        message_->setWordWrap(true);
        message_->setStyleSheet(QStringLiteral("color:#9fbec4;font-size:15px;background:transparent;"));
        message_->hide();
    }
    ~HostedPage() override
    {
        if (page_) page_->onReady = {}, page_->onError = {}, page_->onCommand = {};
    }

    // The tab takes the page in charge.
    void setPage(LocalPage* page)
    {
        page_ = page;
        page_->setParent(this);
        page_->setObjectName(objectName() + QStringLiteral("-page"));
        page_->setGeometry(rect());
        page_->onReady = [this] { loaded_ = true; ready(); };
        page_->onError = [this](const QString& error) {
            setProperty("pgn_page_error", error);
            if (loaded_) return;
            message_->setText(sorry_);
            message_->show();
            page_->hide();
        };
        page_->onCommand = [this](const QJsonObject& asked) { command(asked); };
        page_->show();
    }

    QSize minimumSizeHint() const override { return {0, 0}; }

    // What the page asks. Everything it sends is checked again by the tab.
    virtual void command(const QJsonObject& asked) = 0;

protected:
    virtual void ready() {}
    void showEvent(QShowEvent* event) override
    {
        QWidget::showEvent(event);
        if (page_) page_->start();
    }
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        if (page_) page_->setGeometry(rect());
        message_->setGeometry(rect().adjusted(40, 0, -40, 0));
    }
    void send(const QJsonObject& packet)
    {
        if (loaded_) page_->present(packet);
    }

    LocalPage* page_{};
    bool loaded_{};

private:
    QString sorry_;
    QLabel* message_{};
};

} // namespace pgn::ui
