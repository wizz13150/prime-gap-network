#pragma once
#include <QWidget>
#include "ui/ticket_series_reader.h"
#include <QJsonArray>
#include <QJsonObject>
#include <functional>
#include <memory>
namespace pgn::ui {
class AuditAnimationView final:public QWidget{
public:
 using Reply=std::function<void(QJsonObject,QString)>;
 using Reader=std::function<void(qint64,const QString&,const QJsonArray&,Reply)>;
 using Projection=std::function<QJsonObject(const QJsonArray&,QWidget*)>;
 static void registerLocalRenderer();
 AuditAnimationView(Reader,Projection,QWidget* parent=nullptr);
 ~AuditAnimationView()override;
 void setTicketSeriesReader(TicketSeriesReader::Read read);
 void preview();
 // What the graph is still waiting for, empty once it is drawn.
 QString loadingStep()const;
 void reproject();
 void prepareForStartup(std::function<void()> finished);
 std::function<void(const QJsonObject&)> onAtlasCommand;
protected:
 void showEvent(QShowEvent*)override;
 void hideEvent(QHideEvent*)override;
 void resizeEvent(QResizeEvent*)override;
private:
 struct Impl;std::unique_ptr<Impl> impl_;
 void prepareRenderer();
 void refresh();
};
}
