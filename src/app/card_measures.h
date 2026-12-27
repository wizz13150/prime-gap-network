#pragma once

#include "ui/mining_canvas.h"
#include "ui/mining_ticket_progress.h"
#include "ui/render/remote_work.h"

#include <QJsonObject>

namespace pgn::app {

// What tab 01 shows of each card, for `pgn`: its speed, watts and temperature, and the gaps of the ticket it searches.
inline QJsonObject cardMeasures(QWidget* canvas, const ui::MiningTicketProgress& rail)
{
    auto out = ui::miningCardMeasures(canvas);
    for (const auto& work : rail.cardWorks()) {
        const auto id = work.frame.value("source_device").toString().toLower();
        const auto ticket = work.frame.value("scopes").toObject().value("ticket").toObject();
        if (!out.contains(id) || ticket.isEmpty() || work.frame.value("work_role") == "audit") continue;
        auto one = out.value(id).toObject();
        one.insert("gaps", QJsonObject{{"best", ui::remote_work::rows(ticket.value("best").toArray(), ui::remote_work::Rows)},
                                       {"recent", ui::remote_work::rows(ticket.value("recent").toArray(), ui::remote_work::Rows)}});
        out.insert(id, one);
    }
    return out;
}

}
