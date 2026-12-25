#pragma once

#include <QDateTime>
#include <QLocale>

namespace pgn::ui {

inline QString walletDateText(const QDateTime& value)
{
    if (!value.isValid()) return {};
    const auto local = value.toLocalTime();
    const auto format = local.date().year() == QDate::currentDate().year()
        ? QStringLiteral("d MMM, HH:mm") : QStringLiteral("d MMM yyyy, HH:mm");
    return QLocale(QLocale::English, QLocale::UnitedKingdom).toString(local, format);
}

inline QString walletDateText(qint64 epochSeconds)
{
    return epochSeconds > 0 ? walletDateText(QDateTime::fromSecsSinceEpoch(epochSeconds)) : QString{};
}

} // namespace pgn::ui
