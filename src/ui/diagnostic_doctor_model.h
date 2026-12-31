#pragma once
// Diagnostic tab · what the "doctor" view says (study of 9 Dec 2026, sections 2.2 and 2.3, plan step 3), without
// widgets: the headline (green, amber, red or grey), the line of counts, a group's summary, and every text
// cleaned: secrets and identities through the shared Redactor, local folders replaced by their role (finding E).

#include "diagnostics/checks.h"
#include "diagnostics/redaction.h"

#include <QHash>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace pgn::ui {

using pgn::diagnostics::Check;
using pgn::diagnostics::CheckGroup;
using pgn::diagnostics::CheckState;

// A folder of this computer becomes "a local folder": the view never shows a path.
inline QString doctorText(QString text)
{
    static const QRegularExpression windows(QStringLiteral("(?<![A-Za-z])[A-Za-z]:[\\\\/][^\\s\"';,)]*[^\\s\"';,).]"));
    static const QRegularExpression posix(QStringLiteral("(?<![\\w.])/(home|Users|mnt|tmp|var|opt|usr|root)/[^\\s\"';,)]*[^\\s\"';,).]"));
    static const QRegularExpression share(QStringLiteral("\\\\\\\\[^\\s\"';,)]+"));
    text.replace(windows, QStringLiteral("a local folder")).replace(posix, QStringLiteral("a local folder")).replace(share, QStringLiteral("a network folder"));
    return pgn::diagnostics::sharedRedactor().text(text);
}

inline QString doctorActionLabel(const QString& action)
{
    static const QHash<QString, QString> labels{
        {"start_core", "Start PGN Core"}, {"reconnect_seed", "Reconnect to the seed node"},
        {"open_date_time", "Open date and time settings"}, {"analyze_storage", "Analyze storage"},
        {"open_wallet", "Open the Wallet tab"}, {"check_updates", "Check for updates now"},
        {"restart_engine", "Restart the mining engine"}, {"detect_gpu", "Detect the GPU again"},
        {"open_versions", "Open the versions window"}, {"open_danger_zone", "Open the danger zone"},
        {"allow_peer_port", "Let other nodes reach this one (Windows Firewall)"}};
    return labels.value(action, action);
}

inline QString doctorSymbol(CheckState state)
{
    switch (state) {
    case CheckState::Ok: return QStringLiteral("✓");
    case CheckState::Watch: return QStringLiteral("!");
    case CheckState::Problem: return QStringLiteral("✕");
    case CheckState::NotMeasured: return QStringLiteral("?");
    case CheckState::Waiting: return QStringLiteral("⋯");
    case CheckState::NotApplicable: return QStringLiteral("–");
    }
    return {};
}

inline QString doctorColor(CheckState state)
{
    switch (state) {
    case CheckState::Ok: return QStringLiteral("#69efc5");
    case CheckState::Watch: return QStringLiteral("#ffad4a");
    case CheckState::Problem: return QStringLiteral("#ff6474");
    case CheckState::Waiting: return QStringLiteral("#9fc9d0");
    case CheckState::NotMeasured:
    case CheckState::NotApplicable: return QStringLiteral("#7d9aa0");
    }
    return {};
}

inline QString doctorAge(qint64 ms)
{
    const auto s = qMax<qint64>(0, ms) / 1000;
    if (s < 60) return QStringLiteral("%1 s ago").arg(s);
    if (s < 3600) return QStringLiteral("%1 min ago").arg(s / 60);
    return QStringLiteral("%1 h %2 min ago").arg(s / 3600).arg((s % 3600) / 60);
}

// "25 OK · 3 to watch · 1 problem · 2 not measured · 2 waiting · Full Node · checked 12 s ago"
inline QString doctorMeta(const QList<Check>& checks, const QString& role, qint64 checkedAtMs, qint64 nowMs)
{
    const auto n = pgn::diagnostics::countChecks(checks);
    QStringList parts;
    if (n.ok + n.watch + n.problem) parts << QStringLiteral("%1 OK").arg(n.ok);  // before the first answer: no figure at all
    if (n.watch) parts << QStringLiteral("%1 to watch").arg(n.watch);
    if (n.problem) parts << QStringLiteral("%1 problem%2").arg(n.problem).arg(n.problem > 1 ? "s" : "");
    if (n.notMeasured) parts << QStringLiteral("%1 not measured").arg(n.notMeasured);
    if (n.waiting) parts << QStringLiteral("%1 waiting").arg(n.waiting);
    if (!role.isEmpty()) parts << role;
    if (checkedAtMs > 0) parts << "checked " + doctorAge(nowMs - checkedAtMs);
    return parts.join(QStringLiteral(" · "));
}

// "4 of 5 OK · 1 to watch": the checks that pass out of those that apply, then what is not OK, in words
// (Alex, 10 Dec 2026: "4 / 6 · 2 ?" was unreadable).
inline QString doctorGroupSummary(const QList<Check>& checks, CheckGroup group)
{
    int ok = 0, applies = 0, watch = 0, problem = 0, waiting = 0, unknown = 0;
    for (const auto& c : checks) {
        if (c.group != group || c.state == CheckState::NotApplicable) continue;
        ++applies;
        ok += c.state == CheckState::Ok;
        watch += c.state == CheckState::Watch;
        problem += c.state == CheckState::Problem;
        waiting += c.state == CheckState::Waiting;
        unknown += c.state == CheckState::NotMeasured;
    }
    if (checks.isEmpty()) return QStringLiteral("Not checked yet");  // before the first run
    if (!applies) return QStringLiteral("Nothing to check here");
    QString text = ok == applies ? QStringLiteral("All %1 OK").arg(applies) : QStringLiteral("%1 of %2 OK").arg(ok).arg(applies);
    if (problem) text += QStringLiteral(" · %1 problem%2").arg(problem).arg(problem > 1 ? "s" : "");
    if (watch) text += QStringLiteral(" · %1 to watch").arg(watch);
    if (waiting) text += QStringLiteral(" · %1 waiting").arg(waiting);
    if (unknown) text += QStringLiteral(" · %1 not checked yet").arg(unknown);
    return text;
}

struct DoctorHeadline {
    QString tone;      // "green", "amber", "red", "grey"
    QString caption, title, sentence;
    QString check, action;  // the check the headline is about, and its action (red only)
};

inline DoctorHeadline doctorHeadline(const QList<Check>& checks)
{
    const auto n = pgn::diagnostics::countChecks(checks);
    const int applies = int(checks.size()) - n.notApplicable;
    const int measured = n.ok + n.watch + n.problem;
    if (!checks.isEmpty() && !applies)
        return {"grey", "No applicable checks", "Nothing to check here", {}, {}, {}};
    if (checks.isEmpty())
        return {"grey", "Checking…", "Checking…", QStringLiteral("The results show here as soon as they are measured."), {}, {}};
    if (!n.problem && measured * 3 < applies)
        return {"grey", "Checking…", "Checking…", QStringLiteral("%1 of %2 checks measured so far.").arg(measured).arg(applies), {}, {}};
    for (const auto& c : checks) {
        if (c.state != CheckState::Problem) continue;
        const auto text = doctorText(c.evidence);
        const int split = text.indexOf(QLatin1String(". "));
        DoctorHeadline h{"red", n.problem > 1 ? QStringLiteral("%1 problems found").arg(n.problem) : QStringLiteral("Problem found"),
                         split > 0 ? text.left(split + 1) : text, split > 0 ? text.mid(split + 2) : QString{}, c.id, c.action};
        if (c.cause == QLatin1String("the network") && !text.contains(QLatin1String("nothing to change")))
            h.sentence = (h.sentence + QStringLiteral(" This is on the network side: there is nothing to change on this computer.")).trimmed();
        if (c.cause == QLatin1String("the version") && !text.contains(QLatin1String("up to date")))
            h.sentence = (h.sentence + QStringLiteral(" Check that Horizon is up to date.")).trimmed();
        return h;
    }
    // Mining is said to work only when it computes: on a computer that does not mine, every other check may be good.
    const bool mines = std::ranges::any_of(checks, [](const auto& c) { return c.id == QLatin1String("ENG-03") && c.state == CheckState::Ok; });
    const auto works = mines ? QStringLiteral("Mining works") : QStringLiteral("No problem found");
    if (n.watch) {
        for (const auto& c : checks)
            if (c.state == CheckState::Watch)
                return {"amber", works, works + QStringLiteral(" · %1 point%2 to watch").arg(n.watch).arg(n.watch > 1 ? "s" : ""),
                        c.id + ": " + doctorText(c.evidence), c.id, {}};
    }
    QString running;
    for (const auto& c : checks)
        if (c.id == QLatin1String("ENG-03") && c.state == CheckState::Ok) running = doctorText(c.evidence) + ' ';
    return {"green", "Everything works", QStringLiteral("All %1 measured checks passed").arg(n.ok), running + QStringLiteral("Nothing to do."), {}, {}};
}

} // namespace pgn::ui
