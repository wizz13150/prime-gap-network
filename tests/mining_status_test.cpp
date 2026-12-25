#include "mining_status_button.h"
#include <QApplication>
#include <QEventLoop>
#include <QImage>
#include <QTimer>
#include <cmath>
#include <iostream>
int main(int argc,char** argv){
 QApplication app(argc,argv);
 MiningStatusButton button("PGN\nPRIME GAP SEARCH");button.resize(260,38);
 button.setStyleSheet("background:#02131a;color:#69efc5;");button.setCheckable(true);
 const QVariantList states{MiningCardState("qa-device-a","GPU A",true),MiningCardState("qa-device-b","GPU B",false)};
 button.present(states);button.show();app.processEvents();
 if(!button.findChildren<QTimer*>().isEmpty()){std::cerr<<"FAIL status projection retains a polling timer\n";return 1;}
 if(button.property("miningCardStates").toList()!=states||!button.toolTip().contains("GPU A: MINING")||!button.toolTip().contains("GPU B: INACTIVE")){std::cerr<<"FAIL source order/state/accessibility projection\n";return 2;}
 auto paint=[&]{QImage image(button.size(),QImage::Format_ARGB32);image.fill(Qt::transparent);button.render(&image);return image;};
 const auto first=paint();
 // Two small cards at the right end, 15 px each: count the ink of each one.
 const auto ink=[](const QImage& image,int from,const QColor& color){int n=0;for(int x=from;x<from+15;++x)for(int y=8;y<32;++y){const auto c=image.pixelColor(x,y);if(std::abs(c.red()-color.red())+std::abs(c.green()-color.green())+std::abs(c.blue()-color.blue())<40)++n;}return n;};
 const int left=260-12-34,right=left+19;const QColor lit("#69efc5"),rest("#6d929b"),alert("#ef6b72");
 if(ink(first,left,lit)<16||ink(first,left,rest)>8||ink(first,right,rest)<16||ink(first,right,lit)>0||ink(first,right,alert)>0){std::cerr<<"FAIL a card that mines is lit, one at rest is quiet and never red\n";return 3;}
 // Each reading of a card that mines turns its fan by one step; the step ends on the same image, and nothing moves without a reading.
 button.present(states);if(!button.motion().moving())return 14;
 button.motion().hold(400);const auto turning=paint();if(turning==first){std::cerr<<"FAIL the fan does not turn\n";return 4;}
 if(turning.copy(right,0,15,38)!=first.copy(right,0,15,38)){std::cerr<<"FAIL the fan of a card at rest turns\n";return 15;}
 button.motion().finish();if(paint()!=first){std::cerr<<"FAIL the fan does not come back to rest\n";return 16;}
 QEventLoop loop;QTimer::singleShot(650,&loop,&QEventLoop::quit);loop.exec();
 if(button.property("miningCardStates").toList()!=states||paint()!=first){std::cerr<<"FAIL missing event invented OFF/stale transition\n";return 5;}
 auto stopped=states;stopped[0]=MiningCardState("qa-device-a","GPU A",false);button.present(stopped);button.motion().finish();button.present(stopped);if(button.motion().moving()){std::cerr<<"FAIL a stopped card keeps a turning fan\n";return 17;}
 if(ink(paint(),left,lit)>0||!button.accessibleDescription().contains("GPU A: INACTIVE")){std::cerr<<"FAIL explicit OFF source event\n";return 6;}
 int clicks=0;QObject::connect(&button,&QPushButton::clicked,&app,[&]{++clicks;});button.click();
 if(clicks!=1||!button.isChecked()){std::cerr<<"FAIL primary-tab interaction disabled\n";return 7;}
 if(paint().pixelColor(2,19)!=QColor("#ffad4a")){std::cerr<<"FAIL checked primary workspace edge missing\n";return 9;}
 button.present(states);if(paint().pixelColor(2,19)!=QColor("#ffad4a"))return 10;
 button.setChecked(false);if(paint().pixelColor(2,19)==QColor("#ffad4a"))return 11;
 button.present({});if(!button.property("miningCardStates").toList().isEmpty()){std::cerr<<"FAIL explicit empty inventory retained obsolete dots\n";return 8;}
 const int normalWidth=button.minimumWidth();
 QVariantList large;
 for(int index=0;index<8;++index)large.append(MiningCardState(QString::number(index),"GPU",true));
 button.present(large);
 if(button.property("miningStatusReserve").toInt()!=54||button.minimumWidth()<normalWidth||button.minimumWidth()-button.property("miningStatusReserve").toInt()-22<
     button.fontMetrics().horizontalAdvance("PRIME GAP SEARCH"))return 12;
 button.present({});
 if(button.minimumWidth()!=normalWidth)return 13;
 std::cout<<"PASS event-only state, one graphics card per card, fan driven by readings, identical frame, absence preservation, explicit OFF/removal and primary interaction\n";
 return 0;
}
