#pragma once
#include "app/horizon_portable_social.h"
#include "ui/public_profile_store.h"
#include "ui/social_presentation.h"
#include "ui/social_face_cache.h"
#include "ui/profile_picture_editor.h"
#include "ui/panel_style.h"
#include "ui/calm_motion.h"
#include <QFontDatabase>
#include <QPropertyAnimation>
#include <QStackedLayout>
#include <QKeyEvent>
#include <QPainter>
#include <QPushButton>
#include <QMenu>
#include <QActionEvent>
#include <QCoreApplication>
#include <QWidgetAction>
#include "ui/menu_content.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QTextBlock>
#include <QInputDialog>
#include <QMessageBox>
#include <QDialogButtonBox>
#include <QRegularExpressionValidator>
#include <QApplication>
#include <QFrame>
#include <QImage>
#include <QMouseEvent>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <array>
#include <vector>
#include <QClipboard>
#include <QJsonObject>
#include <functional>
namespace pgn::ui {
class HorizonProfileButton final : public QPushButton {
public:
    explicit HorizonProfileButton(QWidget* parent) : QPushButton(parent) {
        setObjectName("pgn-public-profile");
        setFixedHeight(30);
        setMaximumWidth(170);
        setStyleSheet("QPushButton#pgn-public-profile { min-width: 106px; padding: 0; border: 0; }");
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        SocialFaces::shared().watch(this);   // drawn again when the profile picture changes
    }

    // A name saved only on this device says so: the network does not show it.
    void setDisplayName(const QString& name, bool chosen, bool published = true) {
        const bool pending = chosen && !published;
        if (name == name_ && chosen == chosen_ && pending == pending_ && !label_.isEmpty()) return;
        name_ = name; chosen_ = chosen; pending_ = pending;
        avatar_ = SocialAvatarColor(name);
        initials_ = SocialAvatarInitials({}, name);
        label_ = chosen ? name : QStringLiteral("Choose name");
        setText(!chosen ? QStringLiteral("PROFILE · Choose name")
                : pending ? QStringLiteral("PROFILE · %1 (not published)").arg(name)
                          : QStringLiteral("PROFILE · %1").arg(name));
        setAccessibleName(pending ? QStringLiteral("Public profile, %1, not published").arg(name)
                                  : QStringLiteral("Public profile, %1").arg(label_));
        setToolTip(pending ? QStringLiteral("\"%1\" is saved on this device only. Open the profile and press Publish.").arg(name)
                           : QStringLiteral("Choose the public name credited with your discoveries. A pseudonym is welcome."));
        updateGeometry();
        update();
    }

    QSize sizeHint() const override {
        const auto suffix = pending_ ? fontMetrics().horizontalAdvance(pendingSuffix()) : 0;
        return {qBound(106, fontMetrics().horizontalAdvance(label_) + suffix + 55, 170), 30};
    }
    QSize minimumSizeHint() const override { return {106, 30}; }

protected:
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Down) {
            if (!event->isAutoRepeat()) showMenu();
            event->accept();
            return;
        }
        QPushButton::keyPressEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto bounds = QRectF(rect()).adjusted(1, 1, -1, -1);
        const bool open = menu() && menu()->isVisible();
        p.setBrush(QColor(underMouse() || open ? "#172f35" : "#102329"));
        p.setPen(QPen(QColor(hasFocus() || open ? "#86dbca" : "#3e6973"), hasFocus() ? 1.5 : 1));
        p.drawRoundedRect(bounds, 14, 14);

        const QRectF disc(6, (height() - 20) / 2., 20, 20);
        // The profile picture chosen for the chat, the same on every computer of this identity; else the initials.
        if (!SocialDrawFace(&p, disc.toRect(), SocialFaces::shared().self())) {
        p.setPen(Qt::NoPen);
        p.setBrush(avatar_);
        p.drawEllipse(disc);
        QFont initials(font());
        initials.setPixelSize(10);
        initials.setWeight(QFont::DemiBold);
        p.setFont(initials);
        p.setPen(QColor("#214b50"));
        p.drawText(disc, Qt::AlignCenter, initials_);
        }

        p.setFont(font());
        p.setPen(QColor("#d2eee9"));
        auto label = rect().adjusted(32, 0, -21, 0);
        if (pending_) {
            // The warning keeps its room; a long name gives way to it.
            const auto suffix = fontMetrics().horizontalAdvance(pendingSuffix());
            const auto name = fontMetrics().elidedText(label_, Qt::ElideRight, qMax(0, label.width() - suffix));
            p.drawText(label, Qt::AlignVCenter | Qt::AlignLeft, name);
            label.setLeft(label.left() + fontMetrics().horizontalAdvance(name));
            p.setPen(QColor("#ffbd69"));
            p.drawText(label, Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(pendingSuffix(), Qt::ElideRight, label.width()));
        } else {
            p.drawText(label, Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(label_, Qt::ElideRight, label.width()));
        }
        const auto x = width() - 12, y = height() / 2;
        p.setPen(QPen(QColor("#95c9c7"), 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPolygonF chevron;
        chevron << QPointF(x - 3, y - 1) << QPointF(x, y + 2) << QPointF(x + 3, y - 1);
        p.drawPolyline(chevron);
    }

private:
    static QString pendingSuffix() { return QStringLiteral(" · not published"); }
    QString label_, name_;
    QString initials_;
    QColor avatar_;
    bool chosen_{}, pending_{};
};

// The profile window has a fixed width, so every field knows its size before the window opens:
// nothing can grow afterwards and overlap the next line.
inline constexpr int profilePanelWidth = 402;
inline constexpr int profilePanelMargin = 12;
inline constexpr int profileCardPadding = 14; // the border of a card included
inline constexpr int profileContentWidth = profilePanelWidth - 2 * (profilePanelMargin + profileCardPadding);
inline constexpr int profileSideButtonWidth = 72;

inline QFont profileCodeFont() {
    QFont font(QStringLiteral("Consolas"));
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(12);
    return font;
}

// Section title with a coloured tag: green for what everyone sees, red for what must stay secret.
inline QHBoxLayout* profileSectionTitle(QWidget* parent, const QString& title, bool everyoneSees) {
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    auto* label = new QLabel(title, parent);
    label->setProperty("profileRole", "title");
    auto* tag = new QLabel(everyoneSees ? QStringLiteral("PUBLIC") : QStringLiteral("PRIVATE"), parent);
    tag->setObjectName(everyoneSees ? "pgn-profile-public-tag" : "pgn-profile-private-tag");
    tag->setProperty("profileRole", everyoneSees ? "public" : "private");
    tag->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto* note = new QLabel(everyoneSees ? QStringLiteral("visible to everyone") : QStringLiteral("never share it"), parent);
    note->setProperty("profileRole", everyoneSees ? "publicNote" : "privateNote");
    row->addWidget(label);
    row->addWidget(tag);
    row->addStretch();
    row->addWidget(note);
    return row;
}

inline QFrame* profileDivider(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setFixedHeight(1);
    line->setStyleSheet("background:#1f3c44;border:0;");
    return line;
}

// One card for one subject, so that nobody mistakes what everyone sees for what must stay secret (Alex, 31 Dec 2026).
inline QVBoxLayout* profileCard(QWidget* panel, QVBoxLayout* into, const QString& name, bool everyoneSees = true) {
    auto* card = new QFrame(panel);
    card->setObjectName(name);
    card->setAttribute(Qt::WA_StyledBackground);
    card->setStyleSheet(QStringLiteral("QFrame#%1{background:%2;border:1px solid %3;border-radius:10px;}")
        .arg(name, everyoneSees ? QStringLiteral("#0d232b") : QStringLiteral("#1b171d"), everyoneSees ? QStringLiteral("#274a53") : QStringLiteral("#7c3a42")));
    auto* inside = new QVBoxLayout(card);
    inside->setContentsMargins(profileCardPadding, 12, profileCardPadding, 13);
    inside->setSpacing(8);
    into->addWidget(card);
    return inside;
}

// Read-only public value. A mining address fits on one line, at the height of the button beside it;
// a longer value wraps onto a second line instead of being cut.
class ReadOnlyProfileField final : public QPlainTextEdit {
public:
    ReadOnlyProfileField(QWidget* parent, const QString& name) : QPlainTextEdit(parent) {
        setObjectName(name);
        setReadOnly(true);
        setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        setCursorWidth(0);
        viewport()->setCursor(Qt::IBeamCursor);
        setTabChangesFocus(true);
        setWordWrapMode(QTextOption::WrapAnywhere);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        QFont code = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        code.setPointSize(10);
        setFont(code);
        document()->setDocumentMargin(0);
        setStyleSheet("QPlainTextEdit{border:1px solid #2f5560;border-radius:7px;background:#091b23;color:#dff5f2;padding:7px 8px 5px 8px;}"
                      "QPlainTextEdit:focus{border-color:#69efc5;}");
        connect(this, &QPlainTextEdit::textChanged, this, [this] { fitHeight(); });
        fitHeight();
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QPlainTextEdit::resizeEvent(event);
        fitHeight();
    }

private:
    static constexpr int oneLineHeight = 30;  // the height of the Copy button beside the field
    void fitHeight() {
        const QFontMetrics metrics(font());
        const int available = viewport()->width() > 1 ? viewport()->width() : width() - 18;
        const int textHeight=metrics.boundingRect(QRect(0,0,qMax(1,available),10000),Qt::TextWrapAnywhere,toPlainText()).height();
        const int wanted = qMax(oneLineHeight,textHeight+14);
        if (height() != wanted) setFixedHeight(wanted);
    }
};

// Blurs an image with three box passes, close to a Gaussian blur.
inline QImage blurredProfileImage(QImage image, int radius) {
    image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int width = image.width(), height = image.height(), window = 2 * radius + 1;
    if (width == 0 || height == 0 || radius < 1) return image;
    const auto pass = [&](bool horizontal) {
        const int length = horizontal ? width : height, lines = horizontal ? height : width;
        std::vector<std::array<int, 4>> line(length);
        const auto pixel = [&](int along, int across) -> QRgb& {
            return horizontal ? reinterpret_cast<QRgb*>(image.scanLine(across))[along]
                              : reinterpret_cast<QRgb*>(image.scanLine(along))[across];
        };
        for (int across = 0; across < lines; ++across) {
            for (int i = 0; i < length; ++i) {
                const auto value = pixel(i, across);
                line[i] = {qRed(value), qGreen(value), qBlue(value), qAlpha(value)};
            }
            std::array<int, 4> sum{};
            for (int i = -radius; i <= radius; ++i)
                for (int c = 0; c < 4; ++c) sum[c] += line[qBound(0, i, length - 1)][c];
            for (int i = 0; i < length; ++i) {
                pixel(i, across) = qRgba(sum[0] / window, sum[1] / window, sum[2] / window, sum[3] / window);
                const auto& entering = line[qMin(length - 1, i + radius + 1)];
                const auto& leaving = line[qMax(0, i - radius)];
                for (int c = 0; c < 4; ++c) sum[c] += entering[c] - leaving[c];
            }
        }
    };
    for (int round = 0; round < 3; ++round) { pass(true); pass(false); }
    return image;
}

// The private profile code is hidden until the user clicks it, and hidden again on the next click.
// While hidden, the real code is never drawn: the blur covers a random decoy of the same shape, so no
// screenshot, filter or model can recover the code from the picture.
class PrivateCodeField final : public QWidget {
public:
    std::function<void()> activated;

    explicit PrivateCodeField(QWidget* parent) : QWidget(parent) {
        setObjectName("pgn-private-profile-code");
        setAccessibleName("Private profile code");
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
        static constexpr char alphabet[] = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
        decoy_ = QStringLiteral("PGN-PROFILE-1-");
        for (int i = 0; i < 96; ++i) decoy_ += QLatin1Char(alphabet[QRandomGenerator::system()->bounded(int(sizeof alphabet) - 1)]);
        const QRect text = QFontMetrics(profileCodeFont())
            .boundingRect(QRect(0, 0, profileContentWidth - 20, 10000), Qt::TextWrapAnywhere, decoy_);
        setFixedSize(profileContentWidth, text.height() + 18);
        conceal();
    }
    ~PrivateCodeField() override { wipe(); }

    bool concealed() const { return code_.isEmpty(); }
    quint64 revealGeneration() const { return revealGeneration_; }
    void reveal(const QString& code) {
        wipe();
        code_ = code;
        notice_.clear();
        setAccessibleDescription("Shown. Click or press Space to hide it.");
        update();
    }
    void conceal(const QString& notice = {}) {
        ++revealGeneration_;
        wipe();
        notice_ = notice;
        setAccessibleDescription("Hidden. Click or press Space to show it.");
        update();
    }
    void setDecoyForTest(const QString& decoy) { decoy_ = decoy; blurred_ = {}; update(); }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && activated) activated();
        event->accept();
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            if (!event->isAutoRepeat() && activated) activated();
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF frame = QRectF(rect()).adjusted(.5, .5, -.5, -.5);
        const bool hot = hasFocus() || underMouse();
        p.setPen(QPen(QColor(hasFocus() ? "#69efc5" : hot ? "#b5525a" : "#8a3a3a"), 1));
        p.setBrush(QColor("#091b23"));
        p.drawRoundedRect(frame, 7, 7);
        const QRect text = rect().adjusted(10, 9, -10, -9);
        QTextOption wrap(Qt::AlignLeft | Qt::AlignTop);
        wrap.setWrapMode(QTextOption::WrapAnywhere);
        if (!concealed()) {
            p.setFont(profileCodeFont());
            p.setPen(QColor("#f2fffc"));
            p.drawText(QRectF(text), code_, wrap);
            return;
        }
        const qreal ratio = devicePixelRatioF();
        if (blurred_.isNull() || blurred_.size() != text.size() * ratio) {
            QImage sharp(text.size() * ratio, QImage::Format_ARGB32_Premultiplied);
            sharp.setDevicePixelRatio(ratio);
            sharp.fill(Qt::transparent);
            QPainter decoy(&sharp);
            decoy.setFont(profileCodeFont());
            decoy.setPen(QColor("#c7e6ea"));
            decoy.drawText(QRectF(QPointF(0, 0), QSizeF(text.size())), decoy_, wrap);
            decoy.end();
            blurred_ = blurredProfileImage(sharp, qRound(4 * ratio));
            blurred_.setDevicePixelRatio(ratio);
        }
        p.drawImage(text.topLeft(), blurred_);
        const QString label = notice_.isEmpty() ? QStringLiteral("Hidden · click to show") : notice_;
        QFont font(QStringLiteral("Segoe UI"));
        font.setPixelSize(12);
        font.setWeight(QFont::DemiBold);
        p.setFont(font);
        const int labelWidth = qMin(width() - 24, QFontMetrics(font).horizontalAdvance(label) + 44);
        const QRectF pill(QPointF((width() - labelWidth) / 2., (height() - 28) / 2.), QSizeF(labelWidth, 28));
        p.setPen(QPen(QColor(hot ? "#b5525a" : "#8a3a3a"), 1));
        p.setBrush(QColor(16, 32, 38, 235));
        p.drawRoundedRect(pill, 14, 14);
        // A closed eye: the code is hidden.
        const QPointF eye(pill.left() + 18, pill.center().y());
        p.setPen(QPen(QColor("#ff9d94"), 1.4, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        QPainterPath lid;
        lid.moveTo(eye + QPointF(-7, -1));
        lid.quadTo(eye + QPointF(0, 6), eye + QPointF(7, -1));
        p.drawPath(lid);
        for (const qreal x : {-4.5, 0., 4.5}) p.drawLine(eye + QPointF(x, 3.5), eye + QPointF(x * 1.25, 6));
        p.setPen(QColor("#ffd5d0"));
        p.drawText(pill.adjusted(32, 0, -12, 0), Qt::AlignVCenter | Qt::AlignLeft, label);
    }

private:
    void wipe() {
        code_.fill(QChar(0));
        code_.clear();
    }
    quint64 revealGeneration_{};
    QString code_;
    QString decoy_;
    QString notice_;
    QImage blurred_;
};

// The profile's questions use Horizon's colours and large buttons, the one that acts standing out.
inline void styleProfileDialog(QDialog* dialog) {
    for (auto* box : dialog->findChildren<QDialogButtonBox*>())
        for (auto* button : box->buttons()) {
            button->setProperty("pgnRole", box->buttonRole(button) == QDialogButtonBox::AcceptRole ? "act" : "other");
            button->setCursor(Qt::PointingHandCursor);
        }
    dialog->setStyleSheet(QStringLiteral(R"QSS(
QDialog {background:#0b1d24;}
QLabel {color:#d8f1ee;font:13px "Segoe UI";background:transparent;}
QLineEdit {background:#091b23;color:#dff5f2;border:1px solid #2f5560;border-radius:7px;padding:6px 8px;font:13px "Segoe UI";}
QPushButton {min-width:150px;min-height:36px;padding:0 18px;border:1px solid #3e6973;border-radius:8px;
             background:#102a31;color:#d8f1ee;font:600 13px "Segoe UI";}
QPushButton:hover {background:#17383f;border-color:#5f9aa3;}
QPushButton:pressed {background:#0d2329;}
QPushButton:focus {border-color:#69efc5;}
QPushButton[pgnRole="act"] {background:#14443d;border-color:#2f7f69;color:#69efc5;}
QPushButton[pgnRole="act"]:hover {background:#1b5a50;border-color:#69efc5;}
)QSS"));
}

inline void addPortableProfileControls(QMenu* menu,QWidget* panel,QVBoxLayout* cards,app::PortableSocialProfile* profile) {
    if(!profile||!profile->available())return;
    auto* layout=profileCard(panel,cards,"pgn-profile-card-code",false);
    layout->addLayout(profileSectionTitle(panel,"PRIVATE PROFILE CODE",false));
    auto* display=new PrivateCodeField(panel);
    layout->addWidget(display);
    auto* warning=new QLabel("Anyone with this code controls your profile. Use it only on your own Horizon clients.",panel);
    warning->setProperty("profileRole","privateNote");warning->setWordWrap(true);layout->addWidget(warning);
    auto* actions=new QHBoxLayout;
    auto* status=new QLabel(panel);status->setObjectName("pgn-private-profile-status");status->setWordWrap(true);
    auto* copy=new QPushButton("Copy",panel);copy->setObjectName("pgn-private-profile-copy");copy->setFixedWidth(profileSideButtonWidth);
    auto* importButton=new QPushButton("Import",panel);importButton->setObjectName("pgn-private-profile-import");importButton->setFixedWidth(profileSideButtonWidth);
    auto* renew=new QPushButton("Renew",panel);renew->setObjectName("pgn-private-profile-renew");renew->setFixedWidth(profileSideButtonWidth);
    renew->setToolTip("Replace this code with a new one, for example if someone else may have seen it.");
    actions->addWidget(status,1);actions->addWidget(copy);actions->addWidget(importButton);actions->addWidget(renew);
    layout->addLayout(actions);
    const auto prepare=[profile,display,copy,renew,status]{
        display->conceal();
        copy->setEnabled(profile->configured());
        renew->setEnabled(profile->configured());
        status->setText(profile->configured()?QString():QString("Preparing your private code…"));
    };
    display->activated=[profile,display,menu]{
        if(!display->concealed()){display->conceal();return;}
        if(!profile->configured()){display->conceal("Not ready yet");return;}
        display->conceal("Opening…");
        const auto generation=display->revealGeneration();
        profile->copyCode([field=QPointer<PrivateCodeField>(display),popup=QPointer<QMenu>(menu),generation](QByteArray code,QString error){
            if(field&&popup&&popup->isVisible()&&field->isVisible()&&field->revealGeneration()==generation){
                if(error.isEmpty()&&code.startsWith("PGN-PROFILE-1-"))field->reveal(QString::fromLatin1(code));
                else field->conceal("Private code unavailable");
            }
            code.fill('\0');
        });
    };
    QObject::connect(menu,&QMenu::aboutToShow,panel,prepare);
    QObject::connect(menu,&QMenu::aboutToHide,display,[display]{display->conceal();});
    profile->changed=[popup=QPointer<QMenu>(menu),prepare]{
        if(popup&&popup->isVisible())prepare();
    };
    QObject::connect(importButton,&QPushButton::clicked,panel,[profile,menu]{
        auto* dialog=new QInputDialog(menu->parentWidget());
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle("Import private profile");
        dialog->setLabelText("Private profile code from another Horizon client");
        dialog->setTextEchoMode(QLineEdit::Password);
        QObject::connect(dialog,&QInputDialog::textValueSelected,dialog,[profile,dialog](const QString& value){
            if(value.trimmed().isEmpty())return;
            auto code=value.trimmed().toLatin1();
            profile->createOrImport(code,[owner=QPointer<QWidget>(dialog->parentWidget())](QByteArray,QString error){
                if(owner&&!error.isEmpty()){
                    auto* message=new QMessageBox(QMessageBox::Information,"Private profile",error,QMessageBox::Ok,owner);
                    message->setAttribute(Qt::WA_DeleteOnClose);
                    styleProfileDialog(message);
                    message->open();
                }
            });
            code.fill('\0');
        });
        menu->hide();
        styleProfileDialog(dialog);
        dialog->open();
    });
    // The old code may be in someone else's hands, so the question says what
    // changes and what the person must do next before anything is created.
    QObject::connect(renew,&QPushButton::clicked,panel,[profile,menu,status]{
        auto* question=new QMessageBox(QMessageBox::Question,"New private code",
            "Horizon will create a new private code for your profile. Your miner's wallet links "
            "your activity to it, so the old code no longer speaks for this miner.\n\n"
            "Afterwards, copy the new code and keep it somewhere safe. Your other Horizon "
            "clients need the new code too.",
            QMessageBox::Cancel,menu->parentWidget());
        question->setObjectName("pgn-private-profile-renew-confirm");
        question->setAttribute(Qt::WA_DeleteOnClose);
        auto* create=question->addButton("Create new code",QMessageBox::AcceptRole);
        question->setDefaultButton(QMessageBox::Cancel);
        styleProfileDialog(question);
        QObject::connect(question,&QMessageBox::buttonClicked,question,
            [profile,create,label=QPointer<QLabel>(status),owner=QPointer<QWidget>(menu->parentWidget())](QAbstractButton* clicked){
            if(clicked!=create)return;
            profile->renew([label,owner](QByteArray,QString error){
                if(label)label->setText(error.isEmpty()?QString("New code ready. Copy it and keep it safe."):error);
                if(owner&&!error.isEmpty()){
                    auto* message=new QMessageBox(QMessageBox::Information,"Private profile",error,QMessageBox::Ok,owner);
                    message->setAttribute(Qt::WA_DeleteOnClose);
                    styleProfileDialog(message);
                    message->open();
                }
            });
        });
        menu->hide();
        question->open();
    });
    QObject::connect(copy,&QPushButton::clicked,panel,[profile,status]{
        const QPointer<QLabel> label(status);
        profile->copyCode([label](QByteArray code,QString error){
            if(!label)return;
            if(error.isEmpty()&&code.startsWith("PGN-PROFILE-1-")){
                QApplication::clipboard()->setText(QString::fromLatin1(code));
                label->setText("Copied. Paste it into your other Horizon client.");
                code.fill('\0');
            }else label->setText(error.isEmpty()?QString("Could not read the private profile code."):error);
        },true);
    });
    copy->setEnabled(false);
    renew->setEnabled(false);
}

// Publishing cannot be undone, so it needs an answer to this question.
inline void askToPublishName(QWidget* button,const QString& name,std::function<void(bool)> answered) {
    if(auto* open=button->findChild<QMessageBox*>("pgn-public-profile-confirm")){
        open->disconnect(button);
        open->setObjectName({});
        open->close();
    }
    auto* question=new QMessageBox(QMessageBox::Question,"Publish your public name",
        QString("Publish the name \"%1\"?").arg(name),QMessageBox::Cancel,button);
    question->setObjectName("pgn-public-profile-confirm");
    question->setAttribute(Qt::WA_DeleteOnClose);
    question->setTextFormat(Qt::PlainText);
    question->setInformativeText("Everyone sees this name in place of your present one. Your miner, its history and its rewards stay the same. "
                                 "You can choose another name later.");
    auto* publish=question->addButton("Publish",QMessageBox::AcceptRole);
    question->setDefaultButton(QMessageBox::Cancel);
    styleProfileDialog(question);
    QObject::connect(question,&QMessageBox::finished,button,[question,publish,answered=std::move(answered)](int){
        answered(question->clickedButton()==publish);
    });
    question->open();
}

// A wide button that opens one of Horizon's tool windows from the profile window.
class ProfileToolButton final : public QPushButton {
public:
    ProfileToolButton(const QString& title, QWidget* parent, bool picture=false) : QPushButton(title, parent), picture_(picture) {
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
        setFixedHeight(34);
        setFocusPolicy(Qt::TabFocus);  // The focus outline is for the keyboard; a click leaves no outline (Alex, 20 Dec 2026).
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hot = underMouse() || isDown();
        p.setPen(QPen(QColor(hasFocus() ? "#69efc5" : hot ? "#5f9aa3" : "#3e6973"), 1));
        p.setBrush(QColor(isDown() ? "#0d2329" : hot ? "#17383f" : "#102a31"));
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 7, 7);
        p.setPen(QColor("#d8f1ee"));
        int left=12;
        if(picture_){
            const auto id=SocialFaces::shared().self();
            const auto name=window()->parentWidget()?window()->parentWidget()->property("pgn_public_name").toString():QString{};
            const QRect thumbnail(10,(height()-20)/2,20,20);
            if(!SocialDrawFace(&p,thumbnail,id)){
                p.save();
                p.setPen(Qt::NoPen);
                p.setBrush(SocialAvatarColor(name));
                p.drawEllipse(thumbnail);
                p.setPen(QColor("#143639"));
                p.drawText(thumbnail,Qt::AlignCenter,SocialAvatarInitials(id,name));
                p.restore();
            }
            left=39;
        }
        const int side = isCheckable() ? 52 : 28;
        p.drawText(rect().adjusted(left, 0, -side, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   fontMetrics().elidedText(text(), Qt::ElideRight, width() - side - left));
        if (isCheckable()) {  // A switch: its state on the right instead of the arrow.
            const QRectF pill(width() - 46, height() / 2. - 9, 36, 18);
            p.setPen(QPen(QColor(isChecked() ? "#69efc5" : "#3e6973"), 1));
            p.setBrush(QColor(isChecked() ? "#14443d" : "#0c1f25"));
            p.drawRoundedRect(pill, 9, 9);
            p.setPen(QColor(isChecked() ? "#69efc5" : "#7f9ea2"));
            p.drawText(pill, Qt::AlignCenter, isChecked() ? "On" : "Off");
            return;
        }
        const qreal x = width() - 16, y = height() / 2.;
        p.setPen(QPen(QColor("#95c9c7"), 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF{QPointF(x - 2.5, y - 4.5), QPointF(x + 2, y), QPointF(x - 2.5, y + 4.5)});
    }
private:
    bool picture_{};
};

// The window opens under the profile button, right-aligned with it, and always stays inside the
// application window and the screen, whatever the size of either.
class ProfileMenuPlacement final : public QObject {
public:
    ProfileMenuPlacement(QMenu* menu, QWidget* anchor) : QObject(menu), menu_(menu), anchor_(anchor) {
        menu->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == menu_ && (event->type() == QEvent::Show || (event->type()==QEvent::Resize&&menu_->isVisible())) && anchor_) place();
        return false;
    }

private:
    void place() {
        const QSize size = menu_->size();
        const QRect window = anchor_->window()->geometry();
        const QRect screen = anchor_->screen() ? anchor_->screen()->availableGeometry() : window;
        const int left = qMax(window.left(), screen.left()) + 6;
        const int right = qMin(window.right(), screen.right()) - 6;
        const QPoint corner = anchor_->mapToGlobal(QPoint(anchor_->width(), anchor_->height() + 6));
        int x = qBound(left, corner.x() - size.width(), qMax(left, right - size.width()));
        int y = corner.y();
        if (y + size.height() > screen.bottom()) y = qMax(screen.top(), screen.bottom() - size.height());
        menu_->move(x, y);
    }
    QPointer<QMenu> menu_;
    QPointer<QWidget> anchor_;
};

// QMenu keeps the size it first read of its content. Told that the content changed, it reads it again, so the window
// is never opened at the height the picture editor, or a shorter list of tools, had left behind.
inline void measureProfileMenu(QMenu* menu) {
    for (auto* action : menu->actions()) {
        QActionEvent changed(QEvent::ActionChanged, action);
        QCoreApplication::sendEvent(menu, &changed);
    }
}

inline QString profilePanelStyle() {
    return QStringLiteral(R"QSS(
QWidget#pgn-profile-panel,QWidget#pgn-profile-container,QWidget#pgn-profile-tools,
QWidget#pgn-profile-picture-editor,QWidget#pgn-profile-picture-content,QWidget#pgn-profile-picture-adjust,
QWidget#pgn-profile-picture-preview {background:#0b1d24;}
QWidget#pgn-profile-picture-editor QLabel[profilePictureTitle="true"] {font:600 16px "Segoe UI";color:#e6fbf7;background:#0b1d24;}
QWidget#pgn-profile-picture-editor QPushButton[profilePicturePrimary="true"] {background:#14443d;color:#bdfbea;border-color:#2f7f69;}
QWidget#pgn-profile-panel QLabel {color:#a9c7cb;font:12px "Segoe UI";background:transparent;}
QWidget#pgn-profile-panel QLabel[profileRole="title"] {color:#e6fbf7;font:600 11px "Segoe UI";letter-spacing:1px;}
QWidget#pgn-profile-panel QLabel[profileRole="public"] {color:#69efc5;background:#0f3a32;border:1px solid #2f7f69;border-radius:8px;padding:0 7px;font:700 10px "Segoe UI";}
QWidget#pgn-profile-panel QLabel[profileRole="private"] {color:#ff8a80;background:#3a1416;border:1px solid #8a3a3a;border-radius:8px;padding:0 7px;font:700 10px "Segoe UI";}
QWidget#pgn-profile-panel QLabel[profileRole="publicNote"] {color:#69efc5;font:11px "Segoe UI";}
QWidget#pgn-profile-panel QLabel[profileRole="privateNote"] {color:#ff9d94;font:11px "Segoe UI";}
QWidget#pgn-profile-panel QLabel[profileRole="hint"] {color:#7f9fa5;font:11px "Segoe UI";}
QWidget#pgn-profile-panel QLineEdit {background:#091b23;color:#f2fffc;border:1px solid #2f5560;border-radius:7px;padding:4px 8px;font:13px "Segoe UI";min-height:20px;}
QWidget#pgn-profile-panel QLineEdit:focus {border-color:#69efc5;}
QWidget#pgn-profile-panel QPushButton {background:#102a31;color:#d8f1ee;border:1px solid #3e6973;border-radius:7px;padding:4px 10px;font:12px "Segoe UI";min-height:20px;}
QWidget#pgn-profile-panel QPushButton:hover {background:#17383f;border-color:#5f9aa3;}
QWidget#pgn-profile-panel QPushButton:pressed {background:#0d2329;}
QWidget#pgn-profile-panel QPushButton:focus {border-color:#69efc5;}
QWidget#pgn-profile-panel QPushButton:disabled {background:#0c1f25;color:#56747a;border-color:#24434a;}
)QSS");
}

// Adds a tool window to the bottom of the profile window, as a real button.
inline QPushButton* addProfileTool(QPushButton* profileButton, const QString& title, std::function<void()> open) {
    auto* tools = profileButton->findChild<QWidget*>("pgn-profile-tools");
    if (!tools) return nullptr;
    auto* button = new ProfileToolButton(title, tools);
    button->setObjectName("pgn-profile-tool");
    tools->layout()->addWidget(button);
    tools->show();
    QObject::connect(button, &QPushButton::clicked, tools, [menu = QPointer<QMenu>(profileButton->menu()), open = std::move(open)] {
        if (menu) menu->hide();
        open();
    });
    return button;
}

// Adds an on/off switch to the bottom of the profile window. The window stays open when it is used.
inline QPushButton* addProfileToggle(QPushButton* profileButton, const QString& title, bool checked) {
    auto* tools = profileButton->findChild<QWidget*>("pgn-profile-tools");
    if (!tools) return nullptr;
    auto* button = new ProfileToolButton(title, tools);
    button->setObjectName("pgn-profile-toggle");
    button->setCheckable(true); button->setChecked(checked);
    button->setAccessibleName(title);
    tools->layout()->addWidget(button);
    tools->show();
    return button;
}

inline QPushButton* createPublicProfileButton(QWidget* parent,app::PortableSocialProfile* profile=nullptr) {
    auto* button = new HorizonProfileButton(parent);
    button->setObjectName("pgn-public-profile");
    auto* menu = new QMenu(button); button->setMenu(menu);
    menu->setStyleSheet("QMenu{background:#0b1d24;border:1px solid #2f5a63;padding:0;margin:0;}");
    new ProfileMenuPlacement(menu, button);
    auto* container = new QWidget(menu);
    container->setObjectName("pgn-profile-container");
    container->setAttribute(Qt::WA_StyledBackground);
    container->setFixedWidth(profilePanelWidth);
    container->setStyleSheet(dataPanelStyle()+profilePanelStyle());
    auto* pages=new QStackedLayout(container);
    pages->setContentsMargins(0,0,0,0);
    pages->setSizeConstraint(QLayout::SetNoConstraint);
    auto* panel = new QWidget(container);
    pages->addWidget(panel);
    panel->setObjectName("pgn-profile-panel");
    panel->setAttribute(Qt::WA_StyledBackground);

    panel->setFixedWidth(profilePanelWidth);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(profilePanelMargin,12,profilePanelMargin,12); layout->setSpacing(10);

    auto* nameCard=profileCard(panel,layout,"pgn-profile-card-name");
    nameCard->addLayout(profileSectionTitle(panel,"PUBLIC NAME",true));
    auto* row = new QHBoxLayout; row->setSpacing(8);
    auto* field = new QLineEdit(panel);
    field->setObjectName("pgn-public-profile-name");
    field->setMaxLength(publicNameMaximumLength);
    field->setValidator(new QRegularExpressionValidator(publicNameCharacters(),field));
    // Alex, 10 Dec: the name is published by itself; the button says what it does.
    auto* save = new QPushButton("Publish",panel);
    save->setObjectName("pgn-public-profile-save"); save->setFixedWidth(profileSideButtonWidth);
    row->addWidget(field,1); row->addWidget(save); nameCard->addLayout(row);
    auto* hint = new QLabel("Shown on reports, in Chat and on the leaderboard. Published when you press Enter, "
                            "press Publish or close this window. You can change a published name; your history stays.",panel);
    hint->setProperty("profileRole","hint"); hint->setWordWrap(true); nameCard->addWidget(hint);
    auto* state = new QLabel(panel); state->setObjectName("pgn-public-profile-save-state"); state->setWordWrap(true);
    auto* registration = new QLabel(panel);registration->hide();
    registration->setObjectName("pgn-public-profile-registration"); registration->setWordWrap(true);
    nameCard->addWidget(state); nameCard->addWidget(registration);

    auto* addressCard=profileCard(panel,layout,"pgn-profile-card-address");
    addressCard->addLayout(profileSectionTitle(panel,"PUBLIC MINING ADDRESS",true));
    auto* auditRow=new QHBoxLayout; auditRow->setSpacing(8);
    auto* auditAddress=new ReadOnlyProfileField(panel,"pgn-public-audit-address");
    auditAddress->setAccessibleName("Public mining address");
    auditAddress->setPlainText("Mining address unavailable");
    auto* auditCopy=new QPushButton("Copy",panel);auditCopy->setObjectName("pgn-public-audit-copy");
    auditCopy->setFixedWidth(profileSideButtonWidth);auditCopy->setEnabled(false);
    auditRow->addWidget(auditAddress,1);auditRow->addWidget(auditCopy,0,Qt::AlignTop);addressCard->addLayout(auditRow);
    auto* access=new QLabel("",panel);access->setObjectName("pgn-public-mining-access");access->setWordWrap(true);access->hide();addressCard->addWidget(access);
    QObject::connect(auditCopy,&QPushButton::clicked,panel,[auditAddress]{if(!auditAddress->toPlainText().isEmpty())QApplication::clipboard()->setText(auditAddress->toPlainText());});

    addPortableProfileControls(menu,panel,layout,profile);

    // Tool windows, added by the application with addProfileTool. Hidden while there is none.
    auto* tools=new QWidget(panel);tools->setObjectName("pgn-profile-tools");tools->setAttribute(Qt::WA_StyledBackground);
    auto* toolsLayout=new QVBoxLayout(tools);toolsLayout->setContentsMargins(0,8,0,0);toolsLayout->setSpacing(6);
    toolsLayout->addWidget(profileDivider(tools));
    auto* toolsTitle=new QLabel("TOOLS",tools);toolsTitle->setProperty("profileRole","title");
    toolsLayout->addSpacing(4);toolsLayout->addWidget(toolsTitle);
    tools->hide();layout->addWidget(tools);

    auto* embedded = new QWidgetAction(menu); MenuContent::hold(container); embedded->setDefaultWidget(container); menu->addAction(embedded);
    QObject::connect(menu, &QMenu::aboutToShow, menu, [menu, container] {
        // The address knows its width, hence its number of lines, only once laid out. Drawing one point lays out
        // everything still hidden; measured before that, its card keeps an empty band.
        container->grab(QRect(0, 0, 1, 1));
        measureProfileMenu(menu);
    });
    QSettings settings;
    const auto initial = settings.value("public/profileDraft",settings.value("public/profileName","PGN")).toString();
    field->setText(initial); // Actual text, never an empty default placeholder.
    const auto refreshHeader = [button,state] {
        QSettings stored; const auto name = stored.value("public/profileName","PGN").toString();
        const bool chosen = stored.value("public/profileChosen",false).toBool();
        button->setDisplayName(name,chosen,!publicNameOnlySaved(stored));
        // Found on another miner just before sending: nothing was published.
        const bool taken = publicNameTaken(stored);
        if (taken) {
            state->setText(QStringLiteral("\"%1\" is already used by another miner · not published. Choose another name.").arg(name));
            state->setStyleSheet("color:#ffbd69");
        }
        button->setProperty("pgn_public_name",name);
        button->setProperty("pgn_public_name_network_confirmed",false);
    };
    const auto persist = [button,field,state,registration,refreshHeader] {
        QSettings stored;
        const bool saved = savePublicProfileDraft(stored,field->text());
        button->setProperty("pgn_public_profile_saved",saved);
        button->setProperty("pgn_public_name_controller_ready",false);
        registration->clear();registration->hide();
        const auto name = canonicalPublicName(field->text());
        const bool unpublished = name && *name!=QStringLiteral("PGN") && confirmedSocialProfileName(stored)!=*name;
        state->setText(!saved ? QString("Not saved · check the name or press Save to retry")
            : field->text().trimmed().isEmpty() ? QString("Saved · PGN is used while the field is empty")
            : unpublished ? QString("Saved on this device · published when you press Enter or close this window") : QString("Saved on this device"));
        state->setStyleSheet(saved ? "color:#69efc5" : "color:#ffbd69");
        refreshHeader();
    };
    QObject::connect(field,&QLineEdit::textChanged,panel,[persist](const QString&){persist();});
    // Leaving the field only keeps the draft on this device.
    // The first name is published at once, with no question, by Publish, Enter or closing the profile
    // window (Alex, 10 Dec). Never on each key: a half-typed name would become permanent. Publishing a
    // second, different name asks once, and only from the Publish button (Alex: no several names by mistake).
    QObject::connect(save,&QPushButton::clicked,panel,[button,menu,field,save,state,persist,refreshHeader] {
        persist();
        QSettings stored;
        stored.remove("public/publishDeclined");  // pressing Publish is the user's own consent
        const auto name = canonicalPublicName(field->text());
        if (!name || !button->property("pgn_public_profile_saved").toBool() || confirmedSocialProfileName(stored)==*name) return;
        if (*name==QStringLiteral("PGN")) { confirmSavedSocialProfile(stored,*name); return; }
        const auto publish = [name=*name,save=QPointer<QPushButton>(save),state,refreshHeader](bool agreed) {
            QSettings settings;
            const bool published = agreed && confirmSavedSocialProfile(settings,name);
            // After the question the name is confirmed only now: click again so Horizon sends it to the miner
            // (main.cpp listens to this button). The click finds the name confirmed and changes nothing else.
            // It runs first: its persist() rewrites the state line, which must end on the outcome.
            if (published && save) save->click();
            state->setText(published ? "Saved · Horizon is publishing this name" : "Saved on this device · not published");
            refreshHeader();
        };
        if (confirmedSocialProfileName(stored).isEmpty()) { publish(true); return; }
        menu->hide();
        askToPublishName(button,*name,publish);
    });
    // A name unticked on purpose in the welcome window (public/publishDeclined) is never published by closing
    // the window; typing in the field, Enter or Publish are the user's own acts and lift that choice.
    const auto publishTyped = [button,field,save](bool closing) {
        QSettings stored;
        if (closing && stored.value("public/publishDeclined",false).toBool()) return;
        const auto name = canonicalPublicName(field->text());
        if (name && *name!=QStringLiteral("PGN") && confirmedSocialProfileName(stored).isEmpty() && !publicNameTaken(stored)
            && button->property("pgn_public_profile_saved").toBool()) save->click();
    };
    const auto liftDecline = [] { QSettings stored; if (stored.contains("public/publishDeclined")) { stored.remove("public/publishDeclined"); stored.sync(); } };
    QObject::connect(field,&QLineEdit::textEdited,panel,[liftDecline](const QString&){liftDecline();});
    QObject::connect(field,&QLineEdit::returnPressed,panel,[liftDecline,publishTyped]{liftDecline();publishTyped(false);});
    QObject::connect(menu,&QMenu::aboutToHide,panel,[publishTyped,container]{if(!container->property("pgn-profile-photo-active").toBool())publishTyped(true);});
    // The network may start or stop showing the name while Horizon runs.
    auto* headerRefresh = new QTimer(button);
    headerRefresh->setInterval(5000);
    QObject::connect(headerRefresh,&QTimer::timeout,button,refreshHeader);
    headerRefresh->start();
    if (!settings.contains("public/profileName")) {
        settings.setValue("public/profileName","PGN"); settings.setValue("public/profileDraft","PGN"); settings.setValue("public/profileChosen",false); settings.sync();
    }
    const auto loaded = canonicalPublicName(initial);
    // A name saved earlier but never published (Beta 86's Save asked first; the welcome box was unticked by
    // default) is published now, once, as a first name: Alex, 10 Dec, "s'il saisit son pseudo, le pseudo est publié".
    // Never a second name, never "PGN", never a name the user declined to publish in the welcome window.
    {const auto saved = canonicalPublicName(settings.value("public/profileName").toString());
     if (saved && *saved!=QStringLiteral("PGN") && settings.value("public/profileChosen",false).toBool()
         && !settings.value("public/publishDeclined",false).toBool() && confirmedSocialProfileName(settings).isEmpty()
         && !publicNameTaken(settings)) confirmSavedSocialProfile(settings,*saved);}
    state->setText(loaded && *loaded!=QStringLiteral("PGN") && confirmedSocialProfileName(settings)!=*loaded
        ? "Saved on this device · published when you press Enter or close this window" : "Saved on this device");
    refreshHeader();
    button->setProperty("pgn_public_profile_saved",settings.status()==QSettings::NoError);
    return button;
}
class ProfilePictureEscape final : public QObject {
public:
    ProfilePictureEscape(QMenu* menu,ProfilePictureEditor* editor):QObject(menu),menu_(menu),editor_(editor){
        qApp->installEventFilter(this);
    }
protected:
    bool eventFilter(QObject* watched,QEvent* event) override {
        if(event->type()!=QEvent::KeyPress||!editor_||!menu_||!editor_->isVisible()||!menu_->isVisible())return false;
        auto* widget=qobject_cast<QWidget*>(watched);
        auto* key=static_cast<QKeyEvent*>(event);
        if(key->key()!=Qt::Key_Escape||!widget||(widget!=menu_.data()&&widget!=editor_.data()&&!editor_->isAncestorOf(widget)))return false;
        editor_->goBack();
        return true;
    }
private:
    QPointer<QMenu> menu_;
    QPointer<ProfilePictureEditor> editor_;
};

inline QPushButton* addProfilePictureTool(QPushButton* profileButton,PublishProfilePicture publish) {
    auto* menu=profileButton->menu();
    auto* container=profileButton->findChild<QWidget*>("pgn-profile-container");
    auto* panel=profileButton->findChild<QWidget*>("pgn-profile-panel");
    auto* tools=profileButton->findChild<QWidget*>("pgn-profile-tools");
    if(!menu||!container||!panel||!tools)return nullptr;
    auto* pages=static_cast<QStackedLayout*>(container->layout());
    auto* button=new ProfileToolButton("Profile picture",tools,true);
    button->setObjectName("pgn-profile-picture-tool");
    tools->layout()->addWidget(button);
    tools->show();
    SocialFaces::shared().watch(button);
    auto* editor=new ProfilePictureEditor(std::move(publish),[profileButton]{
        return profileButton->property("pgn_public_name").toString();
    },container);
    pages->addWidget(editor);
    new ProfilePictureEscape(menu,editor);
    const auto normal=[container,pages,panel,editor,menu]{
        container->setProperty("pgn-profile-photo-active",false);
        editor->clear();
        pages->setCurrentWidget(panel);
        container->setMinimumHeight(0);
        container->setMaximumHeight(QWIDGETSIZE_MAX);
        menu->setMinimumHeight(0);
        menu->setMaximumHeight(QWIDGETSIZE_MAX);
        container->updateGeometry();
        measureProfileMenu(menu);
        if(menu->isVisible())menu->adjustSize();
    };
    QObject::connect(menu,&QMenu::aboutToHide,editor,normal);
    editor->back=[normal,button]{normal();button->setFocus(Qt::OtherFocusReason);};
    QObject::connect(button,&QPushButton::clicked,editor,[container,pages,editor,panel,menu]{
        if(auto* field=panel->findChild<QWidget*>("pgn-private-profile-code"))
            static_cast<PrivateCodeField*>(field)->conceal();
        editor->openCurrent();

        const int height=qMax(480,editor->panelHeight());
        container->setFixedHeight(height);
        const auto* style=menu->style();
        const int frame=style->pixelMetric(QStyle::PM_MenuPanelWidth,nullptr,menu)
                       +style->pixelMetric(QStyle::PM_MenuVMargin,nullptr,menu);
        menu->setFixedHeight(height+2*frame);
        container->setProperty("pgn-profile-photo-active",true);
        pages->setCurrentWidget(editor);
        menu->adjustSize();
        auto* old=editor->findChild<QPropertyAnimation*>("pgn-photo-slide");
        if(old)old->stop();
        if(!calmMotion()){
            auto* animation=new QPropertyAnimation(editor,"pos",editor);
            animation->setObjectName("pgn-photo-slide");
            animation->setDuration(140);
            animation->setStartValue(QPoint(20,0));
            animation->setEndValue(QPoint(0,0));
            animation->setEasingCurve(QEasingCurve::OutCubic);
            animation->start(QAbstractAnimation::DeleteWhenStopped);
        }
        editor->focusEditor();
    });
    return button;
}

// A profile acknowledgement is never a mining progress/status packet. Consume
// even a stale acknowledgement without changing the current ticket or controls.
inline bool presentPublicProfileStatus(QWidget* button,const QJsonObject& packet){
    if(packet.value("schema")!="PGN_PUBLIC_PROFILE_STATUS_V1")return false;
    if(!button||!packet.value("applied").isBool())return true;
    auto* label=button->findChild<QLabel*>("pgn-public-profile-registration");
    if(packet.value("applied").toBool()){
        // The miner receives the published name, or PGN (main.cpp), never the text being typed.
        {QSettings stored;const auto published=confirmedSocialProfileName(stored);
         if(packet.value("name").toString()!=(published.isEmpty()?QStringLiteral("PGN"):published))return true;}
        button->setProperty("pgn_public_name_controller_ready",true);
        if(label){label->clear();label->hide();}
    }else{
        button->setProperty("pgn_public_name_controller_ready",false);
        if(label){label->setText("The mining controller could not save the name.");label->show();}
    }
    return true;
}
inline void presentPublicAuditIdentity(QWidget* button,const QString& address){
    if(!button||!QRegularExpression("^(?:tpgn1[0-9a-z]{8,100}|tpgn[1-9A-HJ-NP-Za-km-z]{20,60})$").match(address).hasMatch())return;
    if(auto* field=button->findChild<QPlainTextEdit*>("pgn-public-audit-address")){
        field->setPlainText(address);
        field->moveCursor(QTextCursor::Start);
    }
    if(auto* copy=button->findChild<QPushButton*>("pgn-public-audit-copy"))copy->setEnabled(true);
    button->setProperty("pgn_public_audit_address",address);
}
inline void presentPublicMiningAccess(QWidget* button,const QJsonObject& observation){
    if(!button||observation.value("schema")!="PGN_NORMAL_MINER_ADMISSION_OBSERVATION_V1")return;
    auto* label=button->findChild<QLabel*>("pgn-public-mining-access");if(!label)return;
    const auto status=observation.value("status").toObject();const auto expected=button->property("pgn_public_mining_genesis").toString();
    const bool valid=observation.value("available").toBool()&&observation.value("state")=="ready"&&status.value("schema")=="PGN_NORMAL_MINER_JOIN_STATUS_V1"
        &&status.value("registered").isBool()&&status.value("audit_permission").isBool()&&status.value("normal_cycle_permission").isBool()
        &&QRegularExpression("^[0-9a-f]{64}$").match(status.value("genesis").toString()).hasMatch()
        &&(expected.isEmpty()||status.value("genesis")==expected);
    QString text,color="#a5bec7";
    if(!valid)text="Mining status unavailable.";
    else{
        presentPublicAuditIdentity(button,status.value("signing_address").toString());
        if(status.value("admission_mode")=="open"&&status.value("normal_cycle_permission").toBool()){text="Mining enabled.";color="#8edfc5";}
        else if(!status.value("registered").toBool()){text="Mining registration required.";color="#edc17c";}
        else if(!status.value("audit_permission").toBool()||!status.value("normal_cycle_permission").toBool()){text="Registered. Mining/audit permission is still pending.";color="#edc17c";}
        else{text=status.value("own_report_membership_quorum").toBool()?"Mining and auditing enabled. Rewards follow independent validation.":"Mining and auditing enabled. Your reports still require two independent auditors.";color="#8edfc5";}
    }
    if(label->text()!=text){label->setText(text);label->setStyleSheet("color:"+color);}
    label->show();
    button->setProperty("pgn_mining_access_observation",observation);
}
}
