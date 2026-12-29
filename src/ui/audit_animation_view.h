#pragma once
#include <QWidget>
#include "ui/ticket_series_reader.h"
#include <QJsonArray>
#include <QJsonObject>
#include <functional>
#include <memory>
#include <optional>
#include <vector>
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
 void observeTicketSeries(std::function<void(const QString&, const QJsonArray&)> receive);
 std::function<void(const QJsonObject&)> onConfirmedActivity;
 // The graph kept on this computer, so that a start draws it at once and reads only the blocks found since.
 void keepTicketSeries(const QString& file,const QString& genesis);
 // The blocks whose Gold beat the best merit of the chain, for the graph: rows [height, merit and gap as shown, colour "#rrggbb"].
 // Sent to the page only when the list changed, and again each time the graph is shown.
 void setRecordBlocks(const QJsonArray& records);
 // What the cards of the network compute, in positions per second, at each time asked: the green curve. The same reading as
 // the wallet's graph (NetworkPowerFeed), from the oldest time it knows; powerChanged says that it has something new.
 using Power=std::function<std::vector<std::optional<double>>(const std::vector<qint64>&)>;
 void setPowerReader(Power read,std::function<qint64()> oldest);
 void powerChanged();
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
