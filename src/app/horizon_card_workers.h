#pragma once
// Lot 144, voie B (Alex, 19 Dec 2026): one Light Miner process per card, under one identity.
//
// The attached card keeps the existing worker (worker 0, unchanged). Every other card switched ON gets its own
// worker process here, with its own card number (1..63) in PGN_HORIZON_LIGHT_WORKER: the engine signs that number
// in each of the card's tickets and keeps the card's files in <state>/worker-<n> (the key stays in <state>).
// State of the art: Stratum V2 opens one channel per device under one user identity; here no server assigns the
// number: it is chosen locally, the smallest one this computer has not given to another card, and kept per GPU
// UUID in <state>/card-workers.json (never by index: indexes change at each reboot, Alex 14 Dec 2026).
#include "app/horizon_light_worker.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSet>
#include <QWidget>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSignalBlocker>

#include <functional>
#include <map>
#include <memory>

namespace pgn::app {

// Voie B is live for a genesis from the signed issue time the engine reads (self_reservations.WORKER_TICKETS_FROM).
// The two tables are the same (tests/test_worker_tickets.py checks it). Absent: 0, voie B is not live there and every
// card switch keeps the existing behaviour (mining moves to the chosen card).
struct WorkerTicketsActivation { const char* genesis; qint64 issued; };
inline constexpr WorkerTicketsActivation workerTicketsActivations[] = {
    {"551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd", 1797868800},  // WORKER_TICKETS_FROM entries go here, one per genesis: {"<genesis hex>", <unix time>},
};
inline qint64 workerTicketsFrom(const QString& genesis)
{
    for (const auto& entry : workerTicketsActivations)
        if (entry.issued > 0 && genesis.compare(QLatin1String(entry.genesis), Qt::CaseInsensitive) == 0) return entry.issued;
    return 0;
}

// At most four GPUs mine for one identity (Robert and Alex, 23 Dec 2026), from the time the engine reads
// (self_reservations.FOUR_CARDS_FROM, tests/test_quatre_cartes.py checks it). 0: not yet. The engine and the nodes count
// the GPUs of the other computers; Horizon refuses the fifth one of this computer at once.
inline constexpr WorkerTicketsActivation fourCardsActivations[] = {
    {"551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd", 1798110000},
};
inline constexpr int identityCards = 4;
inline bool fourCards(const QString& genesis, qint64 now)
{
    for (const auto& entry : fourCardsActivations)
        if (entry.issued > 0 && now >= entry.issued && genesis.compare(QLatin1String(entry.genesis), Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

class HorizonCardWorkers final : public QObject
{
public:
    HorizonCardWorkers(QObject* parent, QString root, QString state, QString genesis)
        : QObject(parent), m_root(std::move(root)), m_state(std::move(state)), m_genesis(std::move(genesis)) {}

    std::function<QProcessEnvironment()> environment;                        // the attached worker's launch environment
    // What the attached worker waits for and adds just before each launch: the address of this node's own gateway, or of
    // the full node a Light Miner found. Without it the worker of another card ends at once (WIZZ, 24 Dec 2026).
    std::function<QString(QProcessEnvironment&)> beforeLaunch;
    int preparingCheckMs{3000};
    std::function<void(const QString& device, const QString& event, const QJsonObject& detail)> onDiagnostic;
    std::function<void(const QString& device, const QJsonObject& packet)> onObservation;
    std::function<void(const QString& device)> onStarted, onChanged;
    std::function<QString()> attachedDevice;  // the card the attached worker mines on (worker 0)
    std::function<bool()> attachedMining;     // whether it mines
    std::function<bool()> canReconnect;     // same rule as the attached worker (no restart while closing or updating)
    std::function<void()> onAllStopped;     // the last running card worker ended

    static bool gpuId(const QString& device)
    {
        static const QRegularExpression uuid(QStringLiteral(
            "\\AGPU-[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}\\z"));
        return uuid.match(device).hasMatch();
    }

    bool anyRunning() const
    {
        for (const auto& [id, card] : m_workers)
            if (card.worker->running()) return true;
        return false;
    }

    // Whether one more GPU of this computer would be the fifth of its identity.
    bool full() const
    {
        if (!fourCards(m_genesis, QDateTime::currentSecsSinceEpoch())) return false;
        int mining = attachedMining && attachedMining() ? 1 : 0;
        for (const auto& [id, card] : m_workers)
            if (card.worker->running() || card.worker->requested()) ++mining;
        return mining >= identityCards;
    }
    static QString fullMessage() { return QStringLiteral("This mining identity already has 4 GPUs mining."); }

    bool contains(const QString& device) const { return m_workers.count(key(device)) != 0; }
    bool running(const QString& device) const
    {
        const auto at = m_workers.find(key(device));
        return at != m_workers.end() && (at->second.worker->running() || at->second.worker->requested());
    }
    HorizonLightWorker* worker(const QString& device) const
    {
        const auto at = m_workers.find(key(device));
        return at == m_workers.end() ? nullptr : at->second.worker;
    }
    // The card's own folder (its tickets and reports) and the last line its worker reported.
    QString stateFolder(const QString& device) const
    {
        const auto at = m_workers.find(key(device));
        return at == m_workers.end() ? QString{} : QDir(m_state).filePath(QStringLiteral("worker-%1").arg(at->second.number));
    }
    QString summary(const QString& device) const
    {
        const auto at = m_workers.find(key(device));
        return at == m_workers.end() ? QString{} : at->second.summary->text();
    }

    QStringList devices() const
    {
        QStringList out;
        for (const auto& [id, card] : m_workers) out << card.device;
        return out;
    }

    // Start mining on one more card. Returns an empty string, or why it cannot start.
    QString start(const QString& device, int architecture)
    {
        if (!gpuId(device)) return QStringLiteral("Not a local GPU");
        if (architecture != 75 && architecture != 86 && architecture != 89 && architecture != 120) return QStringLiteral("GPU not supported");
        if (!environment) return QStringLiteral("No miner environment");
        // Never two miners on one card: the attached card is worker 0's (Fable audit of voie B, finding 6).
        if (attachedDevice && key(attachedDevice()) == key(device)) return QStringLiteral("Already mining on this card");
        if (!running(device) && full()) return fullMessage();
        auto at = m_workers.find(key(device));
        if (at == m_workers.end()) {
            const int number = cardNumber(device);
            if (number <= 0) return QStringLiteral("No card number left (at most 63 more cards)");
            // The worker class drives a toggle and a label and shows them: children of a widget that is never
            // shown, so no window ever opens for them.
            auto* toggle = new QPushButton(&m_hidden);
            auto* summary = new QLabel(&m_hidden);
            toggle->setCheckable(true);
            auto env = environment();
            env.insert(QStringLiteral("PGN_HORIZON_LIGHT_LOCAL_GPU"), device);
            env.insert(QStringLiteral("PGN_HORIZON_LIGHT_LOCAL_ARCH"), QString::number(architecture));
            env.insert(QStringLiteral("PGN_HORIZON_LIGHT_WORKER"), QString::number(number));
            env.remove(QStringLiteral("PGN_HORIZON_LIGHT_PROFILE"));  // a profile names one GPU: never another card's
            auto* worker = new HorizonLightWorker(this, m_root, m_state, m_genesis, toggle, summary, env);
            const QString id = device;
            worker->onObservation = [this, id](const QJsonObject& packet) { if (onObservation) onObservation(id, packet); };
            worker->onFinished = [this, id] {
                if (onChanged) onChanged(id);
                if (!anyRunning() && onAllStopped) onAllStopped();
            };
            worker->canReconnect = [this] { return !canReconnect || canReconnect(); };
            worker->beforeLaunch = beforeLaunch;
            worker->preparingCheckMs = preparingCheckMs;
            worker->onDiagnostic = [this, id](const QString& event, const QJsonObject& detail) {
                if (onDiagnostic) onDiagnostic(id, event, detail);
            };
            worker->onStarted = [this, id] { if (onStarted) onStarted(id); if (onChanged) onChanged(id); };
            at = m_workers.emplace(key(device), Card{device, number, worker, toggle, summary}).first;
        }
        if (!at->second.worker->start()) return QStringLiteral("The miner of this card could not start");
        {
            const QSignalBlocker quiet(at->second.toggle);
            at->second.toggle->setChecked(true);
        }
        if (onChanged) onChanged(device);
        return {};
    }

    void stop(const QString& device)
    {
        const auto at = m_workers.find(key(device));
        if (at == m_workers.end()) return;
        at->second.worker->requestStop();
        if (onChanged) onChanged(device);
    }

    bool drain(const QString& device)
    {
        const auto at = m_workers.find(key(device));
        return at != m_workers.end() && at->second.worker->canDrain() && at->second.worker->requestDrain();
    }

    void stopAll()
    {
        for (const auto& [id, card] : m_workers) card.worker->requestStop();
    }

    ~HorizonCardWorkers() override
    {
        // Workers first: each one still refers to its toggle and label, which m_hidden owns. A worker whose process
        // is still alive can report its end while it is deleted: nothing is called back from here, and each entry
        // leaves the map before its worker is deleted (Fable audit of voie B, finding 10).
        onObservation = nullptr; onStarted = nullptr; onChanged = nullptr; onAllStopped = nullptr; canReconnect = nullptr; onDiagnostic = nullptr;
        while (!m_workers.empty()) {
            auto* worker = m_workers.begin()->second.worker;
            m_workers.erase(m_workers.begin());
            worker->onFinished = nullptr; worker->onObservation = nullptr; worker->onStarted = nullptr;
            delete worker;
        }
    }

private:
    struct Card {
        QString device;
        int number{};
        HorizonLightWorker* worker{};
        QPushButton* toggle{};
        QLabel* summary{};
    };

    static QString key(const QString& device) { return device.toLower(); }

public:
    // The attached card (worker 0) is remembered next to the card numbers, so that after an update it is the
    // attached one again and no card changes number (Fable audit of voie B, finding 6).
    void rememberAttached(const QString& device)
    {
        if (!gpuId(device)) return;
        auto numbers = savedNumbers();
        if (numbers.value(QStringLiteral("attached")).toString() == key(device)) return;
        numbers.insert(QStringLiteral("attached"), key(device));
        saveNumbers(numbers);
    }
    QString rememberedAttached() const
    {
        const auto device = savedNumbers().value(QStringLiteral("attached")).toString();
        return gpuId(device) ? device : QString{};
    }

private:
    QJsonObject savedNumbers() const
    {
        QFile file(QDir(m_state).filePath(QStringLiteral("card-workers.json")));
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.read(65536)).object() : QJsonObject{};
    }
    bool saveNumbers(const QJsonObject& numbers) const
    {
        QSaveFile out(QDir(m_state).filePath(QStringLiteral("card-workers.json")));
        return out.open(QIODevice::WriteOnly) && out.write(QJsonDocument(numbers).toJson(QJsonDocument::Compact)) >= 0
               && out.commit();
    }

    // The card's number on this computer: kept per GPU UUID; a new card takes the smallest free one (1..63).
    int cardNumber(const QString& device)
    {
        auto numbers = savedNumbers();
        const auto saved = numbers.value(key(device));
        if (saved.isDouble() && saved.toInt() >= 1 && saved.toInt() < 64) return saved.toInt();
        QSet<int> used;
        for (auto it = numbers.begin(); it != numbers.end(); ++it)
            if (it.value().isDouble()) used.insert(it.value().toInt());
        int number = 1;
        while (number < 64 && used.contains(number)) ++number;
        if (number >= 64) return 0;
        numbers.insert(key(device), number);
        return saveNumbers(numbers) ? number : 0;
    }

    QString m_root, m_state, m_genesis;
    QWidget m_hidden;  // never shown; owns the per-card toggles and labels
    std::map<QString, Card> m_workers;
};

}  // namespace pgn::app
