#pragma once
// The emoji of the chat (Alex, 23 Dec 2026): the pictures Discord uses, Twemoji, embedded in Horizon so that every
// computer shows the same ones, and a collection of PGN's own about prime numbers and prime gaps.
//
// What travels in a message is unchanged. A standard emoji is its Unicode characters, so an earlier Horizon and any
// other program still show it with their own font. A PGN emoji is the text ":gap:", which an earlier Horizon shows as
// written. Nothing here reads the disk or the network: the pictures are inside the program (assets/emoji/emoji.qrc).
// Interface thread only.
#include "ui/quadrigantium_rosette.h"
#include <QByteArray>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QRegularExpression>
#include <QResource>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextImageFormat>
#include <QUrl>
#include <QVector>
#include <QtEndian>
#include <algorithm>

namespace pgn::ui {
// A span of a text and the picture that stands for it. `pgn` says which collection `index` is counted in.
struct SocialEmojiFound { int start{}, length{}, index{}; bool pgn{}; };

// ---- The standard emoji: Twemoji 17.0.3 (CC-BY 4.0), 1,914 pictures in the 9 groups of Unicode. ----
class SocialEmoji {
public:
    struct One { QString text, name; int group{}; qint64 offset{}; int length{}; };
    // The pictures inside the program. A program built without them shows every emoji as the text it is.
    static SocialEmoji& shared()
    {
        static SocialEmoji all = [] { SocialEmoji made; const QResource pack(QStringLiteral(":/emoji/twemoji.pack")); if (pack.isValid()) made.load(pack.uncompressedData()); return made; }();
        return all;
    }
    // The pack built by assets/emoji/build_pack.py. One that does not read as expected leaves the chat without pictures:
    // every emoji then shows as the text it is.
    void load(const QByteArray& pack)
    {
        static const QByteArray magic("PGNEMOJI1\n");
        one_.clear(); groups_.clear(); byText_.clear(); first_.clear(); images_.clear(); longest_ = 0; pack_.clear(); base_ = 0;
        if (!pack.startsWith(magic) || pack.size() < magic.size() + 4) return;
        const auto size = qFromLittleEndian<quint32>(pack.constData() + magic.size());
        const qsizetype base = magic.size() + 4 + qsizetype(size);
        if (base > pack.size()) return;
        const auto root = QJsonDocument::fromJson(QByteArray::fromRawData(pack.constData() + magic.size() + 4, qsizetype(size))).object();
        if (root.value("v").toInt() != 1) return;
        for (const auto& group : root.value("groups").toArray()) groups_ << group.toString();
        const auto list = root.value("e").toArray();
        one_.reserve(list.size());
        for (const auto& value : list) {
            const auto e = value.toArray();
            One one{e.at(0).toString(), e.at(2).toString(), e.at(1).toInt(), qint64(e.at(3).toDouble()), e.at(4).toInt()};
            if (one.text.isEmpty() || one.group < 0 || one.group >= groups_.size() || one.offset < 0 || one.length <= 0
                || base + one.offset + one.length > pack.size()) continue;
            const int index = int(one_.size());
            one_.append(one);
            spell(one.text, index);
            for (const auto& other : e.at(5).toArray()) spell(other.toString(), index);
        }
        pack_ = pack; base_ = base;
    }
    bool empty() const { return one_.isEmpty(); }
    const QVector<One>& all() const { return one_; }
    const QStringList& groups() const { return groups_; }
    int indexOf(const QString& text) const { return byText_.value(text, -1); }
    // ":grinning_face:", the name as it is typed and shown under the pictures.
    static QString code(const QString& name)
    {
        QString out; out.reserve(name.size() + 2); out += QChar(':');
        for (const auto ch : name.toLower()) {
            if (ch.isLetterOrNumber()) out += ch;
            else if (!out.endsWith(QChar('_')) && out.size() > 1) out += QChar('_');
        }
        while (out.endsWith(QChar('_'))) out.chop(1);
        return out + QChar(':');
    }
    // Every emoji of `text`, longest spelling first. A skin tone written after a hand or a face is part of its span: the
    // default picture stands for every tone.
    QVector<SocialEmojiFound> find(const QString& text) const
    {
        QVector<SocialEmojiFound> out;
        if (one_.isEmpty() || text.isEmpty()) return out;
        QString plain; QVector<int> at;
        plain.reserve(text.size()); at.reserve(text.size() + 1);
        for (int i = 0; i < text.size(); ++i) {
            if (!plain.isEmpty() && i + 1 < text.size() && text.at(i).unicode() == 0xD83C
                && text.at(i + 1).unicode() >= 0xDFFB && text.at(i + 1).unicode() <= 0xDFFF) { ++i; continue; }
            plain.append(text.at(i)); at.append(i);
        }
        at.append(int(text.size()));
        for (int i = 0; i < plain.size();) {
            int length = 0, index = -1;
            if (first_.contains(plain.at(i).unicode()))
                for (int n = qMin(longest_, int(plain.size()) - i); n > 0; --n) {
                    const auto known = byText_.constFind(plain.mid(i, n));
                    if (known != byText_.cend()) { length = n; index = *known; break; }
                }
            if (index < 0) { ++i; continue; }
            out.append({at[i], at[i + length] - at[i], index, false});
            i += length;
        }
        return out;
    }
    // The pictures whose name holds every word asked for.
    QVector<int> search(const QString& words) const
    {
        QVector<int> out;
        const auto asked = words.toLower().split(QRegularExpression("[\\s_:]+"), Qt::SkipEmptyParts);
        if (asked.isEmpty()) return out;
        for (int i = 0; i < one_.size(); ++i) {
            bool every = true;
            for (const auto& word : asked) if (!one_[i].name.contains(word, Qt::CaseInsensitive)) { every = false; break; }
            if (every) out.append(i);
        }
        return out;
    }
    // The picture `pixels` wide, decoded the first time it is asked for at that size.
    QImage image(int index, int pixels) const
    {
        if (index < 0 || index >= one_.size() || pixels <= 0 || pixels > 512) return {};
        const quint64 key = (quint64(index) << 16) | quint64(pixels);
        if (const auto known = images_.constFind(key); known != images_.cend()) return *known;
        QImage full, made;
        if (full.loadFromData(reinterpret_cast<const uchar*>(pack_.constData() + base_ + one_[index].offset), one_[index].length, "png") && !full.isNull())
            made = full.convertToFormat(QImage::Format_ARGB32_Premultiplied).scaled(pixels, pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (images_.size() > 6000) images_.clear();
        images_.insert(key, made);
        return made;
    }

private:
    void spell(const QString& text, int index)
    {
        if (text.isEmpty() || byText_.contains(text)) return;
        byText_.insert(text, index); first_.insert(text.at(0).unicode()); longest_ = qMax(longest_, int(text.size()));
    }
    QVector<One> one_; QStringList groups_; QHash<QString, int> byText_; QSet<char16_t> first_; int longest_{};
    QByteArray pack_; qsizetype base_{};
    mutable QHash<quint64, QImage> images_;
};

// ---- PGN's own emoji: prime gaps, families of primes, great results, proofs, and the signs of Horizon. ----
// Each is drawn by the program on a canvas 36 wide, from a short recipe:
//   c cx cy r fill            a disc
//   r x y w h corner fill     a rounded rectangle
//   p fill stroke width dash  a path, then its commands: M x y, L x y, H x, V y, Q cx cy x y, Z, and h, v, l from where
//                             the pen is ("-" for no fill or no stroke; dash 0 for a full line)
//   a cx cy r from sweep stroke width    an arc, in degrees, anticlockwise from three o'clock
//   t x y size fill text      a text centred on x, its base line on y
//   rosette gold|silver|bronze|rust|quad    the rosette Horizon already draws
//   logo                      PGN's mark
class SocialPgnEmoji {
public:
    struct One { QString code, name, group, recipe; };
    static const QVector<One>& all()
    {
        static const QVector<One> list = [] {
            const QString tile = "r 2 6 32 24 6 %1;t 18 %4 %3 %2 %5", disc = "c 18 18 16 %1;t 18 %4 %3 %2 %5";
            const auto T = [&](const QString& fill, const QString& ink, int size, const QString& text) { return tile.arg(fill, ink).arg(size).arg(18 + size * .36, 0, 'f', 1).arg(text); };
            const auto D = [&](const QString& fill, const QString& ink, int size, const QString& text) { return disc.arg(fill, ink).arg(size).arg(18 + size * .36, 0, 'f', 1).arg(text); };
            const QString gaps = "Prime gaps", families = "Families of primes", results = "Tools and great results", proofs = "Proof and research", horizon = "PGN and Horizon";
            return QVector<One>{
                {"gap", "the gap between two primes", gaps, "p - #FFAC33 3 0 M 6 16 Q 18 0 30 16;c 6 25 5 #1D9E75;c 30 25 5 #1D9E75;c 14 25 1.6 #99AAB5;c 18 25 1.6 #99AAB5;c 22 25 1.6 #99AAB5"},
                {"merit", "merit", gaps, "a 18 25 13 180 -180 #99AAB5 5;a 18 25 13 180 -120 #FFAC33 5;p - #DD2E44 2.5 0 M 18 25 L 26 13;c 18 25 3 #DD2E44"},
                {"maxgap", "maximal gap", gaps, "p - #99AAB5 2.5 0 M 3 28 Q 7 19 11 28;p - #99AAB5 2.5 0 M 25 28 Q 29 19 33 28;p - #FFAC33 3 0 M 11 28 Q 18 -4 25 28;c 3 29 2.5 #1D9E75;c 11 29 2.5 #1D9E75;c 25 29 2.5 #1D9E75;c 33 29 2.5 #1D9E75"},
                {"1132", "the maximal gap of 1999", gaps, T("#FFAC33", "#5C3A00", 12, "1132")},
                {"cramer", "Cramer's conjecture", gaps, T("#AA8ED6", "#2E1A5C", 12, QString::fromUtf8("ln\u00b2p"))},
                {"246", "bounded gaps", gaps, T("#55ACEE", "#0B3558", 14, "246")},
                {"bertrand", "Bertrand's postulate", gaps, "p - #99AAB5 2.5 0 M 4 20 H 32;p - #99AAB5 2.5 0 M 6 15 V 25 M 30 15 V 25;c 19 20 4.5 #FFAC33;t 6 34 8 #99AAB5 n;t 30 34 8 #99AAB5 2n"},
                {"legendre", "Legendre's conjecture", gaps, "p - #99AAB5 2.5 0 M 2 17 H 11 V 26 H 2 Z;p - #99AAB5 2.5 0 M 21 12 H 34 V 25 H 21 Z;c 16 22 3.5 #FFAC33"},
                {"firstocc", "first occurrence", gaps, "p - #FFAC33 3 0 M 5 31 Q 18 10 31 31;p - #99AAB5 2.5 0 M 18 3 V 20;p #DD2E44 - 0 0 M 18 3 L 29 7.5 L 18 12 Z"},
                {"desert", "a desert without primes", gaps, "c 26 10 6 #FFAC33;p #F4C27A - 0 0 M 2 31 Q 11 17 20 26 Q 27 32 34 22 V 34 H 2 Z;c 6 31 2.5 #1D9E75;c 31 31 2.5 #1D9E75"},
                {"prime", "a prime", families, D("#FFAC33", "#5C3A00", 20, "p")},
                {"twin", "twin primes", families, "c 12 16 9 #1D9E75;c 24 16 9 #5DCAA5;t 18 35 9 #99AAB5 +2"},
                {"cousin", "cousin primes", families, "c 9 16 7.5 #55ACEE;c 27 16 7.5 #8CCAF7;t 18 35 9 #99AAB5 +4"},
                {"sexy", "sexy primes", families, "c 7 16 6 #DD2E44;c 29 16 6 #F4909C;p - #99AAB5 2 2 M 14 16 H 22;t 18 35 9 #99AAB5 +6"},
                {"tuple", "a constellation of primes", families, "r 2 2 32 32 7 #1B2B4B;p - #55ACEE 1.2 0 M 8 11 L 16 7 L 26 12 L 22 22 L 12 20 Z M 12 20 L 17 29 L 22 22;c 8 11 2.4 #FFAC33;c 16 7 2.4 #FFAC33;c 26 12 2.4 #FFAC33;c 22 22 2.4 #FFAC33;c 12 20 2.4 #FFAC33;c 17 29 2.4 #FFAC33"},
                {"mersenne", "Mersenne primes", families, T("#77B255", "#1F3D0A", 11, QString::fromUtf8("2\u207f\u22121"))},
                {"germain", "Sophie Germain primes", families, T("#F4ABBA", "#6B1730", 11, "2p+1")},
                {"primorial", "primorial", families, T("#1D9E75", "#E1F5EE", 16, "p#")},
                {"two", "the only even prime", families, D("#55ACEE", "#0B3558", 22, "2")},
                {"57", "Grothendieck's prime", families, D("#AA8ED6", "#2E1A5C", 16, "57")},
                {"sieve", "the sieve of Eratosthenes", results, "r 3 3 9 9 2 #99AAB5;r 25 3 9 9 2 #99AAB5;r 3 25 9 9 2 #99AAB5;r 14 14 9 9 2 #99AAB5;r 14 3 9 9 2 #FFAC33;r 3 14 9 9 2 #FFAC33;r 25 14 9 9 2 #FFAC33;r 14 25 9 9 2 #FFAC33;r 25 25 9 9 2 #FFAC33"},
                {"ulam", "Ulam's spiral", results, "p - #1D9E75 2.6 0 M 18 18 h 5 v -5 h -10 v 10 h 15 v -15 h -20 v 20 h 25;c 18 18 2.6 #FFAC33;c 13 13 2 #FFAC33;c 28 8 2 #FFAC33;c 8 28 2 #FFAC33"},
                {"zeta", "Riemann's zeta function", results, D("#744EAA", "#F1E9FB", 21, QString::fromUtf8("\u03b6"))},
                {"critical", "the critical line", results, "p - #99AAB5 2 0 M 4 30 H 32;p - #55ACEE 2.5 0 M 18 3 V 33;c 18 7 3 #FFAC33;c 18 15 3 #FFAC33;c 18 23 3 #FFAC33"},
                {"pnt", "the prime number theorem", results, "p - #99AAB5 2 0 M 5 4 V 31 H 33;p - #FFAC33 2.4 0 M 6 30 h 4 v -5 h 4 v -4 h 5 v -4 h 5 v -3 h 6 v -3;p - #55ACEE 2 0 M 6 30 Q 14 15 32 10"},
                {"euclid", "infinitely many primes", results, QString("r 2 2 32 32 7 #1B2B4B;t 18 26 24 #FFAC33 ") + QString::fromUtf8("\u221e")},
                {"goldbach", "Goldbach's conjecture", results, T("#1D9E75", "#E1F5EE", 13, "p+q")},
                {"greentao", "Green and Tao", results, "p - #99AAB5 2 0 M 3 18 H 33;c 5 18 3.2 #1D9E75;c 11.5 18 3.2 #1D9E75;c 18 18 3.2 #1D9E75;c 24.5 18 3.2 #1D9E75;c 31 18 3.2 #1D9E75;p - #FFAC33 1.6 0 M 5 26 Q 8.2 30 11.5 26 Q 14.7 30 18 26 Q 21.2 30 24.5 26 Q 27.7 30 31 26"},
                {"1729", "Ramanujan's taxi", results, "r 10 7 16 10 3 #FFCC4D;r 13 9.5 10 5 1 #BDDDF4;r 3 15 30 11 3.5 #FFCC4D;p - #292F33 1.6 0 M 5 20 h 3 v 3 h 3 v -3 h 3 v 3 h 3 v -3 h 3 v 3 h 3 v -3 h 3 v 3 h 3 v -3 h 2;c 11 27 4 #292F33;c 25 27 4 #292F33;c 11 27 1.5 #99AAB5;c 25 27 1.5 #99AAB5"},
                {"thebook", "the Book of Erdos", results, "r 6 4 25 28 3 #3B88C3;r 6 27 25 5 2 #E1E8ED;r 6 4 4 28 2 #226699;p #FFAC33 - 0 0 M 20 9 L 22 14 L 27 14 L 23 17 L 24.5 22 L 20 19 L 15.5 22 L 17 17 L 13 14 L 18 14 Z"},
                {"qed", "end of proof", proofs, "r 3 3 30 30 6 #292F33;r 12 12 12 12 0 #E1E8ED"},
                {"conjecture", "a conjecture", proofs, D("#FFAC33", "#5C3A00", 22, "?")},
                {"theorem", "a theorem", proofs, "c 18 18 16 #77B255;p - #FFFFFF 3.5 0 M 10 18.5 L 15.5 24 L 26.5 12.5"},
                {"lemma", "a lemma", proofs, "p - #1D9E75 3.5 0 M 4 31 h 9 v -8 h 9 v -8 h 10;c 8.5 25 3 #FFAC33"},
                {"counter", "a counterexample", proofs, "p #FFAC33 - 0 0 M 21 2 L 7 20 L 16 20 L 12 34 L 29 14 L 20 14 Z"},
                {"pgn", "PGN", horizon, "logo"},
                {"gold", "a Gold", horizon, "rosette gold"},
                {"silver", "a Silver rosette", horizon, "rosette silver"},
                {"bronze", "a Bronze rosette", horizon, "rosette bronze"},
                {"rust", "a near miss", horizon, "rosette rust"},
                {"quad", "merit 40", horizon, "rosette quad"},
                {"ticket", "a ticket", horizon, "p #FFAC33 - 0 0 M 3 11 Q 3 8 6 8 H 30 Q 33 8 33 11 V 15 Q 30 18 33 21 V 25 Q 33 28 30 28 H 6 Q 3 28 3 25 V 21 Q 6 18 3 15 Z;p - #5C3A00 1.6 2.5 M 23 10 V 26;p - #5C3A00 2 0 M 9 15 h 9 M 9 20 h 6"},
                {"audit", "the two audits", horizon, "p - #77B255 3.5 0 M 3 18 L 8.5 24 L 18 11;p - #1D9E75 3.5 0 M 15 20.5 L 20.5 26 L 33 10"},
                {"record", "a record", horizon, "r 3 20 10 13 1.5 #99AAB5;r 13 12 10 21 1.5 #FFAC33;r 23 24 10 9 1.5 #C1694F;t 18 24 9 #5C3A00 1;p #FFAC33 - 0 0 M 18 2 L 19.6 6 L 24 6 L 20.5 8.6 L 21.8 12.5 L 18 10 L 14.2 12.5 L 15.5 8.6 L 12 6 L 16.4 6 Z"},
                {"block", "a block", horizon, "p #9FE1CB - 0 0 M 18 3 L 32 10.5 L 18 18 L 4 10.5 Z;p #1D9E75 - 0 0 M 4 10.5 L 18 18 L 18 34 L 4 26.5 Z;p #0F6E56 - 0 0 M 32 10.5 L 18 18 L 18 34 L 32 26.5 Z"},
            };
        }();
        return list;
    }
    static int indexOf(const QString& code)
    {
        static const QHash<QString, int> byCode = [] { QHash<QString, int> out; const auto& list = all(); for (int i = 0; i < list.size(); ++i) out.insert(list[i].code, i); return out; }();
        return byCode.value(code, -1);
    }
    // Every ":code:" of `text` that names an emoji of the collection.
    static QVector<SocialEmojiFound> find(const QString& text)
    {
        QVector<SocialEmojiFound> out;
        // Not inside a word or a time: "10:57:03" holds no emoji.
        static const QRegularExpression token("(?<![A-Za-z0-9]):([a-z0-9]{2,12}):(?![A-Za-z0-9])");
        for (auto found = token.globalMatch(text); found.hasNext();) {
            const auto match = found.next();
            const int index = indexOf(match.captured(1));
            if (index >= 0) out.append({int(match.capturedStart()), int(match.capturedLength()), index, true});
        }
        return out;
    }
    static QVector<int> search(const QString& words)
    {
        QVector<int> out;
        const auto asked = words.toLower().split(QRegularExpression("[\\s_:]+"), Qt::SkipEmptyParts);
        const auto& list = all();
        for (int i = 0; i < list.size() && !asked.isEmpty(); ++i) {
            bool every = true;
            for (const auto& word : asked) if (!list[i].code.contains(word) && !list[i].name.contains(word, Qt::CaseInsensitive)) { every = false; break; }
            if (every) out.append(i);
        }
        return out;
    }
    static QImage image(int index, int pixels)
    {
        const auto& list = all();
        if (index < 0 || index >= list.size() || pixels <= 0 || pixels > 512) return {};
        static QHash<quint64, QImage> cache;
        const quint64 key = (quint64(index) << 16) | quint64(pixels);
        if (const auto known = cache.constFind(key); known != cache.cend()) return *known;
        QImage out(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
        out.fill(Qt::transparent);
        {
            QPainter painter(&out);
            painter.setRenderHint(QPainter::Antialiasing); painter.setRenderHint(QPainter::SmoothPixmapTransform); painter.setRenderHint(QPainter::TextAntialiasing);
            draw(painter, list[index].recipe, pixels);
        }
        if (cache.size() > 800) cache.clear();
        cache.insert(key, out);
        return out;
    }

private:
    static void draw(QPainter& painter, const QString& recipe, int pixels)
    {
        if (recipe == "logo") {
            const QImage mark(":/frontier/app-icon.png");
            if (!mark.isNull()) painter.drawImage(QRect(0, 0, pixels, pixels), mark);
            return;
        }
        if (recipe.startsWith("rosette ")) {
            const auto which = recipe.mid(8);
            const QIcon icon = which == "quad" ? quadrigantiumRosetteIcon()
                : gapRosetteIcon(which == "gold" ? MeritTier::Gold : which == "silver" ? MeritTier::Silver : which == "bronze" ? MeritTier::Bronze : MeritTier::NearMiss, false);
            // The largest drawing Horizon has of it, brought to the height asked for.
            QSize most;
            for (const auto& size : icon.availableSizes()) if (size.height() > most.height()) most = size;
            const QPixmap rosette = icon.pixmap(most.isValid() ? most : QSize(pixels, pixels));
            if (rosette.isNull()) return;
            QSizeF fit = rosette.size();
            fit.scale(pixels, pixels, Qt::KeepAspectRatio);
            painter.drawPixmap(QRectF((pixels - fit.width()) / 2, (pixels - fit.height()) / 2, fit.width(), fit.height()), rosette, QRectF(rosette.rect()));
            return;
        }
        painter.scale(pixels / 36., pixels / 36.);
        for (const auto& step : recipe.split(QChar(';'), Qt::SkipEmptyParts)) {
            const auto w = step.split(QChar(' '), Qt::SkipEmptyParts);
            const auto n = [&](int i) { return i < w.size() ? w[i].toDouble() : 0.; };
            const auto colour = [&](int i) { return i < w.size() && w[i] != "-" ? QColor(w[i]) : QColor(); };
            if (w.isEmpty()) continue;
            if (w[0] == "c" && w.size() >= 5) { painter.setPen(Qt::NoPen); painter.setBrush(colour(4)); painter.drawEllipse(QPointF(n(1), n(2)), n(3), n(3)); }
            else if (w[0] == "r" && w.size() >= 7) { painter.setPen(Qt::NoPen); painter.setBrush(colour(6)); painter.drawRoundedRect(QRectF(n(1), n(2), n(3), n(4)), n(5), n(5)); }
            else if (w[0] == "a" && w.size() >= 8) {
                QPen pen(colour(6), n(7)); pen.setCapStyle(Qt::RoundCap); painter.setPen(pen); painter.setBrush(Qt::NoBrush);
                painter.drawArc(QRectF(n(1) - n(3), n(2) - n(3), 2 * n(3), 2 * n(3)), qRound(n(4) * 16), qRound(n(5) * 16));
            }
            else if (w[0] == "t" && w.size() >= 6) {
                QFont font("Segoe UI"); font.setPixelSize(qMax(1, qRound(n(3)))); font.setWeight(QFont::Medium); painter.setFont(font);
                const auto text = w.mid(5).join(QChar(' '));
                painter.setPen(colour(4)); painter.drawText(QPointF(n(1) - QFontMetricsF(font).horizontalAdvance(text) / 2, n(2)), text);
            }
            else if (w[0] == "p" && w.size() >= 6) {
                QPainterPath path; QPointF pen;
                for (int i = 5; i < w.size();) {
                    const auto command = w[i++];
                    const auto next = [&] { return i < w.size() ? w[i++].toDouble() : 0.; };
                    if (command == "M") { const double x = next(), y = next(); pen = {x, y}; path.moveTo(pen); }
                    else if (command == "L") { const double x = next(), y = next(); pen = {x, y}; path.lineTo(pen); }
                    else if (command == "l") { const double x = next(), y = next(); pen += QPointF(x, y); path.lineTo(pen); }
                    else if (command == "H") { pen.setX(next()); path.lineTo(pen); }
                    else if (command == "h") { pen.rx() += next(); path.lineTo(pen); }
                    else if (command == "V") { pen.setY(next()); path.lineTo(pen); }
                    else if (command == "v") { pen.ry() += next(); path.lineTo(pen); }
                    else if (command == "Q") { const double cx = next(), cy = next(), x = next(), y = next(); pen = {x, y}; path.quadTo(QPointF(cx, cy), pen); }
                    else if (command == "Z") { path.closeSubpath(); pen = path.currentPosition(); }
                }
                const auto fill = colour(1), stroke = colour(2);
                QPen line(Qt::NoPen);
                if (stroke.isValid() && n(3) > 0) {
                    line = QPen(stroke, n(3)); line.setCapStyle(Qt::RoundCap); line.setJoinStyle(Qt::RoundJoin);
                    if (n(4) > 0) { line.setCapStyle(Qt::FlatCap); line.setDashPattern({n(4) / n(3), n(4) / n(3)}); }
                }
                painter.setPen(line); painter.setBrush(fill.isValid() ? QBrush(fill) : QBrush(Qt::NoBrush)); painter.drawPath(path);
            }
        }
    }
};

// Every emoji of a text, standard and PGN's, in the order of the text.
inline QVector<SocialEmojiFound> SocialEmojiSpans(const QString& text)
{
    auto out = SocialEmoji::shared().find(text);
    out += SocialPgnEmoji::find(text);
    std::sort(out.begin(), out.end(), [](const SocialEmojiFound& a, const SocialEmojiFound& b) { return a.start < b.start; });
    return out;
}
inline QImage SocialEmojiImage(const SocialEmojiFound& found, int pixels)
{
    return found.pgn ? SocialPgnEmoji::image(found.index, pixels) : SocialEmoji::shared().image(found.index, pixels);
}
// Shows the emoji of a laid-out text with the pictures that come with Horizon, the same on every computer, in place of
// whatever font this computer has. The text the document was made from is not touched. A text made only of emoji, at
// most `aloneMost` of them, shows them `alone` pixels wide, as in Discord; elsewhere they are `within` pixels wide, the
// height of a line. Text shown as code keeps its characters. Returns how many pictures were placed.
inline int SocialEmojiInDocument(QTextDocument& document, int within, int alone, int aloneMost)
{
    const QString text = document.toPlainText();
    const auto found = SocialEmojiSpans(text);
    if (found.isEmpty()) return 0;
    bool only = found.size() <= aloneMost;
    int at = 0;
    for (const auto& one : found) {
        for (; only && at < one.start; ++at) if (!text.at(at).isSpace()) only = false;
        at = one.start + one.length;
    }
    for (; only && at < text.size(); ++at) if (!text.at(at).isSpace()) only = false;
    const int pixels = only ? alone : within;
    const qreal ratio = qGuiApp ? qGuiApp->devicePixelRatio() : 1.;
    int placed = 0;
    // From the end, so that the places still to be replaced do not move.
    for (auto one = found.crbegin(); one != found.crend(); ++one) {
        QTextCursor cursor(&document);
        cursor.setPosition(one->start + 1);
        if (cursor.charFormat().fontFamilies().toStringList().contains(QStringLiteral("Consolas"))) continue;
        const QImage image = SocialEmojiImage(*one, qMax(1, qRound(pixels * ratio)));
        if (image.isNull()) continue;
        const QString name = QStringLiteral("pgn-emoji:%1/%2/%3").arg(one->pgn ? QStringLiteral("pgn") : QStringLiteral("std")).arg(one->index).arg(image.width());
        document.addResource(QTextDocument::ImageResource, QUrl(name), image);
        QTextImageFormat picture;
        picture.setName(name); picture.setWidth(pixels); picture.setHeight(pixels); picture.setVerticalAlignment(QTextCharFormat::AlignMiddle);
        cursor.setPosition(one->start);
        cursor.setPosition(one->start + one->length, QTextCursor::KeepAnchor);
        cursor.insertImage(picture);
        ++placed;
    }
    return placed;
}
} // namespace pgn::ui
