#pragma once
#include <QObject>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QElapsedTimer>
#include <QWidget>
#include "wallet/difficulty_history.h"
#include <atomic>
#include <memory>
#include <optional>
#include <utility>
#include <functional>
#include <vector>
namespace pgn::wallet {class CoreRuntime;}
template <class T> class QFutureWatcher;
namespace pgn::ui {
// Keep one bounded, verified in-memory snapshot for the wallet chart.
class NetworkMetricsHub final:public QObject {
public:
    using Reader=std::function<void(int,std::function<void(QJsonObject,QString)>)>;
    explicit NetworkMetricsHub(Reader,QObject* parent=nullptr);
    ~NetworkMetricsHub() override;
    void subscribe(QWidget*,std::function<void(const QJsonObject&,const QString&)>);
    void refresh();
    // The readings nobody asked for: while the node downloads its chain, one every CatchingUpPauseMs.
    void refreshQuietly();
    // While the node is catching up its tip changes many times a second, and each reading makes it recount the whole
    // chain with its lock held: reading at every tip slowed the first download from minutes to more than ten.
    static constexpr int CatchingUpPauseMs=30000;
    void observeTip(const QString& genesis,const QString& hash,qint64 height,bool catchingUp=false);
    void observeGatewaySearch(const QString& hash,const QJsonObject& sample);
    void setSpan(int);
    int span()const{return span_;}
    bool reading()const{return busy_;}
    bool hasSnapshot()const{return !snapshot_.isEmpty();}
    // The shortest period this source can answer: 86400 by default, 3600 for a local node.
    void setFinestSpan(int seconds);
    // The power of the cards at work at each of these times (network_power_feed.h). Every snapshot then carries it as
    // "power", at regular times up to now, and "power_now".
    std::function<std::vector<std::optional<double>>(const std::vector<qint64>&)> readPower;
    // Changes when the tickets behind that power change. With it, the power is only read again for new tickets, a new
    // block or a new minute (sooner when the curve itself has closer points): never at every reading of the chain.
    std::function<quint64()> powerRevision;
    int finestSpan()const{return finestSpan_;}
    // Difficulty of every block, read from the node's header archive when one exists.
    // Views draw it in place of the sampled difficulty; without it nothing changes.
    void observeDifficultyArchive(const QString& file,const pgn::wallet::DifficultySummary&);
    void setBlockDifficulty(std::shared_ptr<const pgn::wallet::DifficultySeries>);
    std::shared_ptr<const pgn::wallet::DifficultySeries> blockDifficulty()const{return blockDifficulty_;}
private:
    bool eventFilter(QObject*,QEvent*) override;
    void notifySubscribers();
    void addPower(QJsonObject& snapshot);
    struct Power {QJsonArray points,readings;quint64 revision{};qint64 round{};} power_;
    struct Subscriber {QPointer<QWidget> owner;std::function<void(const QJsonObject&,const QString&)> receive;};
    Reader reader_;QTimer timer_;QJsonObject snapshot_;QString error_;std::vector<Subscriber> subscribers_;
    QElapsedTimer lastDispatch_;
    QElapsedTimer gatewaySearchAge_;
    QString gatewaySearchTip_;
    QJsonObject gatewaySearch_;
    QString genesis_,tipHash_;
    qint64 tipHeight_{-1};bool catchingUp_{};
    quint64 branchGeneration_{};
    int span_{604800},finestSpan_{86400};bool busy_{},pending_{};
    qint64 chainSeconds_{-1};
    std::shared_ptr<const pgn::wallet::DifficultySeries> blockDifficulty_;
    QFutureWatcher<pgn::wallet::DifficultySeries>* archiveReader_{};
    std::shared_ptr<std::atomic_bool> archiveCancel_=std::make_shared<std::atomic_bool>(false);
    std::optional<std::pair<QString,pgn::wallet::DifficultySummary>> archivePending_;
};
QWidget* createNetworkMetricsView(NetworkMetricsHub*);
}
