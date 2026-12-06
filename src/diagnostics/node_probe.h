#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSslCertificate>
#include <QStringList>
#include <QUrl>

#include <functional>
#include <memory>

class QNetworkAccessManager;
class QNetworkRequest;

namespace pgn::diagnostics {

struct Node {
    QString name;    // "main", "backup 1", "this computer"
    QUrl origin;
    QByteArray pin;  // SHA-256 of the expected public key, hexadecimal.
    QList<QSslCertificate> authorities;
};

// How to recognise this miner's own reports in the public list of a node.
struct MinerIdentity {
    QStringList requests;
    QString script;
    bool isEmpty() const { return requests.isEmpty() && script.isEmpty(); }
};

// Public witness script of a Bech32 address, or nothing.
QString witnessScript(const QString& address);

// Asks each configured node for its public status. Reads only: it never
// requests work, sends a report or presents an identity.
class NodeProbe final : public QObject {
public:
    explicit NodeProbe(QObject* parent = nullptr);

    using Done = std::function<void(QJsonArray)>;
    // One result per node, in order, always delivered from the event loop.
    void probe(const QList<Node>& nodes, const QString& genesis, const MinerIdentity& miner, Done done, int timeoutMs = 10000);

private:
    struct Run;
    void status(const std::shared_ptr<Run>& run, qsizetype index);
    void reports(const std::shared_ptr<Run>& run, qsizetype index, const QString& head);
    QNetworkRequest request(const Node& node, const QString& path) const;
    void complete(const std::shared_ptr<Run>& run, qsizetype index);

    QNetworkAccessManager* network_;
};

// This miner's own reports in a PGN_LIGHT_WORK_VIEW_V1 answer.
QJsonArray ownReports(const QJsonObject& answer, const MinerIdentity& miner, qint64 nowMs);

} // namespace pgn::diagnostics
