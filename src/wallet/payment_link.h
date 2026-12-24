#pragma once
#include "wallet/exact_rpc_money.h"
#include <QString>
#include <QStringList>
#include <QUrl>
#include <optional>

// A payment asked by a link, in the form of Bitcoin's BIP 21: "pgn:ADDRESS?amount=2.5&message=Bread". It only fills a
// form: whoever pays reviews it as any payment.
namespace pgn::wallet {
struct PaymentLink {
    QString address;
    std::optional<qint64> amount;
    QString message; // what it is for
};
inline QString paymentLinkText(const PaymentLink& link)
{
    QStringList fields;
    if (link.amount) fields.append("amount=" + formatAtomicPgn(*link.amount, true));
    if (!link.message.isEmpty()) fields.append("message=" + QString::fromLatin1(QUrl::toPercentEncoding(link.message)));
    return "pgn:" + link.address + (fields.isEmpty() ? QString{} : "?" + fields.join('&'));
}
inline bool isPaymentLink(const QString& text) { return text.trimmed().startsWith("pgn:", Qt::CaseInsensitive); }
// Empty when the link is damaged, or asks for something this version does not know ("req-…"): never half understood.
inline std::optional<PaymentLink> readPaymentLink(const QString& typed)
{
    const auto text = typed.trimmed();
    if (!isPaymentLink(text) || text.size() > 4096) return {};
    PaymentLink link{text.section('?', 0, 0).sliced(4), {}, {}};
    if (link.address.startsWith("//")) link.address.remove(0, 2); // added by some programs
    for (const auto& field : text.section('?', 1).split('&', Qt::SkipEmptyParts)) {
        const auto key = field.section('=', 0, 0), value = field.section('=', 1);
        if (key.startsWith("req-")) return {};
        if (key == "amount") {
            const auto amount = parsePgnTransfer(value);
            if (!amount || *amount <= 0 || link.amount) return {};
            link.amount = amount;
        }
        if (key == "message") link.message = QUrl::fromPercentEncoding(value.toUtf8());
    }
    return link;
}
}
