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
    {"", 0},  // WORKER_TICKETS_FROM entries go here, one per genesis: {"<genesis hex>", <unix time>},
};
inline qint64 workerTicketsFrom(const QString& genesis)
{
    for (const auto& entry : workerTicketsActivations)
        if (entry.issued > 0 && genesis.compare(QLatin1String(entry.genesis), Qt::CaseInsensitive) == 0) return entry.issued;
    return 0;
}

class HorizonCardWorkers final : public QObject
{
public:
    HorizonCardWorkers(QObject* parent, QString root, QString state, QString genesis)
        : QObject(parent), m_root(std::move(root)), m_state(std::move(state)), m_genesis(std::move(genesis)) {}

    std::function<QProcessEnvironment()> environment;                        // the attached worker's launch environment
    std::function<void(const QString& device, const QJsonObject& packet)> onObservation;
    std::function<void(const QString& device)> onChanged;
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
        if (architecture != 86 && architecture != 89 && architecture != 120) return QStringLiteral("GPU not supported");
        if (!environment) return QStringLiteral("No miner environment");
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
            auto* worker = new HorizonLightWorker(this, m_root, m_state, m_genesis, toggle, summary, env, std::nullopt);
            const QString id = device;
            worker->onObservation = [this, id](const QJsonObject& packet) { if (onObservation) onObservation(id, packet); };
            worker->onFinished = [this, id] {
                if (onChanged) onChanged(id);
                if (!anyRunning() && onAllStopped) onAllStopped();
            };
            worker->canReconnect = [this] { return !canReconnect || canReconnect(); };
            worker->onStarted = [this, id] { if (onChanged) onChanged(id); };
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
        // Workers first: each one still refers to its toggle and label, which m_hidden owns.
        for (auto& [id, card] : m_workers) delete card.worker;
        m_workers.clear();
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

    // The card's number on this computer: kept per GPU UUID; a new card takes the smallest free one (1..63).
    int cardNumber(const QString& device)
    {
        const auto path = QDir(m_state).filePath(QStringLiteral("card-workers.json"));
        QJsonObject numbers;
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) numbers = QJsonDocument::fromJson(file.read(65536)).object();
        file.close();
        const auto saved = numbers.value(key(device));
        if (saved.isDouble() && saved.toInt() >= 1 && saved.toInt() < 64) return saved.toInt();
        QSet<int> used;
        for (auto it = numbers.begin(); it != numbers.end(); ++it)
            if (it.value().isDouble()) used.insert(it.value().toInt());
        int number = 1;
        while (number < 64 && used.contains(number)) ++number;
        if (number >= 64) return 0;
        numbers.insert(key(device), number);
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly) || out.write(QJsonDocument(numbers).toJson(QJsonDocument::Compact)) < 0
            || !out.commit())
            return 0;
        return number;
    }

    QString m_root, m_state, m_genesis;
    QWidget m_hidden;  // never shown; owns the per-card toggles and labels
    std::map<QString, Card> m_workers;
};

}  // namespace pgn::app
