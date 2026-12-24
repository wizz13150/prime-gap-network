#pragma once
#include "wallet/currency_units.h"
#include <QByteArray>
#include <QCryptographicHash>
#include <QHash>
#include <QList>
#include <QString>
#include <QtEndian>
#include <optional>

// The fee of a payment that PGN Core prepared, read in the payment itself (BIP 174, version 0): what its coins hold less
// what it pays. Core puts beside each coin the whole transaction it comes from. For a reward that is the first
// transaction of a Gold block, with every rosette and report of that block: 300 KB once a node has turned it into text,
// and up to 3.5 MB. So it is read here, as it stands, and nothing is asked again.
namespace pgn::wallet {
namespace prepared {
class Reader {
public:
    explicit Reader(QByteArrayView bytes) : rest_(bytes) {}
    bool good() const { return good_; }
    bool finished() const { return rest_.isEmpty(); }
    QByteArrayView take(quint64 count)
    {
        if (!good_ || count > quint64(rest_.size())) { good_ = false; return {}; }
        const auto part = rest_.first(qsizetype(count));
        rest_ = rest_.sliced(qsizetype(count));
        return part;
    }
    template<typename T> T number()
    {
        const auto part = take(sizeof(T));
        return good_ ? qFromLittleEndian<T>(part.data()) : T{};
    }
    quint64 length()
    {
        const auto first = number<quint8>();
        return first < 253 ? first : first == 253 ? number<quint16>() : first == 254 ? number<quint32>() : number<quint64>();
    }
    QByteArrayView field() { return take(length()); }
private:
    QByteArrayView rest_;
    bool good_ = true;
};
struct Coin { QByteArray transaction; quint32 output{}; };
struct Transaction { QList<Coin> coins; QList<qint64> outputs; };
inline bool money(qint64 atoms) { return atoms >= 0 && atoms <= core::PGN_MAX_SUPPLY_ATOMIC; }
// As Core writes it here: without its signatures.
inline std::optional<Transaction> transaction(QByteArrayView bytes)
{
    Reader in(bytes);
    Transaction found;
    in.take(4);
    for (auto left = in.length(); in.good() && left; --left) {
        Coin coin{in.take(32).toByteArray(), in.number<quint32>()};
        in.field();
        in.take(4);
        found.coins.append(std::move(coin));
    }
    for (auto left = in.length(); in.good() && left; --left) {
        found.outputs.append(in.number<qint64>());
        in.field();
        if (!money(found.outputs.last())) return {};
    }
    in.take(4);
    if (!in.good() || !in.finished() || found.coins.isEmpty() || found.outputs.isEmpty()) return {};
    return found;
}
// One group of the payment: its fields until the empty key. A key that comes twice is refused.
inline std::optional<QHash<QByteArray, QByteArrayView>> group(Reader& in)
{
    QHash<QByteArray, QByteArrayView> fields;
    while (true) {
        const auto key = in.field();
        if (!in.good()) return {};
        if (key.isEmpty()) return fields;
        const auto value = in.field();
        if (!in.good() || fields.contains(key.toByteArray())) return {};
        fields.insert(key.toByteArray(), value);
    }
}
inline QByteArray identity(QByteArrayView transaction)
{
    return QCryptographicHash::hash(QCryptographicHash::hash(transaction, QCryptographicHash::Sha256), QCryptographicHash::Sha256);
}
}

// Empty when one amount cannot be read or proven: a payment is never reviewed on a guess.
inline std::optional<qint64> preparedFee(const QString& base64)
{
    using namespace prepared;
    const auto decoded = QByteArray::fromBase64Encoding(base64.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) return {};
    Reader in(*decoded);
    if (in.take(5) != QByteArrayView("psbt\xff", 5)) return {};
    const auto global = group(in);
    if (!global) return {};
    const auto payment = transaction(global->value(QByteArray(1, '\0')));
    if (!payment) return {};
    qint64 spent = 0, paid = 0;
    for (const auto& coin : payment->coins) {
        const auto held = group(in);
        if (!held) return {};
        qint64 amount = -1;
        if (const auto whole = held->value(QByteArray(1, '\0')); !whole.isEmpty()) {
            // The transaction it comes from, which is the one named by the payment, or its amounts prove nothing.
            const auto source = transaction(whole);
            if (!source || identity(whole) != coin.transaction || coin.output >= quint32(source->outputs.size())) return {};
            amount = source->outputs[coin.output];
        } else if (const auto alone = held->value(QByteArray(1, '\1')); !alone.isEmpty()) {
            Reader output(alone);
            amount = output.number<qint64>();
            output.field();
            if (!output.good() || !output.finished()) return {};
        }
        if (!money(amount) || !money(spent += amount)) return {};
    }
    for (const auto amount : payment->outputs) if (!money(paid += amount)) return {};
    return spent >= paid ? std::optional(spent - paid) : std::nullopt;
}
}
