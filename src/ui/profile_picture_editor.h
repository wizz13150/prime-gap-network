#pragma once
#include "ui/slider_style.h"
#include "social/social_faces.h"
#include "ui/social_face_cache.h"
#include "ui/social_presentation.h"
#include <QApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineF>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QThreadPool>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <cmath>

namespace pgn::ui {
using PublishProfilePicture = std::function<void(QByteArray, bool, std::function<void(bool, QString)>)>;

class ProfileCropCanvas final : public QWidget {
public:
    static constexpr int MaxZoom = 400;
    std::function<void()> changed;
    std::function<void(QString)> dropped;
    std::function<QString()> name;

    explicit ProfileCropCanvas(QWidget* parent) : QWidget(parent) {
        setAcceptDrops(true);
        setFocusPolicy(Qt::StrongFocus);
        setFixedHeight(184);
        setAccessibleName("Adjust profile picture");
        setAccessibleDescription("Drag or use the arrow keys to position the image. Use plus or minus to zoom.");
    }
    void setImage(QImage image) {
        image_=std::move(image);
        dragging_=false;
        setCursor(image_.isNull()?Qt::ArrowCursor:Qt::OpenHandCursor);
        reset();
    }
    const QImage& image() const { return image_; }
    int zoom() const { return zoom_; }
    void reset() {
        center_=QPointF(image_.width()/2.,image_.height()/2.);
        zoom_=100;
        reposition();
    }
    void setZoom(int value) {
        value=qBound(100,value,MaxZoom);
        if(image_.isNull()||value==zoom_)return;
        zoom_=value;
        reposition();
    }
    QRectF sourceRect() const {
        if(image_.isNull())return {};
        const qreal size=qMin(image_.width(),image_.height())*100./zoom_;
        return {center_-QPointF(size/2,size/2),QSizeF(size,size)};
    }
    void paintPreview(QPainter& painter, const QRectF& disc) const {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        QPainterPath clip;
        clip.addEllipse(disc);
        painter.setClipPath(clip,Qt::IntersectClip);
        painter.fillPath(clip,QColor("#061b22"));
        if(!image_.isNull())painter.drawImage(disc,image_,sourceRect());
        else{
            const auto title=name?name():QString{};
            painter.setBrush(SocialAvatarColor(title));
            painter.setPen(Qt::NoPen);
            painter.drawEllipse(disc);
            QFont font=painter.font();
            font.setPixelSize(qMax(9,qRound(disc.width()*.34)));
            font.setWeight(QFont::DemiBold);
            painter.setFont(font);
            painter.setPen(QColor("#143639"));
            painter.drawText(disc,Qt::AlignCenter,SocialAvatarInitials({},title));
        }
        painter.restore();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF bounds=QRectF(rect()).adjusted(1,1,-1,-1);
        const auto disc=guide();
        painter.fillRect(bounds,QColor("#061b22"));
        if(image_.isNull())paintPreview(painter,disc);
        else{
            const auto crop=sourceRect();
            const auto scale=disc.width()/crop.width();
            const QRectF placed(disc.topLeft()-crop.topLeft()*scale,QSizeF(image_.size())*scale);
            painter.save();
            painter.setClipRect(bounds);
            painter.drawImage(placed,image_);
            QPainterPath shade;
            shade.setFillRule(Qt::OddEvenFill);
            shade.addRect(bounds);
            shade.addEllipse(disc);
            painter.fillPath(shade,QColor(0,0,0,166));
            painter.restore();
        }
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor("#e8faf6"),1.5));
        painter.drawEllipse(disc);
        painter.setPen(QPen(QColor(hasFocus()?"#69efc5":"#2f5560"),hasFocus()?2:1));
        painter.drawRoundedRect(bounds,7,7);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if(event->button()!=Qt::LeftButton||image_.isNull())return QWidget::mousePressEvent(event);
        setFocus(Qt::MouseFocusReason);
        dragging_=true;
        last_=event->position();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if(!dragging_||!(event->buttons()&Qt::LeftButton))return QWidget::mouseMoveEvent(event);
        const auto delta=event->position()-last_;
        last_=event->position();
        pan(delta);
        event->accept();
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if(event->button()!=Qt::LeftButton||!dragging_)return QWidget::mouseReleaseEvent(event);
        dragging_=false;
        setCursor(Qt::OpenHandCursor);
        event->accept();
    }
    void wheelEvent(QWheelEvent* event) override {
        if(image_.isNull()||!event->angleDelta().y())return QWidget::wheelEvent(event);
        setZoom(qRound(zoom_*std::pow(1.15,event->angleDelta().y()/120.)));
        event->accept();
    }
    void keyPressEvent(QKeyEvent* event) override {
        if(image_.isNull())return QWidget::keyPressEvent(event);
        const int distance=event->modifiers()&Qt::ShiftModifier?16:4;
        switch(event->key()){
        case Qt::Key_Left: pan({qreal(-distance),0});break;
        case Qt::Key_Right: pan({qreal(distance),0});break;
        case Qt::Key_Up: pan({0,qreal(-distance)});break;
        case Qt::Key_Down: pan({0,qreal(distance)});break;
        case Qt::Key_Plus:
        case Qt::Key_Equal: setZoom(zoom_+15);break;
        case Qt::Key_Minus:setZoom(zoom_-15);break;
        case Qt::Key_Home:reset();break;
        default:return QWidget::keyPressEvent(event);
        }
        event->accept();
    }
    void dragEnterEvent(QDragEnterEvent* event) override {
        if(event->possibleActions().testFlag(Qt::CopyAction)&&!localFile(event->mimeData()).isEmpty()){
            event->setDropAction(Qt::CopyAction);
            event->accept();
        }
    }
    void dragMoveEvent(QDragMoveEvent* event) override {
        if(event->possibleActions().testFlag(Qt::CopyAction)&&overGuide(event->position())){
            event->setDropAction(Qt::CopyAction);
            event->accept();
        }else event->ignore();
    }
    void dropEvent(QDropEvent* event) override {
        const auto file=localFile(event->mimeData());
        if(!dropped||file.isEmpty()||!overGuide(event->position())||!event->possibleActions().testFlag(Qt::CopyAction))return;
        event->setDropAction(Qt::CopyAction);
        event->accept();
        dropped(file);
    }

private:
    QRectF guide() const {
        const qreal size=qMax(1,qMin(width(),height())-28);
        return {(width()-size)/2,(height()-size)/2,size,size};
    }
    bool overGuide(QPointF at) const {return QLineF(guide().center(),at).length()<=guide().width()/2;}
    static QString localFile(const QMimeData* mime) {
        const auto urls=mime->urls();
        return urls.size()==1&&urls.front().isLocalFile()&&urls.front().host().isEmpty()?urls.front().toLocalFile():QString{};
    }
    void pan(QPointF delta) {
        center_-=delta*(sourceRect().width()/guide().width());
        reposition();
    }
    void reposition() {
        if(!image_.isNull()){
            const auto half=sourceRect().width()/2;
            center_.setX(qBound(half,center_.x(),image_.width()-half));
            center_.setY(qBound(half,center_.y(),image_.height()-half));
        }
        update();
        if(changed)changed();
    }
    QImage image_;
    QPointF center_,last_;
    int zoom_=100;
    bool dragging_{};
};

class ProfileCropPreview final : public QWidget {
public:
    ProfileCropPreview(const ProfileCropCanvas* canvas,int side,QWidget* parent)
        :QWidget(parent),canvas_(canvas),side_(side){
        setFixedSize(side,side);
        setObjectName("pgn-profile-picture-preview");
        setAccessibleName(QString("Preview at %1 pixels").arg(side));
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        canvas_->paintPreview(painter,QRectF(0,0,side_,side_));
    }
private:
    const ProfileCropCanvas* canvas_;
    int side_;
};

class ProfilePictureEditor final : public QWidget {
public:
    std::function<void()> back;

    explicit ProfilePictureEditor(PublishProfilePicture publish,std::function<QString()> name,QWidget* parent)
        :QWidget(parent),publish_(std::move(publish)){
        setObjectName("pgn-profile-picture-editor");
        setAttribute(Qt::WA_StyledBackground);
        auto* layout=new QVBoxLayout(this);
        layout->setContentsMargins(16,12,16,14);
        layout->setSpacing(8);
        auto* header=new QHBoxLayout;
        back_=new QPushButton("Back",this);
        back_->setObjectName("pgn-profile-picture-back");
        auto* title=new QLabel("Profile picture",this);
        title->setProperty("profilePictureTitle",true);
        header->addWidget(back_);
        header->addWidget(title,1);
        layout->addLayout(header);

        stack_=new QStackedWidget(this);
        stack_->setObjectName("pgn-profile-picture-content");
        stack_->setMinimumSize(0,0);
        layout->addWidget(stack_);
        page_=new QWidget(stack_);
        page_->setObjectName("pgn-profile-picture-adjust");
        stack_->addWidget(page_);
        auto* adjust=new QVBoxLayout(page_);
        adjust->setContentsMargins(0,0,0,0);
        adjust->setSpacing(8);
        canvas_=new ProfileCropCanvas(page_);
        canvas_->setObjectName("pgn-profile-picture-canvas");
        canvas_->name=std::move(name);
        adjust->addWidget(canvas_);
        canvas_->dropped=[this](QString file){importFile(file);};

        auto* zoomRow=new QHBoxLayout;
        auto* zoomLabel=new QLabel("Zoom",page_);
        zoom_=new QSlider(Qt::Horizontal,page_);
        zoom_->setObjectName("pgn-profile-picture-zoom");
        zoom_->setStyleSheet(sliderStyle());
        zoom_->setAccessibleName("Zoom");
        zoom_->setRange(100,ProfileCropCanvas::MaxZoom);
        zoom_->setSingleStep(5);
        zoom_->setPageStep(25);
        auto* center=new QPushButton("Reset",page_);
        center->setAccessibleDescription("Center the picture and reset zoom");
        zoomRow->addWidget(zoomLabel);
        zoomRow->addWidget(zoom_,1);
        zoomRow->addWidget(center);
        adjust->addLayout(zoomRow);
        connect(zoom_,&QSlider::valueChanged,canvas_,&ProfileCropCanvas::setZoom);
        connect(center,&QPushButton::clicked,canvas_,&ProfileCropCanvas::reset);
        center_=center;
        auto* previews=new QHBoxLayout;
        previews->addStretch();
        for(const int size:{20,32,80}){
            auto* preview=new ProfileCropPreview(canvas_,size,page_);
            previews_.append(preview);
            previews->addWidget(preview,0,Qt::AlignBottom);
        }
        previews->addStretch();
        adjust->addLayout(previews);

        status_=new QLabel(page_);
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);

        adjust->addWidget(status_);
        auto* actions=new QHBoxLayout;
        choose_=new QPushButton("Choose image",page_);
        remove_=new QPushButton("Remove",page_);
        cancel_=new QPushButton("Cancel",page_);
        apply_=new QPushButton("Apply",page_);
        apply_->setObjectName("pgn-profile-picture-apply");
        apply_->setProperty("profilePicturePrimary",true);
        actions->addWidget(choose_);
        actions->addWidget(remove_);
        actions->addStretch();
        actions->addWidget(cancel_);
        actions->addWidget(apply_);
        adjust->addLayout(actions);
        adjust->addStretch();

        connect(back_,&QPushButton::clicked,this,[this]{goBack();});
        connect(choose_,&QPushButton::clicked,this,[this]{browse();});
        connect(remove_,&QPushButton::clicked,this,[this]{
            if(!confirming_){confirming_=true;status_->setText("Remove your profile picture?");refresh();return;}
            submit({},true);
        });
        connect(cancel_,&QPushButton::clicked,this,[this]{goBack();});
        connect(apply_,&QPushButton::clicked,this,[this]{
            if(!dirty()||pending_)return;
            QString error;
            const auto jpeg=social::faces::encodeCrop(canvas_->image(),canvas_->sourceRect(),&error);
            if(jpeg.isEmpty())status_->setText(error);
            else submit(jpeg,false);
        });
        canvas_->changed=[this]{refresh();};
    }

    void openCurrent(){
        clear();
        canvas_->setImage(SocialFaces::shared().image(SocialFaces::shared().self()));
        hadPicture_=!canvas_->image().isNull();
        original_=canvas_->sourceRect();
        status_->setText(hadPicture_?"Drag the picture or use the arrow keys.":"Choose an image or drop one on the circle.");
        refresh();
    }
    void clear(){
        ++generation_;
        pending_=imported_=confirming_=hadPicture_=false;
        original_={};
        if(chooser_)stack_->setCurrentWidget(page_);
        canvas_->setImage({});
    }
    int panelHeight(){
        ensurePolished();
        status_->ensurePolished();
        status_->setMinimumHeight(3*status_->fontMetrics().lineSpacing());
        const auto margins=layout()->contentsMargins();
        const int adjustHeight=page_->layout()->sizeHint().height();
        return margins.top()+back_->sizeHint().height()+layout()->spacing()+adjustHeight+margins.bottom();
    }
    void focusEditor(){back_->setFocus(Qt::OtherFocusReason);}
    void goBack(){
        if(stack_->currentWidget()!=page_){stack_->setCurrentWidget(page_);choose_->setFocus();return;}
        if(confirming_){confirming_=false;status_->clear();refresh();return;}
        if(back)back();
    }

    void importFile(const QString& path){
        if(pending_||path.isEmpty())return;
        const QPointer<ProfilePictureEditor> weak(this);
        const auto turn=++generation_;
        pending_=true;
        confirming_=false;
        status_->setText("Opening picture…");
        refresh();
        QThreadPool::globalInstance()->start([weak,path,turn]{
            QString error;
            auto image=social::faces::readSource(path,&error);
            QMetaObject::invokeMethod(qApp,[weak,turn,image=std::move(image),error]{
                if(!weak||weak->generation_!=turn)return;
                weak->pending_=false;
                if(image.isNull())weak->status_->setText(error);
                else{
                    weak->imported_=true;
                    weak->canvas_->setImage(image);
                    weak->canvas_->setFocus(Qt::OtherFocusReason);
                    weak->status_->setText("Drag the picture or use the arrow keys. Animated images use the first frame.");
                }
                weak->refresh();
            },Qt::QueuedConnection);
        });
    }

private:
    bool dirty() const {
        return !canvas_->image().isNull()&&(imported_||canvas_->sourceRect()!=original_);
    }
    void refresh(){
        QSignalBlocker signal(zoom_);
        zoom_->setValue(canvas_->zoom());
        zoom_->setEnabled(!pending_&&!confirming_&&!canvas_->image().isNull());
        center_->setEnabled(zoom_->isEnabled());
        canvas_->setEnabled(!pending_&&!confirming_);
        choose_->setEnabled(!pending_);
        choose_->setText(confirming_?"Cancel":canvas_->image().isNull()?"Choose image":"Change");
        remove_->setVisible(hadPicture_);
        remove_->setEnabled(!pending_);
        remove_->setText(confirming_?"Confirm removal":"Remove");
        apply_->setVisible(!confirming_&&dirty());
        apply_->setEnabled(!pending_&&dirty());
        cancel_->setVisible(!confirming_&&dirty());
        for(auto* preview:previews_)preview->update();
    }
    void browse(){
        if(confirming_){confirming_=false;status_->clear();refresh();return;}
        if(!chooser_){
            chooser_=new QFileDialog(stack_,"Choose image",QStandardPaths::writableLocation(QStandardPaths::PicturesLocation),
                                    "Pictures (*.png *.jpg *.jpeg *.gif)");
            chooser_->setOption(QFileDialog::DontUseNativeDialog);
            chooser_->setWindowFlags(Qt::Widget);
            chooser_->setFileMode(QFileDialog::ExistingFile);
            chooser_->setAcceptMode(QFileDialog::AcceptOpen);
            chooser_->setMinimumSize(0,0);
            chooser_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
            stack_->addWidget(chooser_);
            connect(chooser_,&QFileDialog::accepted,this,[this]{
                const auto file=chooser_->selectedFiles().value(0);
                stack_->setCurrentWidget(page_);
                importFile(file);
            });
            connect(chooser_,&QFileDialog::rejected,this,[this]{stack_->setCurrentWidget(page_);choose_->setFocus();});
        }
        stack_->setCurrentWidget(chooser_);
        chooser_->show();
        chooser_->setFocus(Qt::OtherFocusReason);
    }
    void submit(QByteArray jpeg,bool remove){
        if(pending_)return;
        pending_=true;
        status_->setText(remove?"Removing picture…":"Publishing picture…");
        refresh();
        const QPointer<ProfilePictureEditor> weak(this);
        const auto turn=++generation_;
        publish_(std::move(jpeg),remove,[weak,turn,remove](bool ok,QString error){
            if(!weak||weak->generation_!=turn)return;
            weak->pending_=false;
            weak->confirming_=false;
            if(ok){
                weak->openCurrent();
                weak->status_->setText(remove?"Profile picture removed.":"Profile picture updated.");
            }else weak->status_->setText(error.isEmpty()?QString("Could not change your profile picture."):error);
            weak->refresh();
        });
    }

    PublishProfilePicture publish_;
    QStackedWidget* stack_{};
    QWidget* page_{};
    QFileDialog* chooser_{};
    ProfileCropCanvas* canvas_{};
    QList<ProfileCropPreview*> previews_;
    QSlider* zoom_{};
    QLabel* status_{};
    QPushButton *back_{},*choose_{},*remove_{},*cancel_{},*apply_{},*center_{};
    QRectF original_;
    quint64 generation_{};
    bool pending_{},imported_{},confirming_{},hadPicture_{};
};
} // namespace pgn::ui
