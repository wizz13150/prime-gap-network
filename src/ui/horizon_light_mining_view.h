#pragma once

#include "wallet/ticket_atlas_snapshot.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QTimer>
#include <QUuid>
#include <cmath>
#include <functional>
#include <limits>

namespace pgn::ui {

class HorizonLightMiningPresentation final : public QObject {
public:
    explicit HorizonLightMiningPresentation(QObject* owner) : QObject(owner)
    {
        auto* timer = new QTimer(this);
        timer->setInterval(1000);
        connect(timer, &QTimer::timeout, this, [this] {
            if (sampleAge_.isValid() && sampleAge_.hasExpired(10000)) {
                sampleAge_.invalidate();
                clearLiveMeasurements();
                if (auditFrame_.isEmpty()) frame_.insert("sample_stale", true);
                else {
                    auditFrame_.insert("sample_stale", true);
                    for (const auto* key : {"speed_rate", "average_rate", "compute_tests_rate", "eta_rate"}) auditFrame_.remove(key);
                }
                notify();
            }
        });
        timer->start();
    }

    void start() {
        active_ = true;
        auditFrame_ = {};
        epoch_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        resumed_ = true;
        atRest();
    }
    void stop() { active_ = false; auditFrame_ = {}; atRest(); }
    bool active() const { return active_; }
    QString epoch() const { return epoch_; }
    QJsonObject observation() const { return auditFrame_.isEmpty() ? frame_ : auditFrame_; }
    std::function<void()> changed;

    bool present(const QJsonObject& data, const QString& expectedRequest, bool allowNewTicket = true)
    {
        const auto phase = data.value("phase").toString();
        if (phase != "computing" && phase != "computed" && phase != "staged") return false;
        const auto ticket = data.value("ticket_id").toString();
        const auto request = data.value("request_id").toString();
        const auto start = data.value("start").toString();
        const auto end = data.value("end").toString();
        if (!expectedRequest.isEmpty() && (!request.isEmpty() || frame_.isEmpty()) && request != expectedRequest)
            return false;
        try {
            if (frame_.isEmpty() || (!ticket.isEmpty() && frame_.value("ticket_id") != ticket)) {
                if ((!allowNewTicket && !frame_.isEmpty()) || !validHash(ticket) || !validHash(request) ||
                        wallet::atlasInteger(start) >= wallet::atlasInteger(end))
                    return false;
                frame_ = {{"ticket_id", ticket}, {"request_id", request}, {"start", start}, {"end", end},
                          {"work_role", "search"}};
                resetSample();
            } else {
                for (const auto* key : {"ticket_id", "request_id", "start", "end"})
                    if (data.contains(key) && data.value(key) != frame_.value(key)) return false;
            }
            const auto previous = frame_.value("phase").toString();
            if ((previous == "staged" && phase != previous) || (previous == "computed" && phase == "computing"))
                return false;
            const wallet::AtlasInteger width =
                wallet::atlasInteger(frame_.value("end")) - wallet::atlasInteger(frame_.value("start"));
            const auto positions = data.value("positions");
            if (positions.isString() && (!data.contains("positions_total") ||
                    wallet::atlasInteger(data.value("positions_total")) == width)) {
                const auto done = wallet::atlasInteger(positions);
                const auto earlier = frame_.value("positions");
                if (done <= width && (resumed_ || !earlier.isString() || done >= wallet::atlasInteger(earlier))) {
                    resumed_ = false; // a ticket goes on from its last save, which can be behind what was shown
                    frame_.insert("positions", positions);
                    frame_.insert("positions_total", QString::fromStdString(width.str()));
                    if (phase == "computing") observeRate(data.value("sample_unix_ms").toInteger(-1), positions.toString());
                }
            }
        } catch (const std::exception&) {
            return false;
        }
        frame_.insert("phase", phase);
        frame_.remove("sample_stale");
        // A missing stopwatch sample must never reuse the previous presentation value.
        frame_.remove("ticket_search_elapsed_ns");
        for (const auto* key : {"ticket_number", "tests", "compute_time_ns", "ticket_search_elapsed_ns"})
            if (data.value(key).isString() && data.value(key).toString().size() <= 32)
                frame_.insert(key, data.value(key));
        for (const auto* key : {"speed_rate", "average_rate", "compute_tests_rate", "target_merit"}) {
            const auto measured = data.value(key).toDouble(-1);
            if (std::isfinite(measured) && measured >= 0) frame_.insert(key, measured);
        }
        const auto etaRate = data.value("eta_rate").toDouble(-1);
        if (phase == "computing" && std::isfinite(etaRate) && etaRate > 0)
            frame_.insert("eta_rate", etaRate);
        else
            frame_.remove("eta_rate");
        const auto scope = data.value("result_scope").toObject();
        const auto stats = scope.value("statistics").toObject();
        if (stats.value("count_total").isDouble() && scope.value("best").isArray() &&
                scope.value("recent").isArray() && scope.value("best").toArray().size() <= 15 &&
                scope.value("recent").toArray().size() <= 15)
            frame_.insert("result_scope", scope);
        const auto device = data.value("device").toString().trimmed();
        if (!device.isEmpty() && device.size() <= 120 && !device.contains(QChar::LineFeed) &&
                !device.contains(QChar::CarriageReturn))
            frame_.insert("device", device);
        const auto load = data.value("gpu_utilization").toDouble(-1);
        if (phase == "computing") {
            if (std::isfinite(load) && load >= 0 && load <= 100) frame_.insert("gpu_utilization", load);
            else frame_.remove("gpu_utilization");
            sampleAge_.start();
        } else {
            sampleAge_.invalidate();
            clearLiveMeasurements();
        }
        const auto seconds = data.value("gpu_seconds").toDouble(-1);
        if (phase != "computing" && std::isfinite(seconds) && seconds > 0)
            frame_.insert("gpu_seconds", seconds);
        const auto completedTime = data.value("completed_compute_time_ns").toString();
        bool durationOk = false;
        const auto duration = completedTime.toLongLong(&durationOk);
        if (phase != "computing" && durationOk && duration > 0 && QString::number(duration) == completedTime)
            frame_.insert("completed_compute_time_ns", completedTime);
        if (phase != "computing" && validHash(data.value("report_root").toString()))
            frame_.insert("report_root", data.value("report_root"));
        auditFrame_ = {};
        if (data.value("audit_service").isObject()) frame_.insert("audit_service", data.value("audit_service"));
        notify();
        return true;
    }

    void presentAudit(const QJsonObject& data)
    {
        if (!active_) return;
        const auto phase = data.value("phase");
        const auto ticket = data.value("ticket_id").toString();
        if (!validHash(ticket) || !validHash(data.value("request_id").toString())) return;
        if (phase == "audit_closed") {
            if (auditFrame_.value("ticket_id") == ticket) { auditFrame_ = {}; resetSample(); notify(); }
            return;
        }
        if (phase != "audit_computing" && phase != "audit_computed") return;
        try {
            const auto total = wallet::atlasInteger(data.value("positions_total"));
            const auto done = wallet::atlasInteger(data.value("positions"));
            if (total <= 0 || done > total || (phase == "audit_computed" && done != total)) return;
            if (auditFrame_.value("ticket_id") == ticket &&
                    done < wallet::atlasInteger(auditFrame_.value("positions"))) return;
        } catch (const std::exception&) { return; }
        auditFrame_ = data;
        auditFrame_.insert("phase", phase == "audit_computed" ? "computed" : "computing");
        auditFrame_.insert("progress_scope", "audit");
        if (phase == "audit_computing") sampleAge_.start();
        else sampleAge_.invalidate();
        notify();
    }

    static QString nativeTicketId(const QString& ticket)
    {
        if (!validHash(ticket)) return {};
        // Core displays the uint256 identity in the reverse of the engine's on-disk ticket order.
        auto native = QByteArray::fromHex(ticket.toLatin1());
        std::reverse(native.begin(), native.end());
        return QString::fromLatin1(native.toHex());
    }

    static QJsonObject retainedReport(const QString& state, const QString& genesis, const QJsonObject& frame)
    {
        const auto nativeTicket = nativeTicketId(frame.value("ticket_id").toString());
        if (nativeTicket.isEmpty() || !validHash(frame.value("report_root").toString())) return {};
        const auto path = QDir(state).filePath("tickets/"+nativeTicket+"/network-report.json");
        const QFileInfo info(path);
        QFile file(path);
        constexpr qint64 limit = 65537;
        if (!info.isFile() || info.isSymLink() || info.size()>limit || !file.open(QIODevice::ReadOnly)) return {};
        const auto bytes = file.read(limit+1);
        if (bytes.size()>limit) return {};
        return reportScope(QJsonDocument::fromJson(bytes).object(), genesis, frame);
    }

    static QJsonObject reportScope(const QJsonObject& sealed, const QString& genesis, const QJsonObject& frame)
    {
        const auto nativeTicket = nativeTicketId(frame.value("ticket_id").toString());
        const auto root = frame.value("report_root").toString();
        if (nativeTicket.isEmpty() || !validHash(root) || !validHash(frame.value("request_id").toString())) return {};
        const auto body = sealed.value("body").toObject();
        const auto computed = body.value("computed").toObject();
        if (sealed.value("scientific_accepted") != QJsonValue(false) || sealed.value("report_root") != root ||
            body.value("schema") != "PGN_NETWORK_RANGE_REPORT_V1" || body.value("genesis") != genesis ||
            body.value("request_id") != frame.value("request_id") || body.value("issue_context") != frame.value("request_id") ||
            body.value("ticket") != nativeTicket || computed.value("ticket_id") != nativeTicket ||
            computed.value("schema") != "PGN_HORIZON_COMPUTED_REPORT_V1" || computed.value("start") != frame.value("start") ||
            computed.value("end") != frame.value("end")) return {};
        const auto canonical = QJsonDocument(body).toJson(QJsonDocument::Compact);
        if (QString::fromLatin1(QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex()) != root)
            return {};
        try {
            const auto start = wallet::atlasInteger(computed.value("start"));
            const auto end = wallet::atlasInteger(computed.value("end"));
            const auto positions = wallet::atlasInteger(computed.value("positions"));
            if (positions <= 0 || positions != end-start) return {};
            const auto counts = computed.value("counts").toArray();
            const auto supplied = computed.value("best").toArray();
            if (counts.size()!=100 || supplied.size()>100) return {};
            wallet::AtlasInteger count{};
            for (const auto& size : counts) count += wallet::atlasInteger(size);
            if (count<supplied.size() || count>std::numeric_limits<qint64>::max()) return {};
            QJsonArray best;
            QSet<QString> seen;
            for (const auto& item : supplied) {
                auto gap = item.toObject();
                const auto lower = wallet::atlasInteger(gap.value("lower_prime"));
                const auto upper = wallet::atlasInteger(gap.value("upper_prime"));
                const auto length = gap.value("gap").toInteger(-1);
                const auto key = gap.value("lower_prime").toString();
                if (lower<start || lower>=end || lower<=1 || (lower&1)==0 || length<=0 ||
                    length>std::numeric_limits<int>::max() || length%2 || upper-lower!=length ||
                    seen.contains(key)) return {};
                seen.insert(key);
                gap.insert("merit", QString::number(length/std::log(lower.convert_to<double>()), 'g', 17));
                best.append(gap);
            }
            QJsonObject scope{{"best", best}, {"statistics", QJsonObject{{"count_total", QString::fromStdString(count.str())}}},
                              {"positions", computed.value("positions")}};
            const double numerator = body.value("target_numerator").toString().toDouble();
            const double denominator = body.value("target_denominator").toString().toDouble();
            if (numerator>0 && denominator>0 && std::isfinite(numerator/denominator))
                scope.insert("target_merit", numerator/denominator);
            return scope;
        } catch (const std::exception&) {
            return {};
        }
    }

private:
    static bool validHash(const QString& value)
    {
        static const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
        return hash.match(value).hasMatch() && value != QString(64, '0');
    }

    void observeRate(qint64 time, const QString& positions)
    {
        if (time <= 0 || time <= sampleTime_) return;
        bool valid{};
        const auto done = positions.toULongLong(&valid);
        if (!valid) return;
        if (sampleTime_>0 && time-sampleTime_<=10000 && done>=samplePositions_)
            frame_.insert("speed_rate", (done-samplePositions_)*1000.0/(time-sampleTime_));
        else frame_.remove("speed_rate");
        sampleTime_=time;
        samplePositions_=done;
    }

    // The miner is not at work: what an unfinished ticket had measured stays, as measures of before.
    void atRest() {
        if (frame_.value("phase") == "computing") frame_.insert("sample_stale", true);
        clearLiveMeasurements();
        resetSample();
        notify();
    }
    void clearLiveMeasurements() {
        for (const auto* key : {"gpu_utilization", "speed_rate", "average_rate", "compute_tests_rate", "eta_rate"})
            frame_.remove(key);
    }
    QString epoch_;
    bool resumed_{};
    void resetSample() { sampleAge_.invalidate(); sampleTime_ = 0; samplePositions_ = 0; }
    void notify() { if (changed) changed(); }

    bool active_{};
    QElapsedTimer sampleAge_;
    qint64 sampleTime_{};
    quint64 samplePositions_{};
    QJsonObject frame_;
    QJsonObject auditFrame_;
};

} // namespace pgn::ui
