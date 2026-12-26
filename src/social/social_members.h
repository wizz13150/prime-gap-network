#pragma once
#include "social/social_data.h"
#include <QHash>
#include <QRegularExpression>
#include <algorithm>
#include <limits>

namespace pgn::social {
struct MemberRow {
    bool heading{};
    QString title;
    int count{};
    QString id, name, status;
    bool self{};
    QString color;
    bool operator==(const MemberRow&) const = default;
};

struct MembersInput {
    QVector<Participant> participants;
    QString self;
    QVector<AccessRole> roles;
    QHash<QString, QString> colors;
    QHash<QString, QString> aliases;  // signing script -> verified profile or owner group
};

inline bool unnamedMiner(const QString& name, const QString& id) {
    const auto text = name.trimmed();
    return text.isEmpty() || text == id ||
        (text.startsWith(QStringLiteral("Miner ")) && (id.isEmpty() || text.contains(id.left(8))));
}

// The name alone, without the end of the key that tells two people of the same name apart.
inline QString bareName(const QString& name) {
    static const QRegularExpression key(QStringLiteral("\\s\u00b7\\s[0-9a-f]{8}(?:\\.{3}|\u2026)[0-9a-f]{6}$"));
    auto bare = name;
    return bare.remove(key);
}

inline QVector<MemberRow> memberRows(const MembersInput& in) {
    constexpr int unranked = std::numeric_limits<int>::min();
    struct Person { MemberRow row; QString group, groupName; int position{std::numeric_limits<int>::min()}; qint64 lastMessageMs{}; };
    QHash<QString, qsizetype> indices;
    QVector<Person> people;
    const auto groupOf = [&](const QString& id) { return in.aliases.value(id, id); };
    const auto self = groupOf(in.self);
    for (const auto& participant : in.participants) {
        if (participant.id.isEmpty()) continue;
        const auto key = groupOf(participant.id);
        auto it = indices.constFind(key);
        if (it == indices.cend()) {
            indices.insert(key, people.size());
            people.append(Person{});
            it = indices.constFind(key);
        }
        auto& person = people[*it];
        auto& row = person.row;
        const AccessRole* highest = nullptr;
        for (const auto& role : in.roles) {
            if (participant.roleIds.contains(role.id) &&
                (!highest || role.position > highest->position ||
                 (role.position == highest->position && role.id < highest->id))) highest = &role;
        }
        const int position = highest ? highest->position : unranked;
        const bool preferred = row.id.isEmpty() || position > person.position ||
            (position == person.position && participant.id == key);
        if (preferred) {
            row.id = participant.id;
            row.color = in.colors.value(participant.id);
            person.position = position;
            person.group = highest ? highest->id : QString{};
            person.groupName = highest ? highest->name : QStringLiteral("Members");
        }
        if (preferred || row.name.isEmpty()) {
            if (!participant.name.isEmpty() && participant.name != participant.id) row.name = participant.name;
        }
        if ((row.status.isEmpty() || participant.lastMessageMs > person.lastMessageMs) &&
            participant.presence.startsWith(QStringLiteral("Last message "))) {
            row.status = participant.presence;
            person.lastMessageMs = participant.lastMessageMs;
        }
        row.self = !self.isEmpty() && key == self;
    }

    std::sort(people.begin(), people.end(), [](const Person& a, const Person& b) {
        if (a.position != b.position) return a.position > b.position;
        if (a.group != b.group) return a.group < b.group;
        if (a.row.self != b.row.self) return a.row.self;
        const int nameOrder = QString::compare(a.row.name, b.row.name, Qt::CaseInsensitive);
        return nameOrder ? nameOrder < 0 : a.row.id < b.row.id;
    });
    QVector<MemberRow> rows;
    qsizetype heading = -1;
    QString current;
    for (auto& person : people) {
        auto& row = person.row;
        if (heading < 0 || current != person.group) {
            current = person.group;
            heading = rows.size();
            MemberRow title;
            title.heading = true;
            title.title = person.groupName;
            rows.append(std::move(title));
        }
        ++rows[heading].count;
        if (row.name.isEmpty()) row.name = row.id;
        if (row.self) row.status = QStringLiteral("You");
        rows.append(std::move(row));
    }
    return rows;
}

inline int memberCount(const QVector<MemberRow>& rows) {
    return int(std::count_if(rows.cbegin(), rows.cend(), [](const MemberRow& row) { return !row.heading; }));
}
} // namespace pgn::social
