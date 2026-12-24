#pragma once
#include "social/social_mining_operator.h"
#include <pgn/nativeaddresspolicy.h>
#include <QByteArray>
#include <QCryptographicHash>
#include <QString>

// Tells while the user types whether a text is an address of this network, without a node. The wallet that pays still
// checks the address itself before the review: this only makes the answer immediate, in both wallets.
namespace pgn::wallet {
enum class AddressState { Empty, NotAnAddress, OtherNetwork, Damaged, Valid };
struct AddressCheck {
    AddressState state{AddressState::Empty};
    QString script; // the coins' destination: two spellings of one address have the same script
    bool valid() const { return state == AddressState::Valid; }
};

// Base58Check: the short spelling of a key-hash address ("PGN…" and "tpgn…" without the 1).
inline QByteArray decodeBase58Check(const QString& text)
{
    static const QByteArray alphabet("123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz");
    if (text.isEmpty() || text.size() > 64) return {};
    QByteArray bytes;
    for (const auto letter : text) {
        int carry = letter.unicode() < 128 ? int(alphabet.indexOf(char(letter.unicode()))) : -1;
        if (carry < 0) return {};
        for (qsizetype i = bytes.size() - 1; i >= 0; --i) {
            carry += 58 * quint8(bytes[i]);
            bytes[i] = char(carry & 0xff);
            carry >>= 8;
        }
        while (carry) { bytes.prepend(char(carry & 0xff)); carry >>= 8; }
    }
    for (qsizetype i = 0; i < text.size() && text[i] == u'1'; ++i) bytes.prepend('\0');
    if (bytes.size() < 5) return {};
    const auto body = bytes.first(bytes.size() - 4);
    const auto sum = QCryptographicHash::hash(QCryptographicHash::hash(body, QCryptographicHash::Sha256), QCryptographicHash::Sha256);
    return sum.first(4) == bytes.last(4) ? body : QByteArray{};
}
inline QString addressScript(const QString& address, const core::NativeAddressPolicy& policy)
{
    if (const auto script = social::segwitV0Script(address, QString::fromStdString(policy.hrp)); !script.isEmpty()) return script;
    if (!policy.keyhash_alias) return {};
    const auto& version = policy.keyhash_alias->version;
    const auto body = decodeBase58Check(address);
    const QByteArray prefix(reinterpret_cast<const char*>(version.data()), qsizetype(version.size()));
    return body.size() == prefix.size() + 20 && body.startsWith(prefix)
        ? QStringLiteral("0014") + QString::fromLatin1(body.mid(prefix.size()).toHex()) : QString{};
}
inline AddressCheck checkAddress(const QString& typed, bool testnet)
{
    const auto text = typed.trimmed();
    if (text.isEmpty()) return {};
    const auto mine = testnet ? core::PgnTestnetAddressPolicy() : core::BasePgnAddressPolicy();
    const auto other = testnet ? core::BasePgnAddressPolicy() : core::PgnTestnetAddressPolicy();
    if (const auto script = addressScript(text, mine); !script.isEmpty()) return {AddressState::Valid, script};
    if (!addressScript(text, other).isEmpty()) return {AddressState::OtherNetwork, {}};
    // "tpgn" or "PGN" followed by enough letters was meant to be an address; "Robert" was not.
    const auto start = QString::fromStdString(mine.keyhash_alias->required_namespace);
    return {text.startsWith(start, Qt::CaseInsensitive) && text.size() >= 20 ? AddressState::Damaged : AddressState::NotAnAddress, {}};
}
// An address copied from a mail or a page can be cut by spaces and line breaks, seen or not: no address holds any.
inline QString bareAddress(QString text)
{
    text.removeIf([](QChar letter) { return letter.isSpace() || letter.category() == QChar::Other_Control || letter.category() == QChar::Other_Format; });
    return text;
}
// The part of an address that is not the same for everybody: after "tpgn1q", or after "tpgn".
inline QString addressBody(const QString& address, bool testnet)
{
    const auto prefix = QString::fromStdString((testnet ? core::PgnTestnetAddressPolicy() : core::BasePgnAddressPolicy()).hrp);
    for (const auto& start : {prefix + "1q", prefix}) if (address.startsWith(start, Qt::CaseInsensitive)) return address.mid(start.size());
    return address;
}
// Two different addresses a hurried eye takes for one: the same first three and last three letters. Address poisoning
// copies at least 3 and 4 hexadecimal digits, that is 28 bits (arXiv 2501.16681); these six letters are 30 bits, which
// two honest addresses share once in a billion.
// Two addresses with the same key look alike; empty for a text too short to be one.
inline QString addressLookKey(const QString& address, bool testnet)
{
    const auto body = addressBody(address.trimmed(), testnet);
    return body.size() > 6 ? (body.first(3) + body.last(3)).toLower() : QString{};
}
}
