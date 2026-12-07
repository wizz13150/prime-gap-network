#pragma once

#include <QJsonObject>
#include <QString>

#include <functional>

class QWidget;

namespace pgn::ui {
using NumberLensReply = std::function<void(QJsonObject, QString)>;
using NumberLensRead = std::function<void(NumberLensReply)>;

// What the Number Lens page is fed from the current chain.
struct NumberLensSources {
    NumberLensRead atlas;        // PGN_TICKET_ATLAS_V1
    NumberLensRead disclosures;  // PGN_NUMBER_LENS_DISCLOSURES_V1
    bool fullNode = false;       // Full Node mode reads its own chain; Light Miner reads the gateway.
    // Optional corpus, Full Node only: built from the node's own work-view pages.
    QString genesis, corpusFolder;
    std::function<void(int offset, NumberLensReply)> ownPage;
};

QWidget* createNumberLensViews(NumberLensSources sources, QWidget* parent = nullptr);
}
