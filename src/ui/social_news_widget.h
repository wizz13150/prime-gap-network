#pragma once

#include "social/social_drafts.h"
#include "social/social_news.h"
#include "ui/panel_style.h"
#include "ui/refresh_button.h"
#include "ui/loading_outline.h"
#include "ui/social_face_cache.h"
#include "ui/social_icons.h"

#include <QComboBox>
#include <QButtonGroup>
#include <QAbstractTextDocumentLayout>
#include <QElapsedTimer>
#include <QDateTimeEdit>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QStyleOptionComboBox>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
#include <QTimeZone>
#include <QUuid>

namespace pgn::ui {

class SocialNewsWidget final : public QWidget {
    using Action = social::news::Action;
    using Row = social::news::Row;
    using Link = social::news::Link;
    using Content = social::news::Content;
    using Request = social::news::Request;
    class Choice final : public QComboBox {
        void paintEvent(QPaintEvent* event) override {
            QComboBox::paintEvent(event);
            QStyleOptionComboBox option;initStyleOption(&option);
            const auto center=style()->subControlRect(QStyle::CC_ComboBox,&option,QStyle::SC_ComboBoxArrow,this).center();
            QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(QColor(isEnabled()?"#a7d6d1":"#56757b"),1.4,Qt::SolidLine,Qt::RoundCap));
            const QPolygonF chevron{QPointF(center)+QPointF(-4,-2),QPointF(center)+QPointF(0,2),QPointF(center)+QPointF(4,-2)};
            painter.drawPolyline(chevron);
        }
    };
public:
    SocialNewsWidget(const social::DraftStore& store, const social::Services& services, QWidget* parent = nullptr)
        : QWidget(parent), store_(store), services_(services) {
        setObjectName("pgn-social-news");
        setMinimumWidth(0);
        setStyleSheet(dataPanelStyle()+R"(
            QFrame[newsPanel="true"]{background:#03131a;border:1px solid #1d4953;border-radius:11px}
            QWidget[newsHeader="true"]{background:#051b22;border-bottom:1px solid #1d4953}
            QFrame#news-preview{background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #291d0b,stop:1 #1a150d);border:1px solid #855d28;border-radius:9px}
            QLabel#news-brand{font-weight:750;color:#ffca81;border-right:1px solid #6b542d} QLabel[newsMuted="true"]{color:#92b6b7}
            QLabel[newsHeading="true"]{font-size:20px;font-weight:700;color:#e8fffb}
            QLabel[newsCaption="true"]{font-size:13px;font-weight:650;color:#d7f5ef}
            QWidget[newsField="true"]{background:transparent}
            QWidget#news-offline{background:#2c2317;border:1px solid #826137;border-radius:7px}
            QWidget#news-offline QLabel{color:#ffd899}
            QPushButton#news-reconnect{color:#ffe0b0;border:1px solid #856333}
            QLabel#news-history-count{background:#0d3039;color:#bce5e7;padding:2px 6px;border-radius:5px}
            QLabel[newsState]{font-size:12px;font-weight:600;padding:2px 8px;border:1px solid #36515b;border-radius:10px;background:#10252d;color:#b8cacf}
            QLabel[newsState="Live"]{border-color:#236d55;background:#0c392f;color:#76eac0}
            QLabel[newsState="Scheduled"]{border-color:#2a5579;background:#0b2b44;color:#9bcfff}
            QLabel[newsState="Removed"]{border-color:#663540;background:#311d27;color:#ffadb3}
            QLabel[newsRole]{font-size:11px;font-weight:600;padding:1px 5px;border:1px solid #376261;border-radius:4px;color:#61d2c2;background:#091f24}
            QLabel[newsRole="Administrator"]{color:#ffb75a;border-color:#755333;background:#241d17}
            QLabel[newsRole="Owner"]{color:#ffd700;border-color:#71610b;background:#242412}
            QTextEdit#news-text{background:#0c1417;color:#ffe0ad;border:1px solid #c58a3c;border-radius:7px;padding:3px 3px 3px 26px;font:600 14px 'Segoe UI'}
            QTextEdit#news-text:focus{border-color:#ffcf8a} QPushButton#news-publish{background:#69efc5;color:#06231e;font-weight:700;padding:5px 15px}
            QPushButton#news-publish:disabled{background:#193e3a;color:#83a39c;border-color:#264c46}
            QWidget[newsRecord="true"]{background:#061a21;border-bottom:1px solid #173740}
            QWidget[newsLive="true"]{background:#0a2527;border-left:3px solid #69efc5}
            QPushButton[newsLink="true"]{color:#ffd695;background:transparent;border:0;text-decoration:underline}
            QPushButton[newsFilter="true"]{background:#04161d;border-color:#244950;border-radius:4px;padding:5px 9px}
            QPushButton[newsFilter="true"]:checked{background:#10383f;color:#69efc5}
            QPushButton[newsAction="true"]{background:transparent;border:0;padding:3px;color:#8ce4d5}
            QPushButton[newsAction="true"]:hover{background:#12333d}
            QPushButton[newsDanger="true"]{color:#ffadb5}
            QPushButton[newsAction="true"]:disabled{color:#8199a0;background:transparent}
            QWidget#pgn-social-news QComboBox::drop-down{background:#08242d;border:0;border-left:1px solid #286672;width:25px;border-top-right-radius:7px;border-bottom-right-radius:7px}
            QWidget#pgn-social-news QComboBox::down-arrow{image:none;width:11px;height:7px}
            QWidget#pgn-social-news QComboBox QAbstractItemView{background:#061a22;color:#e8fffb;selection-background-color:#0d4948}
            QPushButton#news-row-link{text-align:left;color:#9ed4f3;background:transparent;border:0;padding:3px 0}
            QPushButton#news-row-link:hover{text-decoration:underline}
            QScrollBar#news-scroll-bar:horizontal{background:#03151c;height:9px}
            QScrollBar#news-scroll-bar::handle:horizontal{background:#326671;border-radius:4px;min-width:18px}
            QScrollBar#news-scroll-bar::add-line:horizontal,QScrollBar#news-scroll-bar::sub-line:horizontal{width:0}
            QScrollBar#news-scroll-bar::add-page:horizontal,QScrollBar#news-scroll-bar::sub-page:horizontal{background:transparent}
        )");
        outer_ = new QVBoxLayout(this);
        offline_=new QWidget;offline_->setObjectName("news-offline");outer_->addWidget(offline_);
        auto* offlineLayout=new QHBoxLayout(offline_);offlineLayout->setContentsMargins(11,4,11,4);
        offlineText_=label({});offlineText_->setWordWrap(true);offlineLayout->addWidget(offlineText_,1);
        auto* reconnect=button("Reconnect","news-reconnect");offlineLayout->addWidget(reconnect);
        connect(reconnect,&QPushButton::clicked,this,[this]{refreshHistory();});
        auto* editor = panel(outer_);
        editorBar_ = header(editor, "New announcement", &heading_);
        editorBar_->insertWidget(0,glyph(SocialGlyph::Pencil,QColor("#69efc5"),19));
        draftStatus_ = label({}); draftStatus_->setProperty("newsMuted", true);editorBar_->setStretch(0,0);
        heading_->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Preferred);editorBar_->setStretch(1,0);
        editorBar_->addSpacing(4);editorBar_->addWidget(draftStatus_);editorBar_->addStretch(1);
        editorBody_ = new QVBoxLayout; editor->addLayout(editorBody_);
        auto* write=label("Write your announcement");write->setProperty("newsCaption",true);editorBody_->addWidget(write);

        auto* banner = new QFrame; banner->setObjectName("news-preview");
        auto* preview = new QHBoxLayout(banner); preview->setContentsMargins(14,7,14,7); preview->setSpacing(10);
        auto* brand=label("◁  Announcement");brand->setObjectName("news-brand");brand->setFixedWidth(134);preview->addWidget(brand);
        text_ = new QTextEdit; text_->setObjectName("news-text"); text_->setAccessibleName("Announcement text");
        text_->setAcceptRichText(false); text_->setTabChangesFocus(true);text_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        text_->setPlaceholderText("Write an announcement…");text_->document()->setDocumentMargin(3);preview->addWidget(text_,1);
        auto* pen=glyph(SocialGlyph::Pencil,QColor("#ffca81"),15);pen->setParent(text_);
        pen->setAttribute(Qt::WA_TransparentForMouseEvents);pen->move(9,8);pen->show();pen->raise();
        bannerLink_=button({},"news-preview-link");bannerLink_->setProperty("newsLink",true);preview->addWidget(bannerLink_);
        signature_=label({});signature_->setMinimumWidth(112);signature_->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        signature_->setStyleSheet("color:#d4ad76");preview->addWidget(signature_);
        editorBody_->addWidget(banner);
        auto* details = new QHBoxLayout;
        auto* visible=label("Everyone sees this banner at the top of Home.");visible->setProperty("newsMuted",true);details->addWidget(visible,1);
        count_=label({});count_->setObjectName("news-count");details->addWidget(count_);editorBody_->addLayout(details);

        form_=new QGridLayout;form_->setVerticalSpacing(5);editorBody_->addLayout(form_);
        linkField_=field("Link for readers · Optional",link_=new Choice);link_->setObjectName("news-link");
        link_->addItem("No link");for(const auto& page:social::news::pages)link_->addItem(page);
        link_->addItems({"Ticket","Block"});
        number_=new QLineEdit;number_->setObjectName("news-destination");
        static_cast<QVBoxLayout*>(linkField_->layout())->addWidget(number_);
        startField_=field("Starts",startMode_=new Choice);startMode_->addItems({"Now","Pick a date"});
        starts_=dateEdit("news-start");static_cast<QVBoxLayout*>(startField_->layout())->addWidget(starts_);
        endField_=field("Stays for",endMode_=new Choice);
        endMode_->addItems({"1 day","3 days","1 week","2 weeks","1 month (30 days)","Pick a date"});
        endMode_->setCurrentIndex(2);ends_=dateEdit("news-end");static_cast<QVBoxLayout*>(endField_->layout())->addWidget(ends_);
        reset_=button("Clear","news-clear");reset_->setProperty("newsAction",true);publish_=button("Publish","news-publish");
        publish_->setIcon(SocialIcon(SocialGlyph::Send,QColor("#06231e")));publish_->setIconSize({14,14});
        explanation_=label({});explanation_->setWordWrap(true);explanation_->setProperty("newsMuted",true);
        timing_=label({});timing_->setObjectName("news-timing");
        key_=label("Ctrl + Enter");key_->setProperty("newsMuted",true);key_->setAlignment(Qt::AlignRight);
        actionStatus_=label({});actionStatus_->setWordWrap(true);editorBody_->addWidget(actionStatus_);actionStatus_->hide();
        confirmBox_=new QWidget;auto* confirm=new QHBoxLayout(confirmBox_);confirm->setContentsMargins(0,0,0,0);
        confirmText_=label({});confirm->addWidget(confirmText_,1);
        auto* cancel=button("Cancel","news-cancel-publication");confirm->addWidget(cancel);
        confirmPublish_=button("Confirm","news-confirm-publication");confirm->addWidget(confirmPublish_);
        editorBody_->addWidget(confirmBox_);confirmBox_->hide();
        recover_=button("Restore draft","news-restore-draft");editorBody_->addWidget(recover_,0,Qt::AlignLeft);recover_->hide();

        auto* history=panel(outer_,1);historyBar_=header(history,"History");
        historyBar_->insertWidget(0,glyph(SocialGlyph::Refresh,QColor("#69efc5"),19));historyBar_->setStretch(1,0);
        historyCount_=label({});historyCount_->setObjectName("news-history-count");historyBar_->addWidget(historyCount_,0,Qt::AlignVCenter);
        filters_=new QButtonGroup(this);auto* segments=new QHBoxLayout;segments->setSpacing(1);int id=0;
        for(const auto& name:{"All","Live","Scheduled","Past"}){
            auto* tab=button(name,"news-filter");tab->setProperty("newsFilter",true);tab->setCheckable(true);
            filters_->addButton(tab,id);tab->setChecked(id==0);segments->addWidget(tab);++id;
        }
        historyBar_->addSpacing(10);historyBar_->addLayout(segments);historyBar_->addStretch(1);
        search_=new QLineEdit;search_->setObjectName("news-search");search_->setPlaceholderText("Search history");search_->setMaximumWidth(215);
        search_->addAction(SocialIcon(SocialGlyph::Search,QColor("#6b9b9e")),QLineEdit::LeadingPosition);historyBar_->addWidget(search_);
        refresh_=button("Refresh","news-refresh");dressRefreshButton(refresh_);historyBar_->addWidget(refresh_);
        historyBody_=new QVBoxLayout;history->addLayout(historyBody_,1);
        scroll_=new QScrollArea;scroll_->setWidgetResizable(true);scroll_->setFrameShape(QFrame::NoFrame);historyBody_->addWidget(scroll_,1);
        scroll_->horizontalScrollBar()->setObjectName("news-scroll-bar");
        table_=new QWidget;table_->setMinimumWidth(944);table_->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        records_=new QVBoxLayout(table_);records_->setContentsMargins(0,0,0,0);records_->setSpacing(0);
        scroll_->setWidget(table_);
        auto* footer=new QHBoxLayout;footer->setContentsMargins(14,2,14,4);
        total_=label({});total_->setObjectName("news-total");footer->addWidget(total_,1);
        auto* timezone=label("Local time · "+QString::fromUtf8(QTimeZone::systemTimeZoneId()));
        timezone->setProperty("newsMuted",true);footer->addWidget(timezone);
        more_=button("Show more","news-more");footer->addWidget(more_);historyBody_->addLayout(footer);

        saveLater_.setSingleShot(true);saveLater_.setInterval(250);
        connect(&saveLater_,&QTimer::timeout,this,[this]{save();});
        connect(text_,&QTextEdit::textChanged,this,[this]{changed();});
        connect(number_,&QLineEdit::textChanged,this,[this]{changed();});
        for(auto* choice:{link_,startMode_,endMode_})connect(choice,&QComboBox::currentIndexChanged,this,[this]{changed();});
        for(auto* date:{starts_,ends_})connect(date,&QDateTimeEdit::dateTimeChanged,this,[this]{changed();});
        connect(bannerLink_,&QPushButton::clicked,this,[this]{open(draftLink());});
        connect(reset_,&QPushButton::clicked,this,[this]{if(!editing_.id.isEmpty())cancelEdit();else{loadForm({});draftId_.clear();}changed();text_->setFocus();});
        connect(publish_,&QPushButton::clicked,this,[this]{review();});
        connect(cancel,&QPushButton::clicked,this,[this]{dismiss();publish_->setFocus();});
        connect(confirmPublish_,&QPushButton::clicked,this,[this]{confirmWrite();});
        connect(recover_,&QPushButton::clicked,this,[this]{const auto former=recovery_;recovery_=formValue();loadForm(former);changed();text_->setFocus();});
        connect(filters_,&QButtonGroup::idClicked,this,[this]{limit_=25;redraw();});
        connect(search_,&QLineEdit::textChanged,this,[this]{limit_=25;redraw();});
        connect(more_,&QPushButton::clicked,this,[this]{limit_+=25;redraw();});
        new LoadingOutline(refresh_,[this]{return elapsed_.isValid()?QString("Reading News…"):QString{};});
        connect(refresh_,&QPushButton::clicked,this,[this]{refreshHistory();});
        auto* shortcut=new QShortcut(QKeySequence(Qt::CTRL|Qt::Key_Return),this);shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut,&QShortcut::activated,this,[this]{if(confirmBox_->isVisible())confirmWrite();else review();});
        auto* tick=new QTimer(this);connect(tick,&QTimer::timeout,this,[this]{if(isVisible())refreshFromService();});tick->start(1000);
        loadForm({});arrange();redraw();
    }

    ~SocialNewsWidget() override { if(saveLater_.isActive())save(); }
    std::function<void()> accessChanged;
    bool canSee() const { return view_.rank>0; }
    QSize minimumSizeHint() const override { return {0,0}; }
    void focusEditor(){text_->setFocus();}
    void setIdentity(social::Identity identity){
        if(identity==identity_)return;
        if(saveLater_.isActive())save();
        saveLater_.stop();identity_=std::move(identity);editing_={};pending_={};backup_={};recovery_={};view_={};
        sending_=preserveFile_=false;elapsed_.invalidate();draftId_.clear();notice({});dismiss();loadForm({});
        if(identity_.valid()){
            QFile file(path());
            if(file.exists()){
                const auto doc=file.open(QIODevice::ReadOnly)?QJsonDocument::fromJson(file.readAll()):QJsonDocument{};
                const auto data=doc.object();
                if(data.value("v")==1){loadForm(data.value("draft").toObject());recovery_=data.value("recovery").toObject();
                    draftId_=data.value("id").toString();if(!social::news::idValid(draftId_))draftId_.clear();}
                else{preserveFile_=true;notice("The News draft file could not be opened.",true);}
            }
        }
        refreshFromService();if(accessChanged)accessChanged();redraw();
    }
    void refreshFromService(){
        const auto next=services_.readNews?services_.readNews(identity_):social::news::View{};
        const bool access=next.rank!=view_.rank;
        const auto states=stateKeys(next.rows);
        const bool redrawNeeded=next.rows!=view_.rows||next.writable!=view_.writable||access||states!=states_;
        view_=next;states_=states;
        if(!view_.writable)dismiss();
        if(!pending_.id.isEmpty()&&!stillEditable(pending_,pendingAction_))pending_={};
        if(!editing_.id.isEmpty()&&!stillEditable(editing_,Action::Edit)&&!sending_){
            recovery_=formValue();loadForm(backup_);editing_={};backup_={};changed();
            notice("The edit was kept as a draft. The announcement changed or writing is unavailable.",true);
        }
        updateForm();if(redrawNeeded)redraw();
        if(access&&accessChanged)accessChanged();
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);arrange();updateForm();
        if(event->oldSize().width()!=event->size().width()&&pending_.id.isEmpty())redraw();
    }

private:
    static qint64 now(){return QDateTime::currentMSecsSinceEpoch();}
    static QString full(qint64 value){return QDateTime::fromMSecsSinceEpoch(value).toString("ddd, d MMM yyyy · HH:mm");}
    static QString utc(qint64 value){return QDateTime::fromMSecsSinceEpoch(value,QTimeZone::utc()).toString(Qt::ISODate);}
    static QString state(const Row& row,qint64 at){return row.removed?"Removed":row.content.end<=at?"Ended":row.content.start>at?"Scheduled":"Live";}
    static QStringList stateKeys(const QVector<Row>& rows){QStringList keys;const auto at=now();for(const auto& row:rows)keys<<state(row,at);return keys;}
    static QString plainTip(const QString& text){return "<qt>"+text.toHtmlEscaped().replace(u'\n',"<br>")+"</qt>";}
    static QLabel* label(const QString& text){auto* out=new QLabel(text);out->setTextFormat(Qt::PlainText);return out;}
    static QLabel* glyph(SocialGlyph icon,const QColor& color,int size){
        auto* out=label({});out->setFixedSize(size,size);out->setPixmap(SocialIcon(icon,color).pixmap(size,size));return out;
    }
    static QPushButton* button(const QString& title,const char* name){auto* out=new QPushButton(title);out->setObjectName(name);out->setCursor(Qt::PointingHandCursor);return out;}
    static QDateTimeEdit* dateEdit(const char* name){auto* out=new QDateTimeEdit;out->setObjectName(name);out->setDisplayFormat("dd MMM yyyy HH:mm");out->setCalendarPopup(true);return out;}
    static QVBoxLayout* panel(QVBoxLayout* outer,int stretch=0){auto* panel=new QFrame;panel->setProperty("newsPanel",true);outer->addWidget(panel,stretch);auto* inner=new QVBoxLayout(panel);inner->setContentsMargins(1,1,1,1);inner->setSpacing(0);return inner;}
    static QHBoxLayout* header(QVBoxLayout* panel,const QString& name,QLabel** title=nullptr){
        auto* bar=new QWidget;bar->setProperty("newsHeader",true);panel->addWidget(bar);auto* layout=new QHBoxLayout(bar);
        auto* heading=label(name);heading->setProperty("newsHeading",true);if(title)*title=heading;layout->addWidget(heading,1);return layout;
    }
    static QWidget* field(const QString& name,QWidget* control){auto* field=new QWidget;field->setProperty("newsField",true);auto* layout=new QVBoxLayout(field);
        layout->setContentsMargins(0,0,0,0);layout->setSpacing(3);auto* title=label(name);title->setProperty("newsCaption",true);layout->addWidget(title);layout->addWidget(control);return field;}
    QString path()const{return store_.path(identity_)+".news";}
    void arrange(){
        const auto w=width();const auto inset=qBound(14,qRound(w*.0145),23);const auto margin=qBound(10,qRound(w*.0097),15);
        outer_->setContentsMargins(margin,margin,margin,margin);outer_->setSpacing(qBound(8,qRound(w*.0084),13));
        const auto h=window()->height();const int headerHeight=h<=870?45:qBound(48,qRound(h*.061),63);
        for(auto* bar:{editorBar_,historyBar_}){bar->setContentsMargins(inset,4,inset,4);bar->parentWidget()->setFixedHeight(headerHeight);}
        editorBody_->setContentsMargins(inset,w<=990?11:16,inset,10);editorBody_->setSpacing(w<=990?8:11);
        historyBody_->setContentsMargins(0,0,0,0);historyBody_->setSpacing(4);
        const bool compact=w<=990;
        const QList<QWidget*> controls{linkField_,startField_,endField_,reset_,publish_,explanation_,timing_,key_};
        for(auto* widget:controls)form_->removeWidget(widget);
        if(compact)form_->addWidget(linkField_,0,0,1,4);else form_->addWidget(linkField_,0,0,Qt::AlignTop);
        const int row=compact?1:0,col=compact?0:1;
        form_->addWidget(startField_,row,col,Qt::AlignTop);form_->addWidget(endField_,row,col+1,Qt::AlignTop);
        form_->addWidget(reset_,row,col+2,Qt::AlignBottom);form_->addWidget(publish_,row,col+3,Qt::AlignBottom);
        form_->setColumnStretch(0,1);form_->setColumnStretch(1,1);form_->setColumnStretch(2,compact?0:1);
        form_->setHorizontalSpacing(compact?10:qBound(10,qRound(w*.0125),19));
        form_->addWidget(explanation_,row+1,0,1,compact?4:1);
        form_->addWidget(timing_,row+(compact?2:1),col,1,2);
        form_->addWidget(key_,row+(compact?2:1),col+2,1,2);
        reset_->setFixedHeight(35);publish_->setFixedHeight(35);publish_->setMinimumWidth(w<=1210?103:128);
        draftStatus_->setVisible(!compact);
    }
    Link draftLink()const{
        const int index=link_->currentIndex();
        if(index<=0)return {};
        if(index<=social::news::pages.size())return {"page",link_->currentText()};
        return {link_->currentText().toLower(),number_->text().trimmed()};
    }
    Content content(qint64 at)const{
        const auto start=startMode_->currentIndex()?starts_->dateTime().toMSecsSinceEpoch():at;
        const int days[]={1,3,7,14,30};const int span=endMode_->currentIndex();
        return {text_->toPlainText(),draftLink(),start,span==5?ends_->dateTime().toMSecsSinceEpoch():start+days[qBound(0,span,4)]*social::news::day};
    }
    QJsonObject formValue()const{return {{"text",text_->toPlainText()},{"link",link_->currentIndex()},{"target",number_->text()},
        {"when",startMode_->currentIndex()},{"start",starts_->dateTime().toMSecsSinceEpoch()},
        {"duration",endMode_->currentIndex()},{"end",ends_->dateTime().toMSecsSinceEpoch()}};}
    static bool hasDraft(const QJsonObject& value){return !value.value("text").toString().isEmpty()||value.value("link").toInt()||value.value("when").toInt()||value.value("duration").toInt(2)!=2;}
    void loadForm(const QJsonObject& value){
        loading_=true;
        text_->setPlainText(value.value("text").toString());link_->setCurrentIndex(qBound(0,value.value("link").toInt(),link_->count()-1));
        number_->setText(value.value("target").toString());startMode_->setCurrentIndex(qBound(0,value.value("when").toInt(),1));
        starts_->setDateTime(QDateTime::fromMSecsSinceEpoch(value.value("start").toInteger(now()+social::news::day)));
        endMode_->setCurrentIndex(qBound(0,value.value("duration").toInt(2),5));
        ends_->setDateTime(QDateTime::fromMSecsSinceEpoch(value.value("end").toInteger(now()+7*social::news::day)));
        loading_=false;updateForm();
    }
    void fromRow(const Row& row,bool edit){
        const auto& c=row.content;int link=0;
        if(c.link.kind=="page")link=social::news::pages.indexOf(c.link.value)+1;
        if(c.link.kind=="ticket")link=link_->count()-2;if(c.link.kind=="block")link=link_->count()-1;
        loadForm({{"text",c.text},{"link",link},{"target",c.link.value},{"when",edit?1:0},{"start",c.start},
                  {"duration",edit?5:2},{"end",c.end}});text_->moveCursor(QTextCursor::Start);text_->setFocus();changed();
    }
    void save(){
        if(!identity_.valid()||preserveFile_)return;
        const auto active=formValue();const bool edit=!editing_.id.isEmpty();
        const auto bytes=QJsonDocument(QJsonObject{{"v",1},{"id",draftId_},{"draft",edit?backup_:active},{"recovery",edit?active:recovery_}}).toJson(QJsonDocument::Compact);
        const auto target=path();QSaveFile file(target);
        if(!QDir().mkpath(QFileInfo(target).absolutePath())||!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())
            notice("The News draft could not be saved.",true);
    }
    void changed(){if(loading_)return;if(!sending_&&!noticeError_)notice({});dismiss();updateForm();if(identity_.valid())saveLater_.start();}
    void notice(const QString& message,bool error=false){noticeError_=error;actionStatus_->setText(message);actionStatus_->setStyleSheet(error?"color:#ffb06e":"color:#69efc5");actionStatus_->setVisible(!message.isEmpty());}
    bool mayApply(const Row& row,Action action,qint64 at)const{
        return view_.rank>0&&row.open(at)
            &&(row.author==identity_.subject||(action==Action::Remove&&view_.rank>=qMax(row.rank,row.removalRank)));
    }
    bool stillEditable(const Row& original,Action action)const{
        if(!view_.writable||original.id.isEmpty())return false;
        const auto at=now();for(const auto& row:view_.rows)if(row.id==original.id&&row.author==original.author)
            return row.proof==original.proof&&mayApply(row,action,at);
        return false;
    }
    void updateForm(){
        const auto at=now();const auto draft=content(at);const bool edit=!editing_.id.isEmpty();
        const bool live=edit&&editing_.content.start<=at;
        text_->setReadOnly(sending_);link_->setEnabled(!sending_);number_->setEnabled(!sending_);
        startMode_->setEnabled(!live&&!sending_);starts_->setEnabled(!live&&!sending_);
        endMode_->setEnabled(!sending_);ends_->setEnabled(!sending_);
        starts_->setVisible(startMode_->currentIndex()==1);ends_->setVisible(endMode_->currentIndex()==5);
        const bool numbered=draft.link.kind=="ticket"||draft.link.kind=="block";
        number_->setVisible(numbered);number_->setPlaceholderText(draft.link.kind=="ticket"?"Ticket number":"Block height");
        bannerLink_->setText(draft.link.label());bannerLink_->setVisible(draft.link.valid()&&!draft.link.kind.isEmpty());
        signature_->setText("PGN team · "+QDateTime::fromMSecsSinceEpoch(draft.start).toString("HH:mm"));signature_->setToolTip(utc(draft.start));
        text_->document()->documentLayout()->documentSize();int lines=0;
        for(auto block=text_->document()->begin();block.isValid();block=block.next())lines+=qMax(1,block.layout()->lineCount());
        text_->setFixedHeight(qMax(36,20*qMin(3,lines)+12));
        text_->setVerticalScrollBarPolicy(lines>3?Qt::ScrollBarAsNeeded:Qt::ScrollBarAlwaysOff);
        const auto chars=draft.text.toUcs4().size();const auto extra=chars-social::news::maxText;
        const int extraLines=lines-3;
        const bool tooMuch=extra>0||extraLines>0;
        QStringList limits;
        if(extra>0)limits<<QString("%1 character%2 too many").arg(extra).arg(extra==1?"":"s");
        if(extraLines>0)limits<<QString("%1 line%2 too many").arg(extraLines).arg(extraLines==1?"":"s");
        limits<<QString("%1 / 240").arg(chars);
        if(!tooMuch)limits<<"3 lines at most";
        count_->setText(limits.join(" · "));
        count_->setStyleSheet(tooMuch?"color:#ff9f70":"color:#a7c7c3");
        QString issue;
        if(!live&&startMode_->currentIndex()&&draft.start<=at)issue="Pick a start in the future.";
        else if(draft.end<=draft.start||draft.end<=at)issue="Pick an end after the start.";
        timing_->setText(issue.isEmpty()?(draft.start>at?"Visible from "+full(draft.start):QString("Visible now"))+", until "+full(draft.end):issue);
        timing_->setToolTip(utc(draft.start)+" → "+utc(draft.end));timing_->setStyleSheet(issue.isEmpty()?"color:#94b6b6":"color:#ffb06e");
        offline_->setVisible(view_.rank>0&&!view_.writable);
        offlineText_->setText(view_.reason);
        explanation_->setText(!draft.link.valid()?"Enter a valid "+draft.link.kind+" number.":
            draft.link.kind.isEmpty()?QString{}:"Clicking it opens "+draft.link.label()+".");explanation_->setVisible(!explanation_->text().isEmpty());
        heading_->setText(edit?"Edit announcement":"New announcement");
        draftStatus_->setText(!view_.writable?"Offline draft":edit?QString("Revision %1").arg(editing_.revision+1):hasDraft(formValue())?"Draft · Only you can see it":"");
        reset_->setText(edit?"Cancel":"Clear");reset_->setEnabled(!sending_&&(edit||hasDraft(formValue())));
        publish_->setText(edit?"Update":draft.start>at?"Schedule":"Publish");
        publish_->setEnabled(!sending_&&view_.writable&&!tooMuch&&issue.isEmpty()&&draft.valid());
        recover_->setVisible(!edit&&hasDraft(recovery_));
    }
    void open(const Link& link){if(link.valid()&&!link.kind.isEmpty()&&services_.openNewsLink)services_.openNewsLink(link);}
    void refreshHistory(){
        if(elapsed_.isValid())return;
        if(!services_.refreshNews){refreshFromService();return;}
        elapsed_.start();const QPointer<SocialNewsWidget> weak(this);const auto who=identity_;
        services_.refreshNews(who,[weak,who](QString failure){
            if(!weak||weak->identity_!=who||!weak->elapsed_.isValid())return;
            const auto time=weak->elapsed_.elapsed();weak->elapsed_.invalidate();weak->refreshFromService();
            if(!failure.isEmpty())weak->notice(failure,true);
            else weak->refresh_->setToolTip(QString("News refreshed in %1 ms").arg(time));
        });
    }
    void dismiss(){confirmBox_->hide();approved_={};}
    void review(){
        updateForm();if(!publish_->isEnabled())return;
        const auto at=now();approved_=content(at);approvedStartNow_=startMode_->currentIndex()==0;
        if(!approvedStartNow_&&approved_.start>at)confirmText_->setText("Schedule this announcement on Home?");
        else confirmText_->setText("Show this announcement on Home?");
        confirmBox_->show();confirmPublish_->setFocus();
    }
    void confirmWrite(){
        const auto at=now();updateForm();if(!confirmBox_->isVisible()||!publish_->isEnabled()){dismiss();return;}
        auto draft=content(at);const auto snapshot=content(approvedStartNow_?approved_.start:at);
        if(snapshot!=approved_){dismiss();notice("Draft changed. Review it again.",true);return;}
        if(approvedStartNow_)draft.start=0;
        const auto row=editing_;dismiss();
        if(row.id.isEmpty()&&draftId_.isEmpty()){
            draftId_=QString::fromLatin1(QCryptographicHash::hash(QUuid::createUuid().toRfc4122(),QCryptographicHash::Sha256).toHex());save();
        }
        send({row.id.isEmpty()?Action::Publish:Action::Edit,row.id.isEmpty()?draftId_:row.id,row.proof,draft},[this,row]{
            editing_={};if(row.id.isEmpty())draftId_.clear();loadForm(row.id.isEmpty()?QJsonObject{}:backup_);backup_={};changed();save();
            notice(row.id.isEmpty()?"Announcement published or scheduled.":"Announcement updated.");
            text_->setFocus();
        });
    }
    void send(Request request,std::function<void()> complete){
        if(sending_||!services_.writeNews)return;
        sending_=true;updateForm();redraw();notice("Waiting for the signed announcement…");
        const QPointer<SocialNewsWidget> weak(this);const auto who=identity_;
        services_.writeNews(who,std::move(request),[weak,who,complete=std::move(complete)](QString failure){
            if(!weak||weak->identity_!=who)return;weak->sending_=false;
            if(failure.isEmpty())complete();else weak->notice(failure,true);
            weak->refreshFromService();weak->redraw();
        });
    }
    void cancelEdit(){loadForm(backup_);backup_={};editing_={};redraw();}
    void beginAction(const Row& row,Action action){
        if(!stillEditable(row,action)||!editing_.id.isEmpty()||sending_)return;
        pending_=row;pendingAction_=action;redraw();
        if(auto* focus=findChild<QWidget*>(action==Action::Extend?"news-extend-until":"news-cancel-action"))focus->setFocus();
    }
    void rowAction(QHBoxLayout* line,const Row& row){
        auto* question=label(pendingAction_==Action::Extend?"Extend until":"Remove this announcement from Home?");line->addWidget(question,1);
        QDateTimeEdit* until=nullptr;
        if(pendingAction_==Action::Extend){until=dateEdit("news-extend-until");until->setDateTime(QDateTime::fromMSecsSinceEpoch(row.content.end));line->addWidget(until);}
        auto* cancel=button("Cancel","news-cancel-action");line->addWidget(cancel);
        connect(cancel,&QPushButton::clicked,this,[this]{pending_={};redraw();});
        auto* yes=button(pendingAction_==Action::Extend?"Extend":"Remove","news-confirm-action");line->addWidget(yes);
        if(until){yes->setEnabled(false);connect(until,&QDateTimeEdit::dateTimeChanged,yes,[yes,row](const QDateTime& when){yes->setEnabled(when.toMSecsSinceEpoch()>row.content.end);});}
        connect(yes,&QPushButton::clicked,this,[this,row,until]{
            const auto action=pendingAction_;if(!stillEditable(row,action)){pending_={};redraw();notice("Announcement changed. Review it again.",true);return;}
            auto draft=row.content;if(until)draft.end=until->dateTime().toMSecsSinceEpoch();pending_={};
            send({action,row.id,row.proof,draft},[this,action]{notice(action==Action::Remove?"Removed from Home · History kept":"Announcement extended");});
        });
    }
    void redraw(){
        const auto top=scroll_->verticalScrollBar()->value();
        while(auto* item=records_->takeAt(0)){
            if(auto* widget=item->widget()){widget->hide();widget->setParent(nullptr);widget->deleteLater();}
            delete item;
        }
        const int width=qMax(944,scroll_->viewport()->width());const bool small=this->width()<=1210;
        const auto lineHeight=qBound(41,qRound(window()->height()*.056),59);
        const int inset=qBound(14,qRound(this->width()*.0145),23);
        const int stateWidth=small?105:qBound(114,qRound(width*.09)-7,133);
        const int authorWidth=small?142:qBound(164,qRound(width*.14)-7,215);
        const int dateWidth=small?95:qBound(109,qRound(width*.093)-7,150);
        const int actionWidth=small?174:qBound(225,qRound(width*.18)-7,283);
        const int titleWidth=qMax(100,width-2*inset-6*7-stateWidth-authorWidth-3*dateWidth-actionWidth);
        const auto newLine=[this,inset](bool heading,int height){
            auto* frame=new QWidget;frame->setFixedHeight(height);frame->setProperty(heading?"newsHeader":"newsRecord",true);
            records_->addWidget(frame);
            auto* line=new QHBoxLayout(frame);
            line->setContentsMargins(inset,0,inset,0);line->setSpacing(7);return line;
        };
        const auto cell=[](QHBoxLayout* line,QWidget* widget,int width){widget->setFixedWidth(width);line->addWidget(widget);};
        auto* headings=newLine(true,window()->height()<=870?30:33);
        cell(headings,label("Status"),stateWidth);cell(headings,label("Announcement"),titleWidth);cell(headings,label("Author & role"),authorWidth);
        for(const auto& title:{"Starts","Ends","Link"})cell(headings,label(title),dateWidth);
        auto* actionHeading=label("Actions");actionHeading->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        cell(headings,actionHeading,actionWidth);headings->addStretch();
        const auto wanted=filters_->checkedId();const auto query=search_->text().trimmed();const auto at=now();int matched=0;
        for(const auto& row:view_.rows){
            const auto rowState=state(row,at);
            if((wanted==1&&rowState!="Live")||(wanted==2&&rowState!="Scheduled")||(wanted==3&&row.open(at)))continue;
            if(!query.isEmpty()&&!row.content.text.contains(query,Qt::CaseInsensitive)&&!row.name.contains(query,Qt::CaseInsensitive)
                &&!row.content.link.label().contains(query,Qt::CaseInsensitive))continue;
            if(matched++>=limit_)continue;
            auto* line=newLine(false,lineHeight);line->parentWidget()->setProperty("newsId",row.id);
            if(rowState=="Live")line->parentWidget()->setProperty("newsLive",true);
            auto* stateCell=new QWidget;stateCell->setProperty("newsField",true);
            auto* stateBox=new QHBoxLayout(stateCell);stateBox->setContentsMargins(0,0,0,0);
            auto* status=label(rowState=="Live"?"●  Live":rowState);status->setProperty("newsState",rowState);
            stateBox->addWidget(status,0,Qt::AlignVCenter);stateBox->addStretch(1);cell(line,stateCell,stateWidth);
            auto* title=label(row.content.text);title->setStyleSheet("font-weight:650;color:#effffb");title->setToolTip(plainTip(row.content.text));
            title->setText(title->fontMetrics().elidedText(QString(row.content.text).replace(u'\n',u' '),Qt::ElideRight,titleWidth-2));
            cell(line,title,titleWidth);
            if(row.id==pending_.id&&row.author==pending_.author){rowAction(line,row);continue;}
            auto* author=new QWidget;author->setProperty("newsField",true);auto* authorBox=new QHBoxLayout(author);authorBox->setContentsMargins(0,0,0,0);authorBox->setSpacing(5);
            if(!small){auto* face=new SocialFaceBadge(22,author);face->setSubject(row.author,row.name);authorBox->addWidget(face);}
            auto* role=label(QStringList{"Member","Moderator","Administrator","Owner"}.value(row.rank));
            role->setProperty("newsRole",role->text());
            auto* name=label(row.name);name->setToolTip(plainTip(row.name));
            const int nameWidth=authorWidth-role->fontMetrics().horizontalAdvance(role->text())-(small?24:48);
            name->setText(name->fontMetrics().elidedText(row.name,Qt::ElideRight,qMax(10,nameWidth)));
            authorBox->addWidget(name,0,Qt::AlignVCenter);authorBox->addWidget(role,0,Qt::AlignVCenter);
            authorBox->addStretch(1);cell(line,author,authorWidth);
            for(const auto stamp:{row.content.start,row.content.end}){auto* time=label(QDateTime::fromMSecsSinceEpoch(stamp).toString("d MMM · HH:mm"));time->setToolTip(utc(stamp));cell(line,time,dateWidth);}
            const auto link=row.content.link;
            if(link.kind.isEmpty())cell(line,label("—"),dateWidth);else{
                auto* target=button(link.label(),"news-row-link");target->setToolTip(link.label());
                if(!small){target->setIcon(SocialIcon(SocialGlyph::Link,QColor("#9ed4f3")));target->setIconSize({14,14});}
                cell(line,target,dateWidth);connect(target,&QPushButton::clicked,this,[this,link]{open(link);});}
            auto* controls=new QWidget;controls->setProperty("newsField",true);auto* buttons=new QHBoxLayout(controls);buttons->setSpacing(3);buttons->setContentsMargins(0,0,0,0);buttons->addStretch();
            const bool enabled=view_.writable&&!sending_&&editing_.id.isEmpty()&&pending_.id.isEmpty();
            const auto add=[this,buttons,enabled](const QString& name,const char* id,auto action){
                auto* button=SocialNewsWidget::button(name,id);
                button->setProperty("newsAction",true);
                if(name=="Remove")button->setProperty("newsDanger",true);
                button->setEnabled(enabled);buttons->addWidget(button);connect(button,&QPushButton::clicked,this,action);
            };
            if(mayApply(row,Action::Edit,at)){
                add("Edit","news-edit",[this,row]{backup_=formValue();editing_=row;fromRow(row,true);redraw();});
                add("Extend","news-extend",[this,row]{beginAction(row,Action::Extend);});
            }
            if(mayApply(row,Action::Remove,at))add("Remove","news-remove",[this,row]{beginAction(row,Action::Remove);});
            if(!row.open(at)&&view_.rank)add("Use again","news-reuse",[this,row]{if(hasDraft(formValue()))recovery_=formValue();fromRow(row,false);notice("Copied to a new draft");});
            cell(line,controls,actionWidth);line->addStretch();
        }
        if(!matched){
            auto* empty=label("No announcements yet\nPublished and scheduled announcements will appear here.");
            empty->setAlignment(Qt::AlignCenter);records_->addWidget(empty,1);
        }else records_->addStretch(1);
        records_->activate();table_->setMinimumHeight(records_->minimumSize().height());table_->updateGeometry();
        historyCount_->setText(QString::number(view_.rows.size()));
        total_->setText(QString("Showing %1 of %2 announcements").arg(qMin(matched,limit_)).arg(matched));
        more_->setVisible(matched>limit_);scroll_->verticalScrollBar()->setValue(top);
    }

    const social::DraftStore& store_;
    const social::Services& services_;
    social::Identity identity_;
    social::news::View view_;
    QJsonObject backup_,recovery_;
    Row editing_,pending_;
    QString draftId_;
    Action pendingAction_{};
    Content approved_;
    QStringList states_;
    bool loading_{},sending_{},preserveFile_{},approvedStartNow_{},noticeError_{};
    int limit_{25};
    QTimer saveLater_;
    QElapsedTimer elapsed_;
    QVBoxLayout *outer_{},*editorBody_{},*historyBody_{},*records_{};
    QHBoxLayout *editorBar_{},*historyBar_{};
    QGridLayout* form_{};
    QWidget *linkField_{},*startField_{},*endField_{},*confirmBox_{},*table_{},*offline_{};
    QComboBox *link_{},*startMode_{},*endMode_{};
    QButtonGroup* filters_{};
    QDateTimeEdit *starts_{},*ends_{};
    QLabel *heading_{},*historyCount_{},*draftStatus_{},*signature_{},*timing_{},*count_{},*explanation_{},*key_{},*confirmText_{},*actionStatus_{},*total_{},*offlineText_{};
    QLineEdit *number_{},*search_{};
    QPushButton *bannerLink_{},*reset_{},*publish_{},*confirmPublish_{},*recover_{},*refresh_{},*more_{};
    QTextEdit* text_{};
    QScrollArea* scroll_{};
};

} // namespace pgn::ui
