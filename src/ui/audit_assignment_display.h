#pragma once
#include <QDateTime>
#include <QTimeZone>
#include <QJsonObject>
#include <QPair>
#include "ui/date_text.h"
namespace pgn::ui {
inline QPair<QString,QString> auditAssignmentLeaseLine(const QJsonObject& job){
    if(job.value("deadline_clock")=="median_chain_time"&&job.value("deadline_time").isDouble()){
        const auto until=job.value("deadline_time").toInteger(-1);
        return {"Assignment lease · chain time",until>=0?localDateText(until):QString("Unavailable")};
    }
    return {"Assignment lease · legacy ledger height",job.value("deadline").isDouble()?QString::number(job.value("deadline").toInteger()):QString("Unavailable")};
}
}
