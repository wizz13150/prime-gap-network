#pragma once
#include "wallet/chain_observation.h"
#include <QString>
#include <QJsonObject>
#include <atomic>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
struct sqlite3;
namespace pgn::wallet {
struct DifficultyHeader {
 QString genesis,hash,previous,difficulty;
 qint64 height{};
 bool ancestryComplete{};
};
struct DifficultySummary {
 QString genesis,tipHash,error;QDateTime observedUtc;
 qint64 height{},points{},missing{};std::optional<double> minimum,maximum;
 bool available{};
};
// One block of the active chain, held in memory for drawing. The index in
// DifficultySeries::points is the block height. A block whose header carries no
// difficulty keeps value NaN: it is absent, never zero.
struct DifficultyPoint {
 qint64 time{-1};       // header time, seconds since the epoch; -1 when the header gave none
 qint64 medianTime{-1}; // median time past: the chain's own clock, which never runs backwards
 qint64 meritQ16{-1};   // exact PGN merit target in 1/65536; -1 when the header gave none
 double value{std::numeric_limits<double>::quiet_NaN()};
 bool present()const{return value==value;}
};
struct DifficultySeries {
 QString genesis,tipHash,error;
 std::vector<DifficultyPoint> points;
 qint64 rowsRead{};
 bool complete{},incremental{};
 qint64 height()const{return qint64(points.size())-1;}
};
// Reads the active chain of `summary` once, off the paint path. When `previous`
// is an ancestor of the new tip only the new blocks are read.
DifficultySeries readDifficultySeries(const QString& file,const DifficultySummary& summary,
 const std::shared_ptr<std::atomic_bool>& cancel={},const DifficultySeries* previous=nullptr);

// Append-only, chain-bound observations. An ancestry-complete flag concerns
// stored header linkage only, never PGN consensus approval or network credit.
// Reads of an absent archive do not create a database. There is no row cap.
//
// The stored difficulty is the PGN merit target (merit_target_q16 / 65536)
// whenever the header names that field; a header that names it as null (a
// bootstrap block) has no difficulty. Headers of chains without the field keep
// their reported "difficulty".
class DifficultyHistoryStore {
public:
 using Observation=std::pair<QJsonObject,QDateTime>; // header, time it was read
 explicit DifficultyHistoryStore(QString file);
 ~DifficultyHistoryStore();
 DifficultyHistoryStore(const DifficultyHistoryStore&)=delete;
 DifficultyHistoryStore& operator=(const DifficultyHistoryStore&)=delete;
 const QString& file()const{return file_;}
 QString record(const CoreEpoch&,const QString& genesis,const QString& expectedHash,const QJsonObject& header,const QDateTime& observedUtc);
 // Many headers in one transaction: all are kept, or none.
 QString recordMany(const CoreEpoch&,const QString& genesis,const std::vector<Observation>& headers);
 QString activate(const ChainObservation& anchor,const QString& tipHash);
 std::optional<DifficultyHeader> find(const QString& genesis,const QString& hash)const;
 DifficultySummary summary(const QString& genesis)const;
 // Whether each write waits for the disk to confirm it. Never: it is written by the window's thread at every block, and a
 // header lost with the power is read again from the node.
 bool waitsForDisk();
private:
 sqlite3* writer();QString file_;sqlite3* db_{};
};
}
