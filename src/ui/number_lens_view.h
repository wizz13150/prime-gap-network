#pragma once

#include "science/published_gaps.h"
#include "ui/recovery_view.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

class QWidget;

namespace pgn::ui {
using NumberLensReply = std::function<void(QJsonObject, QString)>;
// Reads the ticket registry over [start, end) in at most bins bins; an empty range is the whole domain.
using NumberLensAtlasRead = std::function<void(const QString& start, const QString& end, int bins, NumberLensReply)>;

// What the Number Lens page is fed from the current chain.
struct NumberLensSources {
    NumberLensAtlasRead atlas;   // PGN_TICKET_ATLAS_V1
    std::function<void(NumberLensReply, std::function<void(int read, int total)>)> disclosures;  // PGN_NUMBER_LENS_DISCLOSURES_V1
    bool fullNode = false;       // Full Node mode reads its own chain; Light Miner reads the gateway.
    // Optional corpus, Full Node only: built from the node's own work-view pages.
    QString genesis, corpusFolder;
    std::function<void(int offset, NumberLensReply)> ownPage;
    // Extremes per ticket. blocks: the node's own blocks (Full Node only), for the
    // gaps published in coinbases. minerState: this machine's miner folder, whose
    // tickets/<id>/network-report.json are its own reports (shown locally only).
    science::ChainBlockSource blocks;
    QString gapFile;             // those gaps, kept between two starts
    // What this person has on the chain, from every computer: HomeLedger::identity.
    std::function<void(std::function<void(QJsonObject)>)> identity;
    QString minerState;
    // Gaps found for each size: where the complete lists of the audited ranges may be on this computer. The folder of the
    // extra corpus can change while Horizon runs, hence a question.
    std::function<QString()> extraCorpusFile;
    QString listsFile;           // the lists of this person and of the tickets looked at, kept without the extra corpus
    QStringList minerRoots;      // every miner folder of this computer
    QString countsFile;          // the counts, kept between two starts
};

QWidget* createNumberLensViews(NumberLensSources sources, QWidget* parent = nullptr);

// The extra corpus of a full node: a line of the menu, with its state, opens this page in the place of the views.
void setNumberLensCorpus(QWidget* lens, QWidget* page);
void setNumberLensCorpusState(QWidget* lens, const QString& state);
// The extra corpus kept by the other computers of this person: said beside the state of this one.
void setNumberLensLinkedCorpora(QWidget* lens, const std::vector<LinkedCorpus>& computers);
void openNumberLensCorpus(QWidget* lens);
}
