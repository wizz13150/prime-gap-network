#pragma once
#include "social/social_data.h"
#include "social/social_governance.h"
#include <QHash>
#include <QSet>
#include <QString>
#include <algorithm>

// Who is one person under several codes: their chat codes, their mining scripts, their computers. Computed once, from
// proofs only, and asked by every screen that names someone, so that nobody is shown twice.
namespace pgn::social {
class People {
public:
    // The code that stands for the person behind `code`: the same one whichever of their codes is asked about.
    QString of(const QString& code) const { return heads_.value(code, code); }
    bool same(const QString& a, const QString& b) const { return !a.isEmpty() && of(a) == of(b); }
    const QHash<QString, QString>& heads() const { return heads_; }
    QString name(const QString& code) const { return names_.value(of(code)); }
    QString color(const QString& code) const { return colors_.value(of(code)); }
    bool operator==(const People&) const = default;

    // `self`: the code of this computer; `formerCodes`: those it wrote with before.
    static People from(const Snapshot& data, const QString& self, const QSet<QString>& formerCodes)
    {
        People out;
        const auto rules = data.governance;
        QHash<QString, QString> parent;
        const auto head = [&](QString code) { while (parent.contains(code)) code = parent.value(code); return code; };
        const auto join = [&](const QString& left, const QString& right) {
            if (left.isEmpty() || right.isEmpty() || (rules && (rules->banned(left) || rules->banned(right)))) return;
            const auto a = head(left), b = head(right);
            if (a == b) return;
            // A miner on the chain rather than a chat code, then the first in order: every computer picks the same one.
            const bool aFirst = a.size() != b.size() ? a.size() > b.size() : a < b;
            parent.insert(aFirst ? b : a, aFirst ? a : b);
        };
        for (const auto& code : formerCodes) join(code, self);
        for (auto it = data.verifiedNativePeople.cbegin(); it != data.verifiedNativePeople.cend(); ++it) join(it.key(), it.value());
        if (rules) {
            for (auto it = rules->ownerCodes.cbegin(); it != rules->ownerCodes.cend(); ++it) if (rules->owner(it.key())) join(it.key(), it.value());
            // Two computers whose profiles each signed that they are the same person.
            for (auto it = rules->together.cbegin(); it != rules->together.cend(); ++it) for (const auto& other : *it) join(it.key(), other);
        }
        QHash<QString, QSet<QString>> operators;
        for (const auto& link : data.verifiedDisplayLinks) operators[link.operatorScript].insert(link.operatorId);
        auto scripts = data.verifiedDisplayLinks.keys();
        scripts.sort();
        QStringList bound;
        for (const auto& script : scripts) {
            const auto link = data.verifiedDisplayLinks.value(script);
            if (operators.value(link.operatorScript).size() != 1 || (rules && rules->banned(script))) continue;
            join(script, link.operatorId);
            join(link.operatorScript, link.operatorId);
            bound.append(script);
        }
        for (auto it = parent.cbegin(); it != parent.cend(); ++it) out.heads_.insert(it.key(), head(it.key()));
        for (const auto& script : bound) {
            const auto person = out.of(script);
            if (!out.names_.contains(person) || script == self) out.names_.insert(person, data.verifiedDisplayLinks.value(script).name);
        }
        if (!rules) return out;
        // The colour of a person is that of their highest coloured role, whichever of their codes holds it.
        QHash<QString, int> positions;
        const auto tint = [&](const QString& code) {
            if (rules->banned(code)) return;
            const auto value = rules->nameColor(code);
            if (value.isEmpty()) return;
            int rank = rules->owner(code) ? gov::Top : 0;
            for (const auto& role : rules->rolesOf(code)) if (role.color == value) rank = std::max(rank, role.position);
            const auto person = out.of(code);
            if (positions.contains(person) && rank <= positions.value(person)) return;
            positions.insert(person, rank);
            out.colors_.insert(person, value);
        };
        for (const auto& person : data.people) tint(person.id);
        if (data.participants) for (const auto& person : *data.participants) tint(person.id);
        return out;
    }

private:
    QHash<QString, QString> heads_, names_, colors_;
};
} // namespace pgn::social
