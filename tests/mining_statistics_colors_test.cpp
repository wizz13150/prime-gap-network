#include "ui/mining_results_view.h"
#include <QApplication>
#include <QPushButton>
#include <QJsonArray>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QScrollBar>
#include <QTemporaryDir>
#include <cmath>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>

namespace {
int checks=0,sequence=0;
const QStringList medals{"#ff6474","#cd7f32","#c0c0c0","#ffd700"};
const QColor quiet("#70918f");
void require(bool ok,const char* message){++checks;if(!ok)throw std::runtime_error(message);}
bool isMedal(const QColor& c){return medals.contains(c.name());}
QJsonObject packet(std::optional<double> target,const QString& end,bool mixed=false){
    const double t=target.value_or(29.0),logEnd=std::log(end.toDouble());
    QJsonObject thresholds,bands;
    for(int i=0;i<5;++i){const auto gap=2*quint32(std::ceil((t-4+i+.25)*logEnd/2));thresholds.insert(QString::number(gap),5-i);}
    const int first=int(std::floor(t))-5,last=int(std::ceil(t))-1;
    for(int band=first;band<=last;++band)bands.insert(QString::number(band),band==last-1?0:2);
    QJsonObject stats{{"count_total",12},{"threshold_counts",thresholds},{"merit_band_counts",bands},{"at_or_above_target",sequence%2},{"mixed_targets",mixed}};
    stats.insert("statistics_target",target?QJsonValue(*target):QJsonValue(QJsonValue::Null));
    const QJsonObject scope{{"statistics",stats},{"best",QJsonArray{}},{"recent",QJsonArray{}}};
    return {{"schema","PGN_HORIZON_MINING_VIEW_V1"},{"ticket_id",QString::number(++sequence).rightJustified(64,'0')},
            {"request_id",QString::number(sequence).rightJustified(64,'0')},{"genesis",QString(64,'a')},
            {"title","Temporary statistics QA fixture"},{"start","150000000000000000000"},{"end",end},
            {"bits",68},{"minimum_gap",954},{"target_merit",target?QJsonValue(*target):QJsonValue(QJsonValue::Null)},
            {"scopes",QJsonObject{{"ticket",scope}}}};
}
void verify(QWidget* view,std::optional<double> target,const QString& end,bool mixed,std::optional<double> current=std::nullopt){
    auto data=packet(target,end,mixed);if(current)data.insert("target_merit",*current);pgn::ui::presentMiningTicketData(view,data);for(int i=0;i<3;++i)QApplication::processEvents();
    auto* gaps=view->findChild<QTableWidget*>("pgn-results-gap-statistics");
    auto* bands=view->findChild<QTableWidget*>("pgn-results-merit-statistics");
    require(gaps&&bands,"missing real statistics tables");require(gaps->rowCount()==6,"cumulative thresholds missing");
    for(int row=1;row<gaps->rowCount();++row){
        require(gaps->item(row,0)&&gaps->item(row,1),"partial gap row");
        require(gaps->item(row,0)->foreground()==gaps->item(row,1)->foreground(),"gap label/count colors differ");
        const auto color=gaps->item(row,0)->foreground().color();
        require(gaps->item(row,1)->text()!="0","fixture lost a cumulative count");
        if(target&&row>=2)require(color==QColor(medals[row-2]),"cumulative tier color incorrect");
        else if(mixed&&current&&row>=2)require(color==QColor(medals[row-2]),"a session of several targets lost its colors");
        else require(!isMedal(color),"unknown/ordinary cumulative threshold inferred a medal");
    }
    const double t=target.value_or(29.0);const int first=int(std::floor(t))-5,last=int(std::ceil(t))-1;
    require(bands->rowCount()==last-first+1+int(target.has_value()||mixed),"histogram bands lost");
    for(int row=0;row<=last-first;++row){
        auto* label=bands->item(row,0);auto* count=bands->item(row,1);
        require(label&&count,"partial merit row");require(label->foreground()==count->foreground(),"merit label/count colors differ");
        const int lower=first+row;const auto color=label->foreground().color();
        // A zero stays quiet even on an award-tier line.
        if(count->text()=="0")require(color==quiet,"zero count is colored as a discovery");
        else if(target&&lower>=t-1)require(color==QColor("#c0c0c0"),"silver band incorrect");
        else if(target&&lower>=t-2)require(color==QColor("#cd7f32"),"bronze band incorrect");
        else if(target&&lower>=t-3)require(color==QColor("#ff6474"),"rust band incorrect");
        else if(current&&lower>=t-3)require(isMedal(color),"a mixed band lost its color");
        else require(!isMedal(color),"partial/unknown band overclaims an award");
    }
    if(target||mixed){const int row=bands->rowCount()-1;
        const bool none=bands->item(row,1)->text()=="0";
        require(bands->item(row,0)->foreground().color()==(none?quiet:QColor("#ffd700")),"gold summary label wrong, or a zero is colored");
        require(bands->item(row,1)->foreground().color()==(none?quiet:QColor("#ffd700")),"gold count wrong, or a zero is colored");
        require(bands->item(row,0)->text()=="≥ target","the Gold line lost its name");}
    // Mini-bars: logarithmic share of the largest count, none for a zero.
    for(auto* table:{gaps,bands}){
        qint64 largest=0;for(int row=0;row<table->rowCount();++row)largest=std::max(largest,table->item(row,1)->text().toLongLong());
        const double scale=std::exp2(std::ceil(std::log2(double(largest)+1)));  // steps when the largest count doubles
        for(int row=0;row<table->rowCount();++row){
            const auto n=table->item(row,1)->text().toLongLong();const double bar=table->item(row,1)->data(Qt::UserRole+3).toDouble();
            if(n==0)require(bar==0.,"a zero count drew a bar");
            else require(std::abs(bar-std::log1p(double(n))/std::log(scale))<1e-12&&bar>0&&bar<=1,"bar is not the logarithmic share of the largest count");
            require(!table->item(row,0)->data(Qt::UserRole+3).isValid(),"a bar has two sources");
            require(table->columnWidth(1)>=QFontMetrics(table->item(row,1)->font()).horizontalAdvance(table->item(row,1)->text())+8,"the count column clips a count");
            require(table->visualItemRect(table->item(row,0)).left()==0,"the bars do not start at the left edge");
            require(table->columnWidth(0)*3>=table->viewport()->width()*2,"a label or a count takes the room of the bars");
        }
    }
    // Painted proof on one partial bar: tinted inside the bar, untouched past its end.
    if(target&&!mixed&&view->width()>=1920){
        const int row=1;const double bar=gaps->item(row,1)->data(Qt::UserRole+3).toDouble();
        require(bar>.3&&bar<.9,"fixture has no partial bar");
        const auto cell=gaps->visualItemRect(gaps->item(row,0));const auto image=gaps->viewport()->grab().toImage();
        const int y=cell.top()+4,inside=cell.left()+2,outside=cell.left()+int(cell.width()*bar)+6;
        require(outside<cell.right(),"fixture bar fills its room");
        const auto tinted=image.pixelColor(inside,y),bare=image.pixelColor(outside,y);
        require(tinted!=bare&&tinted.green()>bare.green()+10,"the bar is not painted behind its label");
        const auto tier=gaps->item(2,1)->foreground().color();const auto tierCell=gaps->visualItemRect(gaps->item(2,0));
        // A bar is quiet under its label and takes its full color where it ends.
        const double tierBar=gaps->item(2,1)->data(Qt::UserRole+3).toDouble();
        const auto tierPixel=image.pixelColor(tierCell.left()+int(tierCell.width()*tierBar)-5,tierCell.top()+4);
        require(tier==QColor(medals[0])&&tierPixel.red()>tierPixel.green()+15,"a tier line's bar does not take the tier color");
    }
    for(auto* table:{gaps,bands}){
        int rows=0;for(int row=0;row<table->rowCount();++row)rows+=table->rowHeight(row);
        for(int row=0;row<table->rowCount();++row){
            require(table->item(row,0)->font().pixelSize()>=11,"statistics text became unreadably small");
            require(table->rowHeight(row)>=18,"statistics row clips its text");
        }
        if(rows>table->viewport()->height()){
            require(table->verticalScrollBar()->isVisible()&&table->verticalScrollBar()->maximum()>0,"overflowing statistics are inaccessible");
            for(int top=0;top<table->rowCount();++top){
                table->scrollToItem(table->item(top,0),QAbstractItemView::PositionAtTop);QApplication::processEvents();
                for(int row=0;row<table->rowCount();++row){const auto rect=table->visualItemRect(table->item(row,0));
                    if(table->viewport()->rect().intersects(rect))require(rect.top()>=0&&rect.bottom()<table->viewport()->height(),"compact statistics slice a visible row");}
            }
            table->scrollToBottom();QApplication::processEvents();
            const auto last=table->visualItemRect(table->item(table->rowCount()-1,1));
            require(last.top()>=0&&last.bottom()<table->viewport()->height(),"final statistics row cannot be fully read");
            table->scrollToTop();
        }
        require(table->columnWidth(0)+table->columnWidth(1)<=table->viewport()->width()+1,"statistics columns overflow");
    }
}
}
int main(int argc,char** argv){
    if(qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))qputenv("QT_QPA_PLATFORM","offscreen");
    QApplication app(argc,argv);QCoreApplication::setOrganizationName("PGN-QA");QCoreApplication::setApplicationName("statistics-colors");QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir temp;if(!temp.isValid())return 2;QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
    try{std::unique_ptr<QWidget> view(pgn::ui::createMiningResultsView(temp.path()));view->show();auto* ticketScope=view->findChild<QPushButton*>("pgn-summary-ticket");require(ticketScope,"Ticket statistics selector absent");ticketScope->click();
        for(const auto size:{QSize(800,280),QSize(1060,300),QSize(1060,600),QSize(1280,800),QSize(1920,900)}){
            view->resize(size);QApplication::processEvents();
            for(const auto target:{29.0,28.8,32.125}){
                verify(view.get(),target,"160696461657079906819",false);
                verify(view.get(),target,"39614081257132168796771975168",false);
            }
            verify(view.get(),std::nullopt,"160696461657079906819",false);
            verify(view.get(),std::nullopt,"160696461657079906819",true);
            verify(view.get(),std::nullopt,"160696461657079906819",true,29.0);
            if(argc>1){verify(view.get(),29.0,"160696461657079906819",false);view->grab().save(QString::fromLocal8Bit(argv[1])+QString("/statistics-%1x%2.png").arg(size.width()).arg(size.height()));}
        }
        std::cout<<"PASS "<<checks<<" real-widget statistics color/readability checks: both columns, all four award tiers, fractional and changed targets, zeros, unknown/mixed targets, 68/95-bit endpoints, five sizes, reachable compact overflow; no mining/GPU/network\n";return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL after "<<checks<<": "<<e.what()<<"\n";return 1;}
}
