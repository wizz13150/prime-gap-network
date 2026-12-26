#pragma once
#include "ui/date_text.h"
#include "ui/motion_marks.h"
#include "ui/open_part.h"
#include "ui/quadrigantium_rosette.h"
#include "ui/social_dark.h"
#include "ui/social_face_cache.h"
#include "ui/social_presentation.h"
#include "social/social_miner_profile.h"
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QVector>
#include <array>

namespace pgn::ui {
// The sheet under an expanded leaderboard row, as a display list: layout() decides what is drawn and where, paint() only
// draws it, hit() reads the same list. Tests check the list, so what they verify is what the miner sees.
// Its drawing is the mockup Alex chose on 25 Dec 2026 (maquettes-accueil/fiche-mineur.html), without what a miner earned,
// with three lengths of time for the graph and one best Gold instead of a gap and a merit told twice.
constexpr int MinerProfilePanelHeight = 176, MinerCareerHeight = 355;
inline bool hasCareer(const social::MinerProfile& p) { return p.career && p.career->golds > 0; }
inline int minerProfilePanelHeight(const social::MinerProfile& p) { return MinerProfilePanelHeight + (hasCareer(p) ? MinerCareerHeight : 0); }
inline QColor meritInk(quint64 hundredths,bool above40){
    // Merit colours for a dark ground: the mining view's tiers, read as light.
    if(above40)return QColor("#c9a2ff");
    if(hundredths<3000)return SocialDark::color(SocialDark::TextSoft);
    struct Stop{quint64 merit;QRgb color;};
    constexpr Stop stops[]{{3000,0xffa893ff},{3080,0xff6ea8ff},{3140,0xff4fd0dc},{3210,0xff69cf8b},
                           {3280,0xffe6bd64},{3370,0xffff9a5c},{3450,0xffff6474},{4000,0xffff9aa5}};
    const auto value=qMin<quint64>(hundredths,4000);
    for(size_t i=1;i<std::size(stops);++i){
        if(value>stops[i].merit)continue;
        const auto a=QColor::fromRgba(stops[i-1].color),b=QColor::fromRgba(stops[i].color);
        const double part=double(value-stops[i-1].merit)/double(stops[i].merit-stops[i-1].merit);
        const auto mix=[part](int x,int y){return qRound(x+(y-x)*part);};
        return QColor(mix(a.red(),b.red()),mix(a.green(),b.green()),mix(a.blue(),b.blue()));
    }
    return QColor::fromRgba(stops[std::size(stops)-1].color);
}
struct MinerProfileItem {
    enum Kind {
        Text, Fill, Avatar, Rosette, Button, Bar,
        Zone,    // a part one can open: it lights under the pointer
        Day,     // the place of one bar of the graph, over its whole height
        Column,  // a bar of the graph
        Icon     // a small line drawing, named by its text
    };
    Kind kind{Text};
    QRect rect;
    QString text;
    QColor ink;
    int pixels{13};
    QFont::Weight weight{QFont::Normal};
    bool mono{};
    int align{Qt::AlignLeft | Qt::AlignVCenter};
    Qt::TextElideMode elide{Qt::ElideRight};
    QString action;
    bool enabled{true};
    double fraction{};  // a corner radius, the length of a Bar, or 1 for the ring of an avatar
    int rosette{};
    QString subject, faceSubject, tip;
    QColor edge;        // the border of a Fill, the top of a Column
    bool chosen{}, second{};
    int place{};        // of a Column among the others: they rise one after the other
    // What has just changed. lit: a light crosses it; was: the value before; from: the bar before.
    bool lit{};
    QString was;
    QRect from;
    int clock{};        // 0: a Gold of this miner; 1: a new reading of the ranking
};
// How far each movement of the sheet has gone; at rest all are 1.
struct MinerProfileMoments { qreal found{1}, counted{1}, opened{1}; };

class MinerProfilePanel {
    using Item = MinerProfileItem;
    using Items = QVector<MinerProfileItem>;
    static constexpr QRgb Rule = 0xff1d4853, Well = 0xff0f3944, Card = 0xff04161e, DuoTop = 0xffe6bd64, DuoFoot = 0xff2b2a12;
    static constexpr int Left = Qt::AlignLeft | Qt::AlignVCenter, Right = Qt::AlignRight | Qt::AlignVCenter;
    static QString dash() { return QStringLiteral("—"); }
    static QString dot() { return QStringLiteral(" · "); }
    static Item& text(Items& out, QRect r, QString value, QRgb ink, int px, QFont::Weight weight = QFont::Normal, int align = Left)
    {
        Item item;
        item.rect = r; item.text = std::move(value); item.ink = SocialDark::color(ink);
        item.pixels = px; item.weight = weight; item.align = align;
        out.append(item);
        return out.last();
    }
    static Item& fill(Items& out, QRect r, QRgb ink, double corner = 0, QRgb edge = 0)
    {
        Item item;
        item.kind = Item::Fill; item.rect = r; item.ink = SocialDark::color(ink); item.fraction = corner;
        if (edge) item.edge = SocialDark::color(edge);
        out.append(item);
        return out.last();
    }
    static Item& zone(Items& out, QRect r, QString action, QString tip = {}, double corner = 6)
    {
        Item item;
        item.kind = Item::Zone; item.rect = r; item.action = std::move(action); item.tip = std::move(tip); item.fraction = corner;
        out.append(item);
        return out.last();
    }
    static void icon(Items& out, QRect r, QString name, QRgb ink, const QString& action = {})
    {
        Item item;
        item.kind = Item::Icon; item.rect = r; item.text = std::move(name); item.ink = SocialDark::color(ink); item.subject = action;
        out.append(item);
    }
    static Item& button(Items& out, QRect r, QString label, QString action, bool enabled = true, bool chosen = false)
    {
        Item item;
        item.kind = Item::Button; item.rect = r; item.text = std::move(label); item.action = std::move(action);
        item.enabled = enabled; item.chosen = chosen;
        item.ink = SocialDark::color(chosen ? SocialDark::Accent : enabled ? SocialDark::TextSoft : SocialDark::TextFaint);
        item.pixels = 12; item.weight = QFont::DemiBold; item.align = Qt::AlignCenter;
        out.append(item);
        return out.last();
    }
    static Item& medal(Items& out, QRect r, int rosette)
    {
        Item item;
        item.kind = Item::Rosette; item.rect = r; item.rosette = rosette; item.text = QStringLiteral("QGSBR").mid(rosette, 1);
        out.append(item);
        return out.last();
    }
    static int wide(const Item& item) { return QFontMetrics(font(item)).horizontalAdvance(item.text); }
    static QString date(qint64 day, const char* form = "d MMM") { return QLocale::c().toString(QDate::fromJulianDay(day), QString::fromLatin1(form)); }
    static QString counted(qint64 golds) { return golds == 1 ? QStringLiteral("1 Gold") : profileNumber(golds) + QStringLiteral(" Golds"); }
    static QString merit(double value, int places = 2) { return std::isfinite(value) ? QString::number(value, 'f', places) : dash(); }
    static QColor inkOf(double value) { return std::isfinite(value) ? meritInk(quint64(std::floor(value * 100)), value >= 40) : SocialDark::color(SocialDark::TextMuted); }
    static QString plain(const QString& name)  // its key is written beside it
    {
        const auto cut = name.lastIndexOf(QStringLiteral(" · "));
        return cut > 0 && name.indexOf(QChar(0x2026), cut) > 0 ? name.left(cut) : name;
    }

public:
    static QFont font(const Item& item)
    {
        QFont f(item.mono ? QStringLiteral("Consolas") : QStringLiteral("Segoe UI"));
        f.setPixelSize(item.pixels);
        f.setWeight(item.weight);
        return f;
    }
    static QString profileNumber(quint64 value) { return social::profileNumber(QString::number(value)); }
    static QString rosetteName(int i) { return QStringList{"Quad", "Gold", "Silver", "Bronze", "Rust"}.value(i); }
    static QRgb rosetteInk(int i) { constexpr QRgb inks[]{0xffb7dbd6, SocialDark::Gold, SocialDark::Silver, SocialDark::Bronze, SocialDark::Rust}; return inks[std::clamp(i, 0, 4)]; }

    static Items layout(const social::MinerProfile& p, const QRect& panel, bool canLink = true)
    {
        using namespace SocialDark;
        Items out;
        const auto* was = p.before.get();
        const auto told = [](Item& item, const std::optional<QString>& before) { if (before && *before != item.text) { item.was = *before; item.clock = 1; } };
        const bool narrow = panel.width() < 1190;
        const int pad = narrow ? 12 : 16, left = panel.left() + pad, width = qMax(660, panel.width() - 2 * pad), top = panel.top() + 14, high = 148;
        const int w1 = width * 34 / 100, w2 = width * 36 / 100, w3 = width - w1 - w2, x1 = left, x2 = left + w1, x3 = x2 + w2;
        for (const int x : {x2, x3}) fill(out, QRect(x, top, 1, high), Rule);

        // Who.
        const int in = w1 - 15;
        zone(out, QRect(x1 - 5, top - 4, in + 5, 52), "identity", "The identity of this miner");
        {
            Item face;
            face.kind = Item::Avatar; face.rect = QRect(x1, top, 44, 44); face.subject = p.id; face.faceSubject = p.faceSubject;
            face.text = SocialAvatarInitials(p.id, p.name); face.ink = color(Text); face.pixels = 15; face.weight = QFont::DemiBold; face.align = Qt::AlignCenter;
            face.fraction = p.rosettes[1] && *p.rosettes[1] != "0" ? 1 : 0;  // a gold ring for a miner with a recorded Gold
            out.append(face);
        }
        text(out, QRect(x1 + 56, top + 1, in - 56, 23), plain(p.name), Text, 16, QFont::DemiBold);
        {
            auto& rank = text(out, QRect(x1 + 56, top + 25, in - 56, 17), QStringLiteral("Rank #%1").arg(p.rank) + (p.own ? dot() + QStringLiteral("You") : QString{}), p.own ? Accent : TextMuted, 12, p.own ? QFont::DemiBold : QFont::Normal);
            const int used = wide(rank);
            if (p.id.size() > 16) text(out, QRect(x1 + 56 + used, top + 25, qMax(0, in - 56 - used), 17), dot() + p.id.left(8) + QChar(0x2026) + p.id.right(6), TextMuted, 12);
        }
        {
            const int copy = 54;
            auto& id = text(out, QRect(x1, top + 58, in - copy - 8, 22), p.id, TextMuted, 12);
            id.mono = true; id.elide = Qt::ElideMiddle; id.tip = p.id;
            id.rect.setWidth(std::min(id.rect.width(), wide(id) + 4));
            const int end = id.rect.right() + 9;
            button(out, QRect(end, top + 58, copy, 22), "Copy", "copy-id");
        }
        text(out, QRect(x1, top + 88, in, 18), !p.signingKeys ? QStringLiteral("No public name linked") :
             QStringLiteral("%1%2 signing key%3").arg(*p.signingKeys).arg(p.signingKeysComplete ? QString{} : QStringLiteral("+")).arg(*p.signingKeys == 1 ? "" : "s"), TextMuted, 12);
        {
            int x = x1;
            for (const auto& [label, action, w] : {std::tuple{"@ Mention", "mention", 86}, std::tuple{"Messages", "messages", 84}, std::tuple{"Link name", "link", 84}}) {
                if (x + w > x1 + w1 - 4) break;
                button(out, QRect(x, top + high - 28, w, 28), label, action, QLatin1String(action) != QLatin1String("link") || (canLink && !p.linkKeys.isEmpty()));
                x += w + 8;
            }
        }

        // Its work on the chain.
        const int tx = x2 + (narrow ? 10 : 14), tileWide = (w2 - (narrow ? 20 : 29) - 10) / 2, tileHigh = (high - 8) / 2;
        const auto tile = [&](int col, int row, QString caption, QString value, QString note, const std::optional<QString>& before) {
            const QRect r(tx + col * (tileWide + 10), top + row * (tileHigh + 8), tileWide, tileHigh);
            fill(out, r, Well, 6);
            zone(out, r, "work", "Exact figures");
            text(out, QRect(r.left() + 10, r.top() + 9, r.width() - 20, 15), std::move(caption), TextMuted, 11, QFont::DemiBold);
            told(text(out, QRect(r.left() + 10, r.top() + 25, r.width() - 20, 22), std::move(value), Text, 16, QFont::DemiBold), before);
            text(out, QRect(r.left() + 10, r.top() + 47, r.width() - 20, 15), std::move(note), TextMuted, 11);
            return r;
        };
        const auto tickets = [](const social::MinerProfile& of) { return of.validated.value_or(QStringLiteral("—")) + " / " + of.reported.value_or(QStringLiteral("—")); };
        const auto blockOf = [](const social::MinerProfile& of) { return of.lastBlock ? "Block " + *of.lastBlock : QStringLiteral("—"); };
        {
            // The other periods stay in sight in a narrow tile: the share gives up its words first. The tip says all.
            QStringList full, shorter;
            if (p.share) { full << *p.share + " of loaded rows"; shorter << *p.share; }
            for (const auto& period : p.periods) { full << period.first + " " + period.second; shorter << full.last(); }
            const auto fits = [&](const QStringList& words) { return QFontMetrics(font(Item{.pixels = 11})).horizontalAdvance(words.join(dot())) <= tileWide - 20; };
            const auto whole = full.join(dot());
            while (full.size() > 2 && !fits(full)) full.removeLast();
            if (!fits(full)) for (full = shorter; full.size() > 1 && !fits(full);) full.removeLast();
            tile(0, 0, "VALIDATED POSITIONS", p.positions.value_or(dash()), full.join(dot()), was ? was->positions : std::nullopt);
            out.last().tip = whole;
        }
        {
            const auto r = tile(1, 0, "TICKETS VALIDATED", tickets(p), p.validatedPercent ? QStringLiteral("%1 % of reported").arg(*p.validatedPercent) : p.reported ? QStringLiteral("No reports") : QStringLiteral("Reported unavailable"),
                                was ? std::optional{tickets(*was)} : std::nullopt);
            if (p.validatedPercent) {
                Item bar;
                bar.kind = Item::Bar; bar.rect = QRect(r.left() + 10, r.bottom() - 4, r.width() - 20, 2); bar.fraction = *p.validatedPercent / 100.; bar.ink = color(Accent);
                out.append(bar);
            }
        }
        tile(0, 1, "AUDITS VALIDATED", p.audits.value_or(dash()), "View work totals", was ? was->audits : std::nullopt);
        tile(1, 1, "LAST ACTIVITY", blockOf(p), p.blocksAgo ? social::blocksAgoLabel(*p.blocksAgo) : p.lastBlock ? QStringLiteral("newest validated ticket") : QStringLiteral("No activity"), was ? std::optional{blockOf(*was)} : std::nullopt);

        // What it found.
        const int fx = x3 + (narrow ? 11 : 16), fw = left + width - fx;
        text(out, QRect(fx, top, fw, 15), "ROSETTES FOUND", TextMuted, 11, QFont::DemiBold);
        for (int i = 0; i < 5; ++i) {
            const QRect cell(fx + i * fw / 5, top + 16, fw / 5, 68);
            const auto& count = p.rosettes[i];
            const auto before = was ? was->rosettes[i] : std::nullopt;
            zone(out, cell, QStringLiteral("award:%1").arg(i), QStringLiteral("%1 · %2").arg(i ? rosetteName(i) : QStringLiteral("Quadrigantium"), count ? *count + " recorded" : QStringLiteral("not told by the network")));
            auto& mark = medal(out, QRect(cell.center().x() - 12, cell.top() + 2, 25, 29), i);
            mark.clock = 1; mark.lit = before && count && *before != *count;
            told(text(out, QRect(cell.left(), cell.top() + 32, cell.width(), 19), count.value_or(dash()), count && *count != "0" ? rosetteInk(i) : TextMuted, narrow ? 13 : 14, QFont::DemiBold, Qt::AlignCenter), before);
            text(out, QRect(cell.left(), cell.top() + 51, cell.width(), 15), rosetteName(i), TextMuted, 11, QFont::Normal, Qt::AlignCenter);
        }
        // The highest merit is the largest gap of a miner: one figure, with where it is on the chain when that is known.
        const auto* best = hasCareer(p) && std::isfinite(p.career->best.merit) ? &p.career->best : nullptr;
        const auto* bestBefore = best && p.careerBefore && std::isfinite(p.careerBefore->best.merit) && !(p.careerBefore->best == *best) ? &p.careerBefore->best : nullptr;
        const int by = top + 91;
        if (best) {
            auto& open = zone(out, QRect(fx - 6, by - 3, fw + 6, 62), "block:" + best->block, "Open this block");
            open.lit = bestBefore; open.ink = color(Gold);
            icon(out, QRect(left + width - 17, by + 1, 13, 13), "jump", TextMuted, open.action);
        }
        text(out, QRect(fx, by, fw - 20, 15), !best ? QStringLiteral("LARGEST RECORDED GAP") : p.career->chainRecord() ? QStringLiteral("BEST GOLD · CHAIN RECORD") : QStringLiteral("BEST GOLD"), TextMuted, 11, QFont::DemiBold);
        {
            auto& gap = text(out, QRect(fx, by + 15, fw, 25), best ? profileNumber(best->gap) : p.largestGap.value_or(dash()), Text, 19, QFont::DemiBold);
            if (bestBefore) gap.was = profileNumber(bestBefore->gap);
            int x = fx + wide(gap) + 10;
            if (best || p.merit) {
                auto& m = text(out, QRect(x, by + 17, qMax(0, left + width - x), 22), "Merit " + (best ? merit(best->merit) : *p.merit), TextSoft, 14, QFont::DemiBold);
                m.ink = best ? inkOf(best->merit) : meritInk(p.meritHundredths, p.meritAbove40);
                if (bestBefore) m.was = "Merit " + merit(bestBefore->merit);
                x += wide(m);
                if (best) text(out, QRect(x, by + 18, qMax(0, left + width - x), 20), dot() + "Block " + profileNumber(best->height), TextMuted, 12);
            }
        }
        if (best) {
            const double before = p.career->before;
            const auto beside = !std::isfinite(before) ? QStringLiteral("First Gold of the chain") : best->merit > before ? "Beat " + merit(before, 3) : "Chain high then " + merit(before, 3);
            text(out, QRect(fx, by + 40, fw, 16), (best->ticket.isEmpty() ? QStringLiteral("Ticket audit pending") : "Ticket " + best->ticket) + dot() + beside, TextMuted, 12);
        }
        if (hasCareer(p)) layoutCareer(out, p, QRect(left, panel.top() + MinerProfilePanelHeight, width, MinerCareerHeight));
        return out;
    }

    // Under it: four figures, how often this miner finds a Gold day by day, and its last ones or another miner beside it.
    static void layoutCareer(Items& out, const social::MinerProfile& p, const QRect& area)
    {
        using namespace SocialDark;
        const auto& c = *p.career;
        const auto* was = p.careerBefore.get();
        const int top = area.top(), pad = 14;
        const auto most = [](const social::MinerCareer& of) { return std::max_element(of.days.cbegin(), of.days.cend(), [](const auto& a, const auto& b) { return a.second < b.second; }); };
        for (const int y : {top, top + 85}) fill(out, QRect(area.left(), y, area.width(), 1), Rule);
        struct Figure { QString action, caption, value, was, unit, note, tip; QRgb ink; };
        const Figure figures[]{
            {"golds", "GOLDS", profileNumber(c.golds), was ? profileNumber(was->golds) : QString{}, c.tip > 0 ? QStringLiteral("/ %1 % of blocks").arg(100. * c.golds / c.tip, 0, 'f', 1) : QString{}, "Since " + date(c.days.first().first), "Every Gold of this miner", Gold},
            {"recent", "GOLD PACE", QString::number(c.last100), was ? QString::number(was->last100) : QString{}, QStringLiteral("/ %1 blocks").arg(std::min(100, c.tip)), QStringLiteral("Last %1").arg(std::min(100, c.tip)) + dot() + "through " + profileNumber(c.tip), "Its Golds among the last 100 blocks", Text},
            {"streak", "CURRENT STREAK", QString::number(c.streak), was ? QString::number(was->streak) : QString{}, "in a row", "Longest streak" + dot() + QString::number(c.longest), "Its Golds one after the other", Text},
            {QStringLiteral("day:%1").arg(most(c)->first), "BEST DAY", profileNumber(most(c)->second), was && !was->days.isEmpty() ? profileNumber(most(*was)->second) : QString{}, most(c)->second == 1 ? "Gold" : "Golds", date(most(c)->first) + dot() + "UTC", "The Golds of that day", Text}};
        const double shares[]{1.24, 1, 1, 1.24};
        double from = area.left();
        for (int i = 0; i < 4; ++i) {
            const auto& f = figures[i];
            const int x = int(from), w = int(area.width() * shares[i] / 4.48), text0 = x + (i ? pad : 0);
            from += area.width() * shares[i] / 4.48;
            if (i) fill(out, QRect(x, top + 11, 1, 64), Rule);
            auto& open = zone(out, QRect(x + (i ? 5 : -5), top + 6, w - (i ? 9 : 4), 74), f.action, f.tip);
            open.lit = !i && !f.was.isEmpty() && f.was != f.value;  // one light, on what the Gold is counted in; the others only roll
            icon(out, QRect(x + w - 24, top + 13, 14, 14), "jump", TextMuted, f.action);
            text(out, QRect(text0, top + 10, w - pad - 26, 15), f.caption, TextMuted, 11, QFont::DemiBold);
            auto& value = text(out, QRect(text0, top + 26, w - pad, 29), f.value, f.ink, 22, QFont::DemiBold);
            value.was = f.was == f.value ? QString{} : f.was;
            const int used = wide(value) + 7;
            text(out, QRect(text0 + used, top + 31, qMax(0, w - pad - used), 22), f.unit, TextSoft, 13);
            text(out, QRect(text0, top + 57, w - pad, 17), f.note, TextMuted, 12);
        }
        const int cards = top + 98, high = 242, gap = 12, wideLeft = int((area.width() - gap) * 1.21 / 2.21);
        const QRect graph(area.left(), cards, wideLeft, high), side(graph.right() + 1 + gap, cards, area.right() - graph.right() - gap, high);
        for (const auto& card : {graph, side}) fill(out, card, Card, 8, BorderStrong);
        layoutGraph(out, p, graph);
        if (p.other && hasCareer(*p.other)) layoutCompared(out, p, side); else layoutRecent(out, p, side);
    }

    // The days of the graph: a bar holds one day, or the same number of days each when they are too many for the place.
    struct Bars {
        int count{}, each{1};
        qint64 last{}, first{};
        std::pair<qint64, qint64> days(int bar) const { const qint64 to = last - qint64(count - 1 - bar) * each; return {std::max(first, to - each + 1), to}; }
        int of(qint64 day) const { return day > last || day < first ? -1 : count - 1 - int((last - day) / each); }
        static int golds(const social::MinerCareer& c, std::pair<qint64, qint64> days)
        {
            int n = 0;
            if (c.days.isEmpty()) return n;
            const qint64 start = c.days.first().first;
            for (qint64 d = std::max(days.first, start); d <= std::min(days.second, c.days.last().first); ++d) n += c.days[d - start].second;
            return n;
        }
    };
    static Bars bars(const social::MinerProfile& p, int width)
    {
        const auto& c = *p.career;
        Bars b;
        b.last = c.days.last().first;
        qint64 start = c.days.first().first;
        if (p.other && hasCareer(*p.other)) { b.last = std::max(b.last, p.other->career->days.last().first); start = std::min(start, p.other->career->days.first().first); }
        const qint64 all = b.last - start + 1, shown = std::min<qint64>(p.careerSpan > 0 ? p.careerSpan : all, std::max<qint64>(all, 7));  // no empty month before the first Gold
        b.first = b.last - shown + 1;
        const int places = std::max(1, width / 9);
        b.each = int((shown + places - 1) / places);
        b.count = int((shown + b.each - 1) / b.each);
        return b;
    }
    static int scale(int highest)
    {
        for (int step = 1;; step *= 10)
            for (const int unit : {1, 2, 3, 4, 5, 8}) if (unit * step * 3 >= highest) return unit * step;
    }
    static void layoutGraph(Items& out, const social::MinerProfile& p, const QRect& card)
    {
        using namespace SocialDark;
        const auto& c = *p.career;
        const auto* other = p.other && hasCareer(*p.other) ? p.other.get() : nullptr;
        const int x = card.left() + 13, w = card.width() - 26, top = card.top() + 10;
        // Its title, the three lengths of time, another miner to set beside it.
        {
            const bool tight = w < 520;
            const int pick = tight ? 96 : std::clamp(w * 27 / 100, 140, 190);
            auto& title = text(out, QRect(x, top, w - pick - 200, 28), "Golds by day", Text, 14, QFont::DemiBold);
            const int used = wide(title);
            if (!tight) text(out, QRect(x + used, top, qMax(0, w - pick - 196 - used), 28), dot() + "UTC", TextMuted, 12);
            int at = x + w - pick;
            auto& choice = button(out, QRect(at, top, pick, 28), other ? plain(other->name) : tight ? QStringLiteral("Compare") : QStringLiteral("Compare with…"), "compare", true, bool(other));
            choice.tip = "Set another miner beside this one"; choice.second = true; choice.elide = Qt::ElideRight;
            icon(out, QRect(at + pick - 20, top + 8, 12, 12), "down", other ? Accent : TextSoft);
            for (const auto& [label, days, size] : {std::tuple{"All time", 0, 60}, std::tuple{"30 days", 30, 58}, std::tuple{"7 days", 7, 52}}) {
                at -= size + 6;
                button(out, QRect(at, top + 2, size, 24), label, QStringLiteral("span:%1").arg(days), true, p.careerSpan == days).pixels = 11;
            }
        }
        const QRect plot(x + 29, top + 73, w - 34, 106);
        const auto b = bars(p, plot.width());
        int chosen = b.of(p.careerDay);
        if (chosen < 0) chosen = b.count - 1;
        const auto said = [&](int bar) { const auto [a, z] = b.days(bar); return a == z ? date(a) : date(a) + QStringLiteral(" – ") + date(z); };
        // The names, and what the chosen day holds.
        {
            int at = x;
            const auto name = [&](const social::MinerProfile& of, QRgb ink, int room) {
                fill(out, QRect(at, top + 47, 7, 7), ink, 3.5);
                const auto& label = text(out, QRect(at + 12, top + 38, room - 12, 26), plain(of.name), ink, 12, QFont::DemiBold);
                at += std::min(room, 12 + wide(label)) + 12;
            };
            const int room = (w - 170) / (other ? 2 : 1);
            name(p, Accent, room);
            if (other) name(*other, Gold, room);
            auto& read = text(out, QRect(x + w - 170, top + 38, 170, 26), said(chosen) + dot() + profileNumber(Bars::golds(c, b.days(chosen))) + (other ? " / " + profileNumber(Bars::golds(*other->career, b.days(chosen))) : QString{}), TextSoft, 12, QFont::Normal, Right);
            read.mono = true;
        }
        int highest = 1;
        for (int i = 0; i < b.count; ++i) highest = std::max({highest, Bars::golds(c, b.days(i)), other ? Bars::golds(*other->career, b.days(i)) : 0});
        const int unit = scale(highest);
        const auto place = [&](int bar) { return plot.left() + int(qint64(plot.width()) * bar / b.count); };
        const auto height = [&](int golds) { return golds ? std::max(2, int(std::lround(double(plot.height()) * golds / (3 * unit)))) : 0; };
        // The places first, then the lines of the scale, then the bars over them.
        for (int i = 0; i < b.count; ++i) {
            Item day;
            day.kind = Item::Day; day.rect = QRect(place(i), plot.top(), place(i + 1) - place(i), plot.height()); day.chosen = i == chosen;
            const auto [since, to] = b.days(i);
            day.action = QStringLiteral("day:%1").arg(to) + (since < to ? QStringLiteral(":%1").arg(since) : QString{});
            const auto n = Bars::golds(c, b.days(i));
            day.tip = said(i) + (b.days(i).second == b.last ? ", so far: " : ": ") + counted(n);
            if (other) day.tip = plain(p.name) + ", " + day.tip + "\n" + plain(other->name) + ": " + counted(Bars::golds(*other->career, b.days(i)));
            out.append(day);
        }
        for (int i = 0; i < 4; ++i) {
            const int y = plot.top() + plot.height() - int(std::lround(plot.height() * i / 3.));
            fill(out, QRect(plot.left(), y, plot.width(), 1), i ? QRgb(Border) : QRgb(BorderStrong));
            text(out, QRect(x - 3, y - 8, 25, 16), profileNumber(quint64(i) * unit), TextMuted, 11, QFont::Normal, Right).mono = true;
        }
        fill(out, QRect(plot.left(), plot.top(), 1, plot.height()), BorderStrong);
        for (int i = 0; i < b.count; ++i) {
            const double step = double(plot.width()) / b.count;
            const int middle = plot.left() + int((i + .5) * step), thick = std::clamp(int(step * (other ? .33 : .53)), 2, 64);
            const auto bar = [&](const social::MinerProfile& of, const social::MinerCareer* before, bool second) {
                const int at = !other ? middle - thick / 2 : second ? middle + 1 : middle - thick - 1;
                const auto rect = [&](int golds) { const int h = height(golds); return QRect(at, plot.top() + plot.height() - h, thick, h); };
                Item column;
                column.kind = Item::Column; column.rect = rect(Bars::golds(*of.career, b.days(i)));
                column.from = before ? rect(Bars::golds(*before, b.days(i))) : column.rect;
                column.second = second; column.chosen = i == chosen; column.place = b.count > 1 ? int(1000. * i / b.count) : 0;
                column.ink = color(second ? QRgb(DuoTop) : QRgb(AccentDim)); column.edge = color(second ? Gold : Accent);
                out.append(column);
            };
            bar(p, p.careerBefore.get(), false);
            if (other) bar(*other, nullptr, true);
            const int named = std::max(1, int(std::ceil(52 / step)));
            const bool shown = (b.count - 1 - i) % named == 0;
            if (shown || i == chosen) {
                const bool beside = !shown || (i != chosen && std::abs(i - chosen) * step < 52 && (b.count - 1 - chosen) % named != 0);
                if (i == chosen || !beside) {
                    const int at = std::clamp(middle - 32, plot.left() - 8, plot.right() - 56);
                    text(out, QRect(step >= 64 ? middle - 32 : at, plot.top() + plot.height() + 5, 64, 16), date(b.days(i).second), i == chosen ? Text : TextMuted, 11, QFont::Normal, Qt::AlignCenter);
                }
            }
        }
        // What the whole graph holds.
        int all = 0;
        for (int i = 0; i < b.count; ++i) all += Bars::golds(c, b.days(i));
        auto& sum = text(out, QRect(x, top + 206, w / 2, 18), counted(all), TextSoft, 12, QFont::DemiBold);
        const int used = wide(sum);
        text(out, QRect(x + used, top + 206, w / 2 - used, 18), dot() + (p.careerSpan > 0 ? QStringLiteral("last %1 days").arg(p.careerSpan) : "since " + date(c.days.first().first)), TextMuted, 12);
        if (c.tipTime) text(out, QRect(x + w / 2, top + 206, w - w / 2, 18), date(b.last) + " to " + QDateTime::fromSecsSinceEpoch(c.tipTime, QTimeZone::utc()).toString("HH:mm") + " UTC", TextMuted, 12, QFont::Normal, Right);
    }

    static void layoutRecent(Items& out, const social::MinerProfile& p, const QRect& card)
    {
        using namespace SocialDark;
        const auto& c = *p.career;
        const int x = card.left() + 13, w = card.width() - 26, top = card.top() + 8;
        text(out, QRect(x, top, w / 2, 28), "Recent Golds", Text, 14, QFont::DemiBold);
        {
            const auto label = QStringLiteral("View all ") + profileNumber(c.golds);
            const int size = QFontMetrics(font(Item{.pixels = 12, .weight = QFont::DemiBold})).horizontalAdvance(label) + 34;
            auto& open = zone(out, QRect(x + w - size + 6, top + 2, size, 24), "golds", "Every Gold of this miner");
            text(out, QRect(open.rect.left() + 8, top, size - 30, 28), label, Accent, 12, QFont::DemiBold);
            icon(out, QRect(x + w - 14, top + 8, 13, 13), "right", Accent);
        }
        // Block, time, gap, merit, ticket: the mockup's four and the ticket, which the page already gave.
        const double parts[]{0, .18, .47, .59, .73, 1};
        const auto column = [&](int i) { return x + 3 + int((w - 22) * parts[i]); };
        const char* titles[]{"Block", "Time", "Gap", "Merit", "Ticket"};
        for (int i = 0; i < 5; ++i) text(out, QRect(column(i), top + 30, column(i + 1) - column(i) - 6, 24), titles[i], TextMuted, 11, QFont::Normal, i > 1 ? Right : Left);
        for (int row = 0; row < std::min<qsizetype>(5, c.recent.size()); ++row) {
            const auto& g = c.recent[row];
            const QRect line(x, top + 55 + row * 34, w, 34);
            fill(out, QRect(line.left(), line.top(), line.width(), 1), Border);
            const QString action = "block:" + g.block;
            const bool found = p.careerBefore && !p.careerBefore->recent.isEmpty() && g.height > p.careerBefore->recent.first().height;
            auto& open = zone(out, line.adjusted(0, 1, 0, 0), action, "Open this block", 0);
            open.lit = found;
            open.ink = color(Gold);
            medal(out, QRect(column(0), line.top() + 8, 16, 19), 1).lit = found;
            const auto cell = [&](int i, QString value, QRgb ink, int px, QFont::Weight weight = QFont::Normal) -> Item& {
                const int from = column(i) + (i ? 0 : 22);
                return text(out, QRect(from, line.top(), column(i + 1) - from - 6, 34), std::move(value), ink, px, weight, i > 1 ? Right : Left);
            };
            cell(0, profileNumber(g.height), Accent, 13);
            cell(1, localDateText(g.time), TextSoft, 12);
            cell(2, g.gap ? profileNumber(g.gap) : dash(), TextSoft, 13);
            cell(3, merit(g.merit, 3), TextSoft, 13).ink = inkOf(g.merit);
            cell(4, g.ticket.isEmpty() ? QStringLiteral("audit pending") : g.ticket, g.ticket.isEmpty() ? TextMuted : TextSoft, g.ticket.isEmpty() ? 12 : 13);
            icon(out, QRect(x + w - 14, line.top() + 11, 12, 12), "right", TextMuted, action);
        }
    }

    static void layoutCompared(Items& out, const social::MinerProfile& p, const QRect& card)
    {
        using namespace SocialDark;
        const auto& q = *p.other;
        const int x = card.left() + 13, w = card.width() - 26, top = card.top() + 8, col = w * 32 / 100;
        text(out, QRect(x, top, w / 2, 28), "Comparison", Text, 14, QFont::DemiBold);
        {
            const int size = QFontMetrics(font(Item{.pixels = 12, .weight = QFont::DemiBold})).horizontalAdvance("Recent Golds") + 34;
            auto& open = zone(out, QRect(x + w - size + 6, top + 2, size, 24), "alone", "Back to its last Golds");
            text(out, QRect(open.rect.left() + 8, top, size - 30, 28), "Recent Golds", Accent, 12, QFont::DemiBold);
            icon(out, QRect(x + w - 14, top + 8, 13, 13), "right", Accent);
        }
        const auto line = [&](int row, const QString& name, const QString& a, const QString& b, QRgb first = Text, QRgb second = Text) {
            const int y = top + 31 + row * 24;
            if (row) fill(out, QRect(x, y, w, 1), Border);
            text(out, QRect(x + 3, y, w - 2 * col - 9, 24), name, TextMuted, 12);
            text(out, QRect(x + w - 2 * col, y, col - 9, 24), a, first, 12, QFont::DemiBold, Right);
            text(out, QRect(x + w - col, y, col - 3, 24), b, second, 12, QFont::DemiBold, Right);
        };
        const auto& a = *p.career;
        const auto& b = *q.career;
        const auto rosettes = [](const social::MinerProfile& of) {
            quint64 sum = 0; bool all = true;
            for (int i = 2; i < 5; ++i) { bool ok = false; if (of.rosettes[i]) sum += QString(*of.rosettes[i]).remove(QChar(0x202f)).toULongLong(&ok); all &= ok; }
            return all ? profileNumber(sum) : dash();
        };
        line(0, "At block " + profileNumber(a.tip), plain(p.name), plain(q.name), Accent, Gold);
        line(1, QStringLiteral("Last %1 blocks").arg(std::min(100, a.tip)), QString::number(a.last100), QString::number(b.last100));
        line(2, "Golds", profileNumber(a.golds), profileNumber(b.golds));
        line(3, "Rosettes", rosettes(p), rosettes(q));
        line(4, "Validated positions", p.positions.value_or(dash()), q.positions.value_or(dash()));
        const auto best = [](const auto& gold) { return gold.gap ? QString::number(gold.gap) + QString::fromUtf8(" · ") + merit(gold.merit, 2) : merit(gold.merit, 3); };
        line(5, QString::fromUtf8("Best gap · merit"), best(a.best), best(b.best));
        line(6, "Current streak", QString::number(a.streak), QString::number(b.streak));
        line(7, "Longest streak", QString::number(a.longest), QString::number(b.longest));
    }

    static void drawIcon(QPainter& p, const QRectF& r, const QString& name, const QColor& ink)
    {
        p.save();
        p.translate(r.topLeft());
        p.scale(r.width() / 24, r.height() / 24);
        p.setPen(QPen(ink, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        if (name == "jump") { p.drawLine(QPointF(6, 18), QPointF(18, 6)); p.drawPolyline(QPolygonF{{7, 6}, {18, 6}, {18, 17}}); }
        else if (name == "right") p.drawPolyline(QPolygonF{{9, 6}, {15, 12}, {9, 18}});
        else if (name == "up") p.drawPolyline(QPolygonF{{6, 15}, {12, 9}, {18, 15}});
        else p.drawPolyline(QPolygonF{{6, 9}, {12, 15}, {18, 9}});
        p.restore();
    }
    static void paint(QPainter& painter, const Items& items, const QRect& panel, const QString& hoverAction = {}, const MinerProfileMoments& moments = {})
    {
        using namespace SocialDark;
        constexpr qreal Whole = 1800;  // of a found Gold, in milliseconds: its parts end sooner
        painter.save();
        painter.setClipRect(panel);
        painter.setRenderHint(QPainter::Antialiasing);
        openPart::paint(painter, panel);
        static const MeritTier tiers[]{MeritTier::Gold, MeritTier::Silver, MeritTier::Bronze, MeritTier::NearMiss};
        for (const auto& item : items) {
            const qreal at = item.clock ? moments.counted : moments.found, ms = at * Whole;
            const bool hover = item.enabled && !hoverAction.isEmpty() && (item.action.isEmpty() ? item.subject : item.action) == hoverAction;
            painter.setFont(font(item));
            switch (item.kind) {
            case Item::Fill:
                if (item.fraction > 0) {
                    painter.setPen(item.edge.isValid() ? QPen(item.edge, 1) : QPen(Qt::NoPen));
                    painter.setBrush(item.ink);
                    const qreal in = item.edge.isValid() ? .5 : 0;
                    painter.drawRoundedRect(QRectF(item.rect).adjusted(in, in, -in, -in), item.fraction, item.fraction);
                } else painter.fillRect(item.rect, item.ink);
                break;
            case Item::Avatar: {
                painter.setPen(item.fraction > 0 ? QPen(color(Gold), 2) : QPen(Qt::NoPen));
                painter.setBrush(avatar(item.subject));
                painter.drawEllipse(item.rect.adjusted(1, 1, -1, -1));
                const auto portrait = item.rect.adjusted(2, 2, -2, -2);
                if (SocialDrawFace(&painter, portrait, item.faceSubject) || SocialDrawFace(&painter, portrait, item.subject)) break;
                painter.setPen(item.ink);
                painter.drawText(item.rect, item.align, item.text);
                break;
            }
            case Item::Rosette:
                if (item.lit && at < 1 && item.rosette) {  // it opens where it stands, after a short fall
                    const qreal open = motion::part(ms, 0, 900);
                    painter.save();
                    painter.setOpacity(std::min<qreal>(1, 5 * open));
                    motion::rosette(painter, tiers[item.rosette - 1], QRectF(item.rect).center() - QPointF(0, 4 * (1 - motion::soft(2 * open))), item.rect.height(), open);
                    painter.restore();
                } else (item.rosette ? gapRosetteIcon(tiers[item.rosette - 1], false) : quadrigantiumRosetteIcon()).paint(&painter, item.rect);
                break;
            case Item::Bar:
                painter.setPen(Qt::NoPen);
                painter.setBrush(color(BorderStrong));
                painter.drawRoundedRect(item.rect, 1, 1);
                painter.setBrush(item.ink);
                painter.drawRoundedRect(QRect(item.rect.left(), item.rect.top(), qRound(item.rect.width() * qBound(0., item.fraction, 1.)), item.rect.height()), 1, 1);
                break;
            case Item::Button: {
                painter.setPen(QPen(color(item.chosen ? Accent : hover ? AccentDim : BorderStrong), 1));
                painter.setBrush(color(hover ? Raised : item.chosen ? Selected : Surface));
                painter.drawRoundedRect(QRectF(item.rect).adjusted(.5, .5, -.5, -.5), 6, 6);
                painter.setPen(hover && !item.chosen ? color(Text) : item.ink);
                const auto room = item.second ? item.rect.adjusted(10, 0, -24, 0) : item.rect;  // a list to choose from keeps room for its arrow
                painter.drawText(room, item.align, painter.fontMetrics().elidedText(item.text, item.elide, room.width()));
                break;
            }
            case Item::Zone:
                if (hover) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(color(item.fraction > 0 ? Selected : Hover, item.fraction > 0 ? 150 : 255));
                    painter.drawRoundedRect(item.rect, item.fraction, item.fraction);
                }
                if (item.lit && at < 1) motion::sweep(painter, item.rect, item.ink.isValid() ? item.ink : color(Accent), at);
                break;
            case Item::Day:
                if (item.chosen || hover) painter.fillRect(item.rect, color(Selected, 119));
                if (item.chosen) {
                    painter.setRenderHint(QPainter::Antialiasing, false);
                    painter.setPen(QPen(color(TextMuted), 1, Qt::DashLine));
                    painter.drawLine(item.rect.center().x(), item.rect.top(), item.rect.center().x(), item.rect.bottom());
                    painter.setRenderHint(QPainter::Antialiasing);
                }
                break;
            case Item::Column: {
                // At opening each bar rises after the one before it; a new Gold makes its own grow.
                qreal high = motion::between(item.from.height(), item.rect.height(), motion::standard().valueForProgress(motion::part(ms, 0, 620)));
                if (moments.opened < 1) high *= motion::soft(2 * moments.opened - item.place / 1000.);
                if (high <= 0) break;
                const QRectF bar(item.rect.left(), item.rect.top() + item.rect.height() - high, item.rect.width(), high);
                const qreal r = std::min<qreal>(3, std::min(bar.width() / 2, high));
                QPainterPath path(bar.bottomLeft());
                path.lineTo(bar.left(), bar.top() + r); path.quadTo(bar.topLeft(), bar.topLeft() + QPointF(r, 0));
                path.lineTo(bar.right() - r, bar.top()); path.quadTo(bar.topRight(), bar.topRight() + QPointF(0, r));
                path.lineTo(bar.bottomRight()); path.closeSubpath();
                if (item.chosen) painter.fillPath(path, item.edge);
                else {
                    QLinearGradient light(bar.topLeft(), bar.bottomLeft());
                    light.setColorAt(0, item.ink);
                    light.setColorAt(1, color(item.second ? QRgb(DuoFoot) : QRgb(AccentDeep)));
                    painter.fillPath(path, light);
                    painter.fillRect(QRectF(bar.left() + r * .6, bar.top(), bar.width() - r * 1.2, 1), item.edge);
                }
                if (item.from != item.rect && at < 1) {
                    painter.fillPath(path, color(Gold, int(245 * (1 - motion::soft(motion::part(ms, 500, Whole))))));
                    motion::drawGlow(painter, QPointF(bar.center().x(), bar.top()), 22, color(Gold), motion::bump(ms, 0, Whole) * .7);
                }
                break;
            }
            case Item::Icon: drawIcon(painter, item.rect, item.text, hover ? color(Text) : item.ink); break;
            case Item::Text: {
                const auto metrics = painter.fontMetrics();
                if (!item.was.isEmpty() && ms < 620) {
                    const bool right = item.align & Qt::AlignRight;
                    QRectF box = item.rect;
                    if (item.align & Qt::AlignHCenter) { const int w = std::max(metrics.horizontalAdvance(item.text), metrics.horizontalAdvance(item.was)); box = QRectF(item.rect.center().x() - w / 2., item.rect.top(), w, item.rect.height()); }
                    motion::rollText(painter, box, item.was, item.text, ms / 620, item.ink, right);
                    break;
                }
                painter.setPen(item.ink);
                painter.drawText(item.rect, item.align, metrics.elidedText(item.text, item.elide, item.rect.width()));
                break;
            }
            }
        }
        painter.restore();
    }
    // The enabled action under a point, or nothing. What was drawn last is on top.
    static QString hit(const Items& items, const QPoint& at)
    {
        for (auto item = items.crbegin(); item != items.crend(); ++item)
            if ((item->kind == Item::Button || item->kind == Item::Zone || item->kind == Item::Day) && item->rect.contains(at)) return item->enabled ? item->action : QString{};
        return {};
    }
    // What a bar, a figure or a line says under the pointer.
    static QString tip(const Items& items, const QPoint& at)
    {
        for (auto item = items.crbegin(); item != items.crend(); ++item)
            if (!item->tip.isEmpty() && item->rect.contains(at)) return item->tip;
        return {};
    }
    static QRect placeOf(const Items& items, const QString& action)
    {
        for (const auto& item : items) if (item.action == action) return item.rect;
        return {};
    }
};
}
