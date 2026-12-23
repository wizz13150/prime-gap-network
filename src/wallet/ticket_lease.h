#pragma once
#include <QtGlobal>

namespace pgn::wallet {

// How long a ticket stays reserved: two hours when issued from this time on (Alex, 23 Dec 2026), one hour before.
// 0: not delivered yet, one hour for all. The same time as TWO_HOURS_FROM in src/engine/gold/gold_chain_rules.py and
// TwoHoursFrom551f12d3 in Core (tests/test_deux_heures.py checks it).
inline constexpr qint64 TwoHoursFrom = 1798110000;
inline constexpr qint64 reservedSeconds(qint64 issued, qint64 change = TwoHoursFrom)
{
    return change > 0 && issued >= change ? 7200 : 3600;
}

}  // namespace pgn::wallet
