#include "diagnostics/redaction.h"

#include <QDir>
#include <QHostAddress>
#include <QJsonArray>
#include <QSysInfo>

#include <functional>

namespace pgn::diagnostics {
namespace {

using Match = QRegularExpressionMatch;
constexpr auto ignoreCase = QRegularExpression::CaseInsensitiveOption;

QString replaced(const QString& text, const QRegularExpression& pattern,
                 const std::function<QString(const Match&)>& replacement)
{
    QString result;
    qsizetype end = 0;
    for (auto matches = pattern.globalMatch(text); matches.hasNext();) {
        const auto match = matches.next();
        result += QStringView(text).mid(end, match.capturedStart() - end);
        result += replacement(match);
        end = match.capturedEnd();
    }
    return end == 0 ? text : result + QStringView(text).mid(end);
}

// Telling a key from an ordinary word or path needs mixed characters.
bool looksEncoded(const QString& run)
{
    int lower = 0, upper = 0, digits = 0, separators = 0;
    for (const auto character : run) {
        if (character.isLower()) ++lower;
        else if (character.isUpper()) ++upper;
        else if (character.isDigit()) ++digits;
        else if (character == '/' || character == '-' || character == '_') ++separators;
    }
    return lower && upper && digits && separators * 12 <= run.size();
}

QString withoutSecrets(QString text)
{
    static const QRegularExpression pem("-----BEGIN [^-\\r\\n]+-----.*?(?:-----END [^-\\r\\n]+-----|\\z)",
                                        QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression coreCookie("__cookie__\\s*:\\s*\\S+");
    static const QRegularExpression urlLogin("(\\b[a-z][a-z0-9+.-]*://)[^/@\\s\"']+@", ignoreCase);
    static const QRegularExpression urlQuery("(\\bhttps?://[^\\s?\"'<>]+)\\?[^\\s\"'<>]*", ignoreCase);
    static const QRegularExpression scheme("\\b(bearer|basic)\\s+[A-Za-z0-9+/=._~-]{8,}", ignoreCase);
    // A named secret hides the rest of its line: a passphrase may hold spaces.
    static const QRegularExpression named(
        "((?:proxy-)?authorization|cookie|pass(?:word|wd|phrase)|\\bpwd|secret|private[ _-]?key|privkey|"
        "api[ _-]?key|token|rpcauth|rpcuser|seed(?:[ _-]?phrase)?|mnemonic|credentials?|nonces?|\\bwif)"
        "\\w*[\"']?\\s*(?:[:=]|\\bis\\b)[^\\r\\n]*",
        ignoreCase);
    static const QRegularExpression option(
        "(--?(?:rpcpassword|rpcauth|rpcuser|walletpassphrase|password|token|secret|privkey|cookie))[ =]+\\S+", ignoreCase);
    static const QRegularExpression base58("(?<![A-Za-z0-9+/])[1-9A-HJ-NP-Za-km-z]{50,120}(?![A-Za-z0-9+/])");
    static const QRegularExpression encoded("(?<![A-Za-z0-9+/_-])[A-Za-z0-9+/_-]{60,}={0,2}");
    static const QRegularExpression hexadecimal("(?<![A-Za-z0-9])[0-9a-fA-F]{33,}(?![A-Za-z0-9])");
    static const QRegularExpression bech32(
        "\\b([a-z]{2,8}1)([qpzry9x8gf2tvdw0s3jn54khce6mua7l]{20,90})\\b");
    // A recovery phrase is at least twelve short words in a row. Common words
    // that never belong to one keep ordinary sentences readable.
    static const QRegularExpression phrase(
        "(?<![\\w])(?:(?!(?:the|for|and|was|not|are|from|has|with|its|but|after)\\b)[a-z]{3,8}[ ,]+){11,}[a-z]{3,8}\\b");

    text.replace(pem, "<key removed>");
    text.replace(coreCookie, "<cookie removed>");
    text.replace(urlLogin, "\\1<login removed>@");
    text.replace(urlQuery, "\\1?<query removed>");
    text.replace(scheme, "\\1 <removed>");
    text.replace(option, "\\1 <removed>");
    text.replace(named, "\\1 <removed>");
    text.replace(phrase, "<words removed>");
    text = replaced(text, hexadecimal, [](const Match& match) {
        const auto run = match.captured();
        return run.size() > 64 ? QStringLiteral("<data removed>") : run.left(10) + QChar(0x2026);
    });
    text = replaced(text, bech32, [](const Match& match) {
        return match.captured(1) + match.captured(2).left(5) + QChar(0x2026) + match.captured(2).right(4);
    });
    const auto blob = [](const Match& match) {
        return looksEncoded(match.captured()) ? QStringLiteral("<data removed>") : match.captured();
    };
    text = replaced(text, base58, blob);
    return replaced(text, encoded, blob);
}

} // namespace

Redactor::Redactor(const QStringList& localNames)
{
    // Short or generic account names would damage ordinary words.
    static const QStringList generic{"user", "users", "admin", "administrator", "owner", "guest", "public", "default",
                                     "miner", "mining", "horizon", "pgn", "core", "gpu", "cpu", "light", "worker",
                                     "node", "test", "system", "local", "root", "home", "desktop", "windows", "laptop"};
    for (const auto& name : localNames) {
        if (name.size() < 3 || generic.contains(name, Qt::CaseInsensitive)) continue;
        // The first label of a domain is a configured node, not a person.
        names_.append(QRegularExpression("(?<![\\w.-])" + QRegularExpression::escape(name) +
                                             "(?![\\w]|-\\w|\\.[a-z0-9-]+\\.[a-z])", ignoreCase));
    }
}

QStringList Redactor::currentNames()
{
    QStringList names{QSysInfo::machineHostName(), QDir::home().dirName()};
    for (const auto* variable : {"USERNAME", "USER", "COMPUTERNAME"}) names.append(qEnvironmentVariable(variable));
    names.removeDuplicates();
    return names;
}

QString Redactor::address(const QString& text) const
{
    const QHostAddress host(text);
    if (host.isNull() || host.isLoopback() || host == QHostAddress::Any || host == QHostAddress::AnyIPv6) return text;
    const QMutexLocker lock(&mutex_);
    auto& number = addresses_[host.toString()];
    if (!number) number = int(addresses_.size());
    return QStringLiteral("<ip-%1>").arg(number);
}

QString Redactor::people(QString text) const
{
    static const QRegularExpression profile(
        "([a-z]:[\\\\/]+(?:users|documents and settings)[\\\\/]+)"
        "(?:[^\\\\/\"'\\r\\n<>|:*?]{1,64}(?=[\\\\/])|[^\\\\/\"'\\s<>|:*?]+)", ignoreCase);
    static const QRegularExpression home("((?<![\\w.])/(?:home|Users)/)[^/\\s\"'<>|:*?]+");
    static const QRegularExpression share("(?<![\\w:\\\\])(\\\\\\\\{1,3})[A-Za-z0-9_.-]+(?=\\\\)");
    static const QRegularExpression mail("[A-Za-z0-9._%+-]+@(?=[A-Za-z0-9-]+\\.)[A-Za-z0-9.-]+");
    static const QRegularExpression mac("(?<![\\w:-])(?:[0-9a-f]{2}[:-]){5}[0-9a-f]{2}(?![\\w:-])", ignoreCase);
    static const QRegularExpression ipv6("(?<![\\w:.])(?:[0-9a-f]{0,4}:){2,7}(?:[0-9a-f]{1,4}|(?:\\d{1,3}\\.){3}\\d{1,3})?(?![\\w:])",
                                         ignoreCase);
    static const QRegularExpression ipv4("(?<![\\w.])(?:\\d{1,3}\\.){3}\\d{1,3}(?![\\w]|\\.\\d)");

    text.replace(profile, "\\1<user>");
    text.replace(home, "\\1<user>");
    text.replace(share, "\\1<computer>");
    text.replace(mail, "<mail>");
    text.replace(mac, "<mac>");
    const auto hide = [this](const Match& match) { return address(match.captured()); };
    text = replaced(text, ipv6, hide);
    text = replaced(text, ipv4, hide);
    for (const auto& name : names_) text.replace(name, "<name>");
    return text;
}

QString Redactor::text(QString value) const
{
    return people(withoutSecrets(std::move(value)));
}

bool Redactor::secretField(const QString& name)
{
    static const QRegularExpression secret(
        "cookie|passw|passphrase|secret|private|privkey|mnemonic|seed|token|credential|authorization|api_?key|"
        "signature|nonce|salt|proof|opening|answer|dpapi|plaintext|payload|wif|gap_?table|chat|"
        "^(?:counts?|scopes?|best|recent|seal|record_pairs|result_scope|threshold_counts)$", ignoreCase);
    return secret.match(name).hasMatch();
}

QJsonValue Redactor::clean(const QJsonValue& value, bool full, int depth) const
{
    if (depth > 16) return {};
    if (value.isString()) return full ? text(value.toString()) : people(value.toString());
    if (value.isArray()) {
        QJsonArray result;
        for (const auto& item : value.toArray()) result.append(clean(item, full, depth + 1));
        return result;
    }
    if (!value.isObject()) return value;
    static const QRegularExpression version("\\A\\d+(?:\\.\\d+){1,4}\\z");
    QJsonObject result;
    const auto source = value.toObject();
    for (auto item = source.begin(); item != source.end(); ++item) {
        if (full && secretField(item.key())) continue;
        // A four-part version number is not an address.
        const bool plain = item.key().contains("version") && version.match(item.value().toString()).hasMatch();
        result.insert(full ? text(item.key()) : people(item.key()),
                      plain ? item.value() : clean(item.value(), full, depth + 1));
    }
    return result;
}

const Redactor& sharedRedactor()
{
    static const Redactor redactor;
    return redactor;
}

} // namespace pgn::diagnostics
