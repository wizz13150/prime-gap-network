#pragma once

#include <QHash>
#include <QJsonObject>
#include <QMutex>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace pgn::diagnostics {

// Everything the tester tool keeps or exports goes through here. Values that
// could be a secret are removed, identities of people are replaced, and public
// identifiers are shortened so that reports can still be matched.
class Redactor {
public:
    // Local names (account, computer) that must not leave this machine.
    explicit Redactor(const QStringList& localNames = currentNames());

    // For logs and messages: secrets, identities and long identifiers.
    QString text(QString value) const;
    // For structured data: also drops fields whose name announces a secret.
    QJsonObject object(const QJsonObject& value) const { return clean(value, true).toObject(); }
    QJsonValue value(const QJsonValue& value) const { return clean(value, true); }
    // Only account names, computer names, personal folders and addresses.
    // Public chain identifiers stay complete and no field is dropped.
    QJsonValue identities(const QJsonValue& value) const { return clean(value, false); }

    static bool secretField(const QString& name);
    static QStringList currentNames();

private:
    QJsonValue clean(const QJsonValue& value, bool full, int depth = 0) const;
    QString people(QString value) const;
    QString address(const QString& address) const;

    QList<QRegularExpression> names_;
    mutable QMutex mutex_;
    mutable QHash<QString, int> addresses_;
};

// Addresses keep the same number everywhere in one session.
const Redactor& sharedRedactor();

} // namespace pgn::diagnostics
