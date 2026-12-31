#pragma once
#include <QWidget>
struct FrontierTelemetrySnapshot;
struct FrontierResourceTelemetrySnapshot;
namespace pgn::ui {
QWidget* createBenchmarkView(const QString& root,QWidget* parent=nullptr);
void presentEngineTools(QWidget*,const FrontierTelemetrySnapshot&);
void presentBenchmarkResources(QWidget*,const FrontierResourceTelemetrySnapshot&);
}
