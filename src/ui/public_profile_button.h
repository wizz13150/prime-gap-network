#pragma once
#include "app/horizon_portable_social.h"
#include "ui/public_profile_store.h"
#include "ui/social_presentation.h"
#include <QKeyEvent>
#include <QPainter>
#include <QPushButton>
#include <QMenu>
#include <QWidgetAction>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QTextBlock>
#include <QInputDialog>
#include <QMessageBox>
#include <QRegularExpressionValidator>
#include <QApplication>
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
    }

    void setDisplayName(const QString& name, bool chosen) {
        avatar_ = SocialAvatarColor(name);
        initials_ = SocialAvatarInitials({}, name);
        label_ = chosen ? name : QStringLiteral("Choose name");
        setText(chosen ? QStringLiteral("PROFILE · %1").arg(name) : QStringLiteral("PROFILE · Choose name"));
        setAccessibleName(QStringLiteral("Public profile, %1").arg(label_));
        updateGeometry();
        update();
    }

    QSize sizeHint() const override {
        return {qBound(106, fontMetrics().horizontalAdvance(label_) + 55, 170), 30};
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
        p.setPen(Qt::NoPen);
        p.setBrush(avatar_);
        p.drawEllipse(disc);
        QFont initials(font());
        initials.setPixelSize(10);
        initials.setWeight(QFont::DemiBold);
        p.setFont(initials);
        p.setPen(QColor("#214b50"));
        p.drawText(disc, Qt::AlignCenter, initials_);

        p.setFont(font());
        p.setPen(QColor("#d2eee9"));
        const auto label = rect().adjusted(32, 0, -21, 0);
        p.drawText(label, Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(label_, Qt::ElideRight, label.width()));
        const auto x = width() - 12, y = height() / 2;
        p.setPen(QPen(QColor("#95c9c7"), 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPolygonF chevron;
        chevron << QPointF(x - 3, y - 1) << QPointF(x, y + 2) << QPointF(x + 3, y - 1);
        p.drawPolyline(chevron);
    }

private:
    QString label_;
    QString initials_;
    QColor avatar_;
};

class ReadOnlyProfileField final : public QPlainTextEdit {
public:
    ReadOnlyProfileField(QWidget* parent, const QString& name) : QPlainTextEdit(parent) {
        setObjectName(name);
        setReadOnly(true);
        setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        setCursorWidth(0);
        viewport()->setCursor(Qt::ArrowCursor);
        setTabChangesFocus(true);
        setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        document()->setDocumentMargin(0);
        setStyleSheet("QPlainTextEdit{border:1px solid #39616a;border-radius:7px;background:#091b23;color:#c7e6ea;padding:5px;}");
        connect(this, &QPlainTextEdit::textChanged, this, &ReadOnlyProfileField::fitContent);
        fitContent();
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QPlainTextEdit::resizeEvent(event);
        fitContent();
    }

private:
    void fitContent() {
        const auto textHeight = blockBoundingRect(document()->firstBlock()).height();
        const int target = qCeil(qMax<qreal>(textHeight, fontMetrics().height()))
            + height() - viewport()->height();
        if (minimumHeight() != target) setFixedHeight(target);
    }
};

inline void addPortableProfileControls(QMenu* menu,QWidget* panel,QVBoxLayout* layout,app::PortableSocialProfile* profile) {
    if(!profile||!profile->available())return;
    layout->addWidget(new QLabel("PRIVATE PROFILE CODE",panel));
    auto* row=new QHBoxLayout;
    auto* display=new ReadOnlyProfileField(panel,"pgn-private-profile-code");
    display->setAccessibleName("Private profile code");
    auto* importButton=new QPushButton("Import",panel);
    auto* copy=new QPushButton("Copy",panel);
    auto* actions=new QVBoxLayout;
    actions->addWidget(copy);actions->addWidget(importButton);actions->addStretch();
    row->addWidget(display,1,Qt::AlignTop);row->addLayout(actions);layout->addLayout(row);
    auto* hint=new QLabel("Use this code on your other Horizon clients.",panel);
    hint->setWordWrap(true);layout->addWidget(hint);
    const auto refresh=[profile,display,copy,menu]{
        copy->setEnabled(false);
        display->setPlainText("Preparing your private code…");
        if(!profile->configured())return;
        profile->copyCode([field=QPointer<QPlainTextEdit>(display),button=QPointer<QPushButton>(copy),
                           popup=QPointer<QMenu>(menu)](QByteArray code,QString error){
            if(!field||!button||!popup||!popup->isVisible())return;
            if(error.isEmpty()&&code.startsWith("PGN-PROFILE-1-")){
                field->setPlainText(QString::fromLatin1(code));
                field->moveCursor(QTextCursor::Start);
                button->setEnabled(true);
            }else field->setPlainText("Private code unavailable.");
            code.fill('\0');
        });
    };
    QObject::connect(menu,&QMenu::aboutToShow,panel,refresh);
    QObject::connect(menu,&QMenu::aboutToHide,display,&QPlainTextEdit::clear);
    profile->changed=[popup=QPointer<QMenu>(menu),refresh]{
        if(popup&&popup->isVisible())refresh();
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
                    message->open();
                }
            });
            code.fill('\0');
        });
        menu->hide();
        dialog->open();
    });
    QObject::connect(copy,&QPushButton::clicked,panel,[profile,hint]{
        const QPointer<QLabel> status(hint);
        profile->copyCode([status](QByteArray code,QString error){
            if(!status)return;
            if(error.isEmpty()&&code.startsWith("PGN-PROFILE-1-")){
                QApplication::clipboard()->setText(QString::fromLatin1(code));
                status->setText("Copied. Paste the code into your other Horizon client.");
                code.fill('\0');
            }else status->setText(error.isEmpty()?QString("Could not read the private profile code."):error);
        },true);
    });
    copy->setEnabled(false);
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
    question->setInformativeText("This is permanent. Once the network has accepted a name for your profile, everyone can see it "
                                 "and it can be neither changed nor removed.");
    auto* publish=question->addButton("Publish",QMessageBox::AcceptRole);
    question->setDefaultButton(QMessageBox::Cancel);
    QObject::connect(question,&QMessageBox::finished,button,[question,publish,answered=std::move(answered)](int){
        answered(question->clickedButton()==publish);
    });
    question->open();
}

inline QPushButton* createPublicProfileButton(QWidget* parent,app::PortableSocialProfile* profile=nullptr) {
    auto* button = new HorizonProfileButton(parent);
    button->setObjectName("pgn-public-profile");
    auto* menu = new QMenu(button); button->setMenu(menu);
    auto* panel = new QWidget(menu);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(14,12,14,12); layout->setSpacing(8);
    layout->addWidget(new QLabel("PUBLIC NAME",panel));
    auto* row = new QHBoxLayout;
    auto* field = new QLineEdit(panel);
    field->setObjectName("pgn-public-profile-name");
    field->setMaxLength(publicNameMaximumLength);
    field->setValidator(new QRegularExpressionValidator(publicNameCharacters(),field));
    auto* save = new QPushButton("Save",panel);
    save->setObjectName("pgn-public-profile-save"); save->setFixedSize(44,24);
    row->addWidget(field,1); row->addWidget(save); layout->addLayout(row);
    auto* hint = new QLabel("Shown on reports, in Chat and on the leaderboard.",panel);
    hint->setWordWrap(true); layout->addWidget(hint);
    auto* state = new QLabel(panel); state->setObjectName("pgn-public-profile-save-state");
    auto* registration = new QLabel("Waiting for the mining controller.",panel);
    registration->setObjectName("pgn-public-profile-registration"); registration->setWordWrap(true);
    layout->addWidget(state); layout->addWidget(registration);
    addPortableProfileControls(menu,panel,layout,profile);
    auto* auditLabel=new QLabel("PUBLIC MINING ADDRESS",panel);layout->addWidget(auditLabel);
    auto* auditRow=new QHBoxLayout;
    auto* auditAddress=new ReadOnlyProfileField(panel,"pgn-public-audit-address");
    auditAddress->setAccessibleName("Public mining address");
    auditAddress->setPlainText("Waiting for the mining address");
    auto* auditCopy=new QPushButton("Copy",panel);auditCopy->setObjectName("pgn-public-audit-copy");auditCopy->setFixedSize(44,24);auditCopy->setEnabled(false);auditRow->addWidget(auditAddress,1);auditRow->addWidget(auditCopy);layout->addLayout(auditRow);
    auto* access=new QLabel("",panel);access->setObjectName("pgn-public-mining-access");access->setWordWrap(true);access->hide();layout->addWidget(access);panel->setMinimumWidth(310);
    QObject::connect(auditCopy,&QPushButton::clicked,panel,[auditAddress]{if(!auditAddress->toPlainText().isEmpty())QApplication::clipboard()->setText(auditAddress->toPlainText());});
    auto* embedded = new QWidgetAction(menu); embedded->setDefaultWidget(panel); menu->addAction(embedded); menu->addSeparator();
    QSettings settings;
    const auto initial = settings.value("public/profileDraft",settings.value("public/profileName","PGN")).toString();
    field->setText(initial); // Actual text, never an empty default placeholder.
    const auto refreshHeader = [button] {
        QSettings stored; const auto name = stored.value("public/profileName","PGN").toString();
        const bool chosen = stored.value("public/profileChosen",false).toBool();
        button->setDisplayName(name,chosen);
        button->setProperty("pgn_public_name",name);
        button->setProperty("pgn_public_name_network_confirmed",false);
    };
    const auto persist = [button,field,state,registration,refreshHeader] {
        QSettings stored;
        const bool saved = savePublicProfileDraft(stored,field->text());
        button->setProperty("pgn_public_profile_saved",saved);
        button->setProperty("pgn_public_name_controller_ready",false);
        registration->setText("Waiting for the mining controller.");
        const auto name = canonicalPublicName(field->text());
        const bool unpublished = name && *name!=QStringLiteral("PGN") && confirmedSocialProfileName(stored)!=*name;
        state->setText(!saved ? QString("Not saved · check the name or press Save to retry")
            : field->text().trimmed().isEmpty() ? QString("Saved · PGN is used while the field is empty")
            : unpublished ? QString("Saved on this device · press Save to publish it") : QString("Saved on this device"));
        state->setStyleSheet(saved ? "color:#69efc5" : "color:#ffbd69");
        refreshHeader();
    };
    QObject::connect(field,&QLineEdit::textChanged,panel,[persist](const QString&){persist();});
    // Leaving the field only keeps the draft on this device.
    QObject::connect(save,&QPushButton::clicked,panel,[button,menu,field,state,persist] {
        persist();
        QSettings stored;
        const auto name = canonicalPublicName(field->text());
        if (!name || !button->property("pgn_public_profile_saved").toBool() || confirmedSocialProfileName(stored)==*name) return;
        if (*name==QStringLiteral("PGN")) { confirmSavedSocialProfile(stored,*name); return; }
        menu->hide();
        askToPublishName(button,*name,[name=*name,state](bool publish) {
            QSettings settings;
            state->setText(publish && confirmSavedSocialProfile(settings,name) ? "Saved · Horizon is publishing this name"
                                                                               : "Saved on this device · not published");
        });
    });
    if (!settings.contains("public/profileName")) {
        settings.setValue("public/profileName","PGN"); settings.setValue("public/profileDraft","PGN"); settings.setValue("public/profileChosen",false); settings.sync();
    }
    const auto loaded = canonicalPublicName(initial);
    state->setText(loaded && *loaded!=QStringLiteral("PGN") && confirmedSocialProfileName(settings)!=*loaded
        ? "Saved on this device · press Save to publish it" : "Saved on this device");
    refreshHeader();
    button->setProperty("pgn_public_profile_saved",settings.status()==QSettings::NoError);
    button->setToolTip("Choose the public name credited with your discoveries. A pseudonym is welcome.");
    return button;
}
// A profile acknowledgement is never a mining progress/status packet. Consume
// even a stale acknowledgement without changing the current ticket or controls.
inline bool presentPublicProfileStatus(QWidget* button,const QJsonObject& packet){
    if(packet.value("schema")!="PGN_PUBLIC_PROFILE_STATUS_V1")return false;
    if(!button||!packet.value("applied").isBool())return true;
    auto* label=button->findChild<QLabel*>("pgn-public-profile-registration");
    if(packet.value("applied").toBool()){
        if(packet.value("name").toString()!=button->property("pgn_public_name").toString())return true;
        button->setProperty("pgn_public_name_controller_ready",true);
        if(label)label->setText("Public name ready.");
    }else{
        button->setProperty("pgn_public_name_controller_ready",false);
        if(label)label->setText("Controller save failed. Press Save to retry.");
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
