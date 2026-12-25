#pragma once

#include "social/social_drafts.h"
#include "social/social_news.h"
#include "ui/social_face_cache.h"
#include "ui/social_presentation.h"
#ifdef Q_OS_WIN
#include "ui/audit3d/audit_native_surface.h"
#elif defined(PGN_LINUX_NUMBER_LENS)
#include "ui/audit3d/audit_linux_surface.h"
#endif
#if defined(Q_OS_WIN) || defined(PGN_LINUX_NUMBER_LENS)
#define PGN_NEWS_PAGE 1
#endif

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPointer>
#include <QResizeEvent>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>
#include <functional>
#include <utility>

namespace pgn::ui {

// News is one local page (assets/audit3d/news.html). It draws, checks and asks for confirmation; this host gives it the
// verified announcements and sends its signed requests. `packet` is what the page receives, `command` what it asks.
class SocialNewsWidget final : public QWidget {
    using Action = social::news::Action;
public:
    SocialNewsWidget(const social::DraftStore& store, const social::Services& services, QWidget* parent = nullptr)
        : QWidget(parent), store_(store), services_(services)
    {
        setObjectName("pgn-news");
        setAttribute(Qt::WA_StyledBackground);
        setStyleSheet(QStringLiteral("QWidget#pgn-news{background:#010a0f;}"));
        message_ = new QLabel(this);
        message_->setObjectName("pgn-news-message");
        message_->setAlignment(Qt::AlignCenter);
        message_->setWordWrap(true);
        message_->setStyleSheet(QStringLiteral("color:#9fbec4;font-size:15px;background:transparent;"));
        message_->hide();
#ifdef PGN_NEWS_PAGE
        surface_ = new audit3d::Surface(this);
        surface_->setObjectName("pgn-news-page");
        surface_->onReady = [this] { loaded_ = true; whole_ = true; present(); };
        surface_->onError = [this](const QString& error) {
            setProperty("pgn_news_error", error);
            if (loaded_) return;
            say(QStringLiteral("News cannot be shown on this computer.\nThe announcements still appear on Home."));
            surface_->hide();
        };
        surface_->onAtlas = [this](const QJsonObject& asked) { command(asked); };
#endif
        SocialFaces::shared().watch(this);
    }
    ~SocialNewsWidget() override
    {
#ifdef PGN_NEWS_PAGE
        surface_->onReady = {};
        surface_->onError = {};
        surface_->onAtlas = {};
#endif
    }

    std::function<void()> accessChanged;
    std::function<void(int)> openSection; // Alt+1, Alt+2, Alt+3 typed in the page
    std::function<void(QJsonObject)> onPacket;

    bool canSee() const { return view_.rank > 0; }
    QSize minimumSizeHint() const override { return {0, 0}; }

    void focusEditor()
    {
        focus_ = true;
#ifdef PGN_NEWS_PAGE
        surface_->setFocus();
#endif
        present();
    }

    void setIdentity(social::Identity identity)
    {
        if (identity == identity_) return;
        identity_ = std::move(identity);
        view_ = {};
        kept_ = {};
        draftId_.clear();
        readOnly_ = false;
        if (QFile file(path()); identity_.valid() && file.exists()) {
            const auto saved = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
            if (saved.value("v").toInt() == 1) {
                kept_ = saved.value("form").toObject();
                draftId_ = saved.value("id").toString();
                if (!social::news::idValid(draftId_)) draftId_.clear();
            } else {
                readOnly_ = true; // A file this version cannot read is left as it is.
            }
        }
        whole_ = true;
        refreshFromService();
        if (accessChanged) accessChanged();
    }

    void refreshFromService()
    {
        auto next = services_.readNews ? services_.readNews(identity_) : social::news::View{};
        const bool access = next.rank != view_.rank;
        const bool same = !access && next.writable == view_.writable && next.reason == view_.reason && next.rows == view_.rows;
        view_ = std::move(next);
        if (!same || whole_) {
            changed_ = true;
            present();
        }
        if (access && accessChanged) accessChanged();
    }

    // What the page asks. Everything it sends is checked again here and by the service.
    void command(const QJsonObject& asked)
    {
        const auto action = asked.value("action").toString();
        if (action == "draft") {
            kept_ = asked.value("form").toObject();
            save();
        } else if (action == "open") {
            const social::news::Link link{asked.value("kind").toString().toLower(), asked.value("value").toString()};
            if (link.valid() && !link.kind.isEmpty() && services_.openNewsLink) services_.openNewsLink(link);
        } else if (action == "section") {
            if (openSection) openSection(asked.value("value").toInt());
        } else if (action == "refresh") {
            readAgain(asked.value("token"));
        } else if (action == "write") {
            write(asked);
        }
    }

protected:
    void showEvent(QShowEvent* event) override
    {
        QWidget::showEvent(event);
        start();
        present();
    }
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
#ifdef PGN_NEWS_PAGE
        surface_->setGeometry(rect());
#endif
        message_->setGeometry(rect().adjusted(40, 0, -40, 0));
    }
    void paintEvent(QPaintEvent* event) override
    {
        QWidget::paintEvent(event);
    }

private:
    QString path() const { return store_.path(identity_) + QStringLiteral(".news"); }
    void say(const QString& text)
    {
        message_->setText(text);
        message_->setVisible(!text.isEmpty());
    }

    void start()
    {
        if (std::exchange(started_, true)) return;
#ifdef PGN_NEWS_PAGE
        const QDir root(QCoreApplication::applicationDirPath());
        surface_->start(root.filePath("assets/audit-animation.rcc"),
            QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath("audit3d-v1"),
            root.filePath("WebView2Loader.dll"), QStringLiteral("news.html"));
#else
        say(QStringLiteral("News needs the web component of this system."));
#endif
    }

    QString name(const QString& author, const QString& known) const { return SocialDisplayName(author, known); }

    QJsonObject face(const QString& author)
    {
        QJsonObject out{{"id", author}, {"color", SocialAvatarColor(author).name()}};
        const auto picture = SocialFaces::shared().round(author, 22, 2);
        if (!picture.isNull()) {
            QByteArray png;
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            picture.toImage().save(&buffer, "PNG");
            out.insert("image", QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64()));
        }
        return out;
    }

    void send(const QJsonObject& packet)
    {
        if (onPacket) onPacket(packet);
#ifdef PGN_NEWS_PAGE
        if (loaded_) surface_->present(packet);
#endif
    }

    // One packet holds what changed since the last one; the first, or the one of another identity, holds everything.
    void present()
    {
        if (!loaded_ && !onPacket) return;
        QJsonObject packet;
        if (whole_) {
            packet.insert("identity", identity_.subject);
            packet.insert("form", kept_);
        }
        if (whole_ || changed_) {
            QJsonArray rows;
            QStringList people{identity_.subject};
            for (const auto& row : view_.rows) {
                if (!people.contains(row.author)) people.append(row.author);
                rows.append(QJsonObject{{"id", row.id}, {"by", row.author}, {"author", name(row.author, row.name)}, {"proof", row.proof},
                    {"text", row.content.text}, {"kind", row.content.link.kind}, {"value", row.content.link.value},
                    {"start", row.content.start}, {"end", row.content.end}, {"rank", row.rank},
                    {"needs", qMax(row.rank, row.removalRank)}, {"rev", row.revision}, {"removed", row.removed}, {"modified", row.modified}});
            }
            packet.insert("view", QJsonObject{{"rank", view_.rank}, {"writable", view_.writable}, {"reason", view_.reason},
                {"name", name(identity_.subject, {})}, {"rows", rows}});
            QJsonArray faces;
            for (const auto& person : std::as_const(people)) faces.append(face(person));
            packet.insert("faces", faces);
        }
        if (focus_ && isVisible()) packet.insert("focus", true);
        whole_ = changed_ = focus_ = false;
        if (!packet.isEmpty()) send(packet);
    }

    void readAgain(const QJsonValue& token)
    {
        QElapsedTimer clock;
        clock.start();
        const QPointer<SocialNewsWidget> weak(this);
        const auto done = [weak, who = identity_, clock, token](const QString& failure) {
            if (!weak || weak->identity_ != who) return;
            weak->changed_ = true;
            weak->refreshFromService();
            weak->send({{"refreshed", QJsonObject{{"token", token}, {"ms", double(clock.nsecsElapsed()) / 1e6}, {"error", failure}}}});
        };
        if (services_.refreshNews) services_.refreshNews(identity_, done);
        else done({});
    }

    void write(const QJsonObject& asked)
    {
        const auto kind = asked.value("write").toString();
        const auto text = asked.value("content").toObject();
        const auto linkKind = text.value("kind").toString();
        social::news::Request request;
        request.id = asked.value("id").toString();
        request.previous = asked.value("proof").toString();
        request.content = {text.value("title").toString(),
            {linkKind == "None" ? QString{} : linkKind.toLower(), text.value("value").toString()},
            text.value("start").toInteger(), text.value("end").toInteger()};
        const bool publish = kind == "publish";
        if (publish) {
            // The same reference until the network has answered: trying again never publishes twice.
            if (draftId_.isEmpty()) {
                draftId_ = QString::fromLatin1(QCryptographicHash::hash(QUuid::createUuid().toRfc4122(), QCryptographicHash::Sha256).toHex());
                save();
            }
            request.action = Action::Publish;
            request.id = draftId_;
            request.previous.clear();
        } else if (kind == "edit") {
            request.action = Action::Edit;
        } else if (kind == "extend") {
            request.action = Action::Extend;
        } else if (kind == "remove") {
            request.action = Action::Remove;
        } else {
            return;
        }
        const QPointer<SocialNewsWidget> weak(this);
        const auto done = [weak, who = identity_, publish, id = request.id](const QString& failure) {
            if (!weak || weak->identity_ != who) return;
            if (publish && failure.isEmpty()) {
                weak->draftId_.clear();
                weak->save();
            }
            weak->changed_ = true;
            weak->refreshFromService();
            weak->present();
            weak->send({{"written", QJsonObject{{"id", id}, {"error", failure}}}});
        };
        if (services_.writeNews) services_.writeNews(identity_, std::move(request), done);
        else done(QStringLiteral("Waiting for the verified Social connection. Your draft is kept here."));
    }

    void save()
    {
        if (!identity_.valid() || readOnly_) return;
        const auto target = path();
        const auto bytes = QJsonDocument(QJsonObject{{"v", 1}, {"id", draftId_}, {"form", kept_}}).toJson(QJsonDocument::Compact);
        QSaveFile file(target);
        if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !file.open(QIODevice::WriteOnly)
            || file.write(bytes) != bytes.size() || !file.commit())
            setProperty("pgn_news_error", QStringLiteral("The News draft could not be saved."));
    }

    const social::DraftStore& store_;
    const social::Services& services_;
#ifdef PGN_NEWS_PAGE
    audit3d::Surface* surface_{};
#endif
    QLabel* message_{};
    social::Identity identity_;
    social::news::View view_;
    QJsonObject kept_;   // the form and the drafts of the page, as it sent them
    QString draftId_;
    bool started_{}, loaded_{}, whole_{true}, changed_{}, focus_{}, readOnly_{};
};

} // namespace pgn::ui
