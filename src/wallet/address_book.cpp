#include "wallet/address_book.h"
#include "app/horizon_home.h"
#include "wallet/csv_text.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStorageInfo>
#include <QStringDecoder>
#include <algorithm>
#include <memory>

namespace pgn::wallet {
namespace {
const QString Schema = QStringLiteral("PGN_ADDRESS_BOOK_V1");

// Signs that are drawn as nothing, or as a space, and are not of the "format" kind that is always left out.
bool drawnAsNothing(char16_t letter)
{
    return letter == 0x034f || letter == 0x115f || letter == 0x1160 || letter == 0x2800 || letter == 0x3164 || letter == 0xffa0;
}
bool variation(char16_t letter) { return letter >= 0xfe00 && letter <= 0xfe0f; }
// What two names have in common when only a computer tells them apart: full-width letters, capitals, invisible signs.
QString nameKey(const QString& name)
{
    auto key = cleanContactText(name, AddressBook::NameLength).normalized(QString::NormalizationForm_KC).toCaseFolded();
    key.removeIf([](QChar letter) { return letter.unicode() == 0x200d || variation(letter.unicode()); });
    return key.simplified();
}
// The same name for the eye: the letters of other alphabets drawn like Latin ones, 0 for o and 1 for l. A part of the
// table of Unicode (UTS 39, confusables.txt); it only warns, so a missing letter costs a warning and never a contact.
QString nameSkeleton(const QString& name)
{
    static const QHash<char16_t, char> drawn{
        {u'а', 'a'}, {u'в', 'b'}, {u'с', 'c'}, {u'ԁ', 'd'}, {u'е', 'e'}, {u'һ', 'h'}, {u'н', 'h'}, {u'і', 'l'}, {u'ј', 'j'}, {u'к', 'k'}, {u'ӏ', 'l'},
        {u'м', 'm'}, {u'о', 'o'}, {u'р', 'p'}, {u'ԛ', 'q'}, {u'г', 'r'}, {u'ѕ', 's'}, {u'т', 't'}, {u'у', 'y'}, {u'ѵ', 'v'}, {u'ԝ', 'w'}, {u'х', 'x'},
        {u'α', 'a'}, {u'β', 'b'}, {u'ε', 'e'}, {u'η', 'h'}, {u'ι', 'l'}, {u'κ', 'k'}, {u'μ', 'm'}, {u'ν', 'v'}, {u'ο', 'o'}, {u'ρ', 'p'}, {u'τ', 't'},
        {u'υ', 'y'}, {u'χ', 'x'}, {u'ζ', 'z'}, {u'ı', 'l'}, {u'i', 'l'}, {u'1', 'l'}, {u'|', 'l'}, {u'0', 'o'}};
    auto text = nameKey(name);
    for (auto& letter : text) if (const auto found = drawn.constFind(letter.unicode()); found != drawn.cend()) letter = QLatin1Char(*found);
    return text;
}

// Rows of a comma, semicolon or tab separated file, with quotes and line breaks inside quotes (RFC 4180).
QList<QStringList> csvRows(const QString& text)
{
    const auto head = text.left(text.indexOf('\n'));
    const QChar separator = head.contains('\t') ? QChar('\t') : head.count(';') > head.count(',') ? QChar(';') : QChar(',');
    QList<QStringList> rows;
    QStringList row;
    QString cell;
    bool inside = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const auto letter = text[i];
        if (inside) {
            if (letter != '"') cell += letter;
            else if (i + 1 < text.size() && text[i + 1] == '"') { cell += '"'; ++i; }
            else inside = false;
        } else if (letter == '"' && cell.trimmed().isEmpty()) { inside = true; cell.clear(); }
        else if (letter == separator) { row.append(cell); cell.clear(); }
        else if (letter == '\n') { row.append(cell); cell.clear(); rows.append(row); row.clear(); }
        else if (letter != '\r') cell += letter;
    }
    if (!cell.isEmpty() || !row.isEmpty()) { row.append(cell); rows.append(row); }
    return rows;
}
}

QString cleanContactText(const QString& typed, int length)
{
    const auto text = typed.normalized(QString::NormalizationForm_C);
    // U+200D joins the parts of an emoji, and hides between two letters.
    const auto picture = [&text](qsizetype at) {
        if (at < 0 || at >= text.size()) return false;
        if (variation(text[at].unicode())) return true;
        const char32_t sign = text[at].isLowSurrogate() && at > 0 ? QChar::surrogateToUcs4(text[at - 1], text[at])
            : text[at].isHighSurrogate() && at + 1 < text.size() ? QChar::surrogateToUcs4(text[at], text[at + 1]) : text[at].unicode();
        return QChar::category(sign) == QChar::Symbol_Other || QChar::category(sign) == QChar::Symbol_Modifier;
    };
    QString clean;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const auto letter = text[i];
        const auto kind = letter.category();
        if (kind == QChar::Other_Control || kind == QChar::Separator_Line || kind == QChar::Separator_Paragraph || drawnAsNothing(letter.unicode())) clean += ' ';
        else if (kind != QChar::Other_Format || (letter.unicode() == 0x200d && picture(i - 1) && picture(i + 1))) clean += letter;
    }
    clean = clean.simplified();
    if (clean.size() > length) {
        clean.truncate(length);
        if (clean.back().isHighSurrogate()) clean.chop(1);
    }
    return clean;
}

AddressBook& AddressBook::shared(bool testnet)
{
    static const auto make = [](bool test) {
        const auto root = app::horizonStateRoot();
        return std::make_unique<AddressBook>(root.isEmpty() ? QString{} : QDir(root).filePath(test ? "wallet/address-book-testnet.json" : "wallet/address-book.json"), test);
    };
    static const auto main = make(false), test = make(true);
    return testnet ? *test : *main;
}
AddressBook::AddressBook(QString file, bool testnet) : file_(std::move(file)), testnet_(testnet) { load(); }

void AddressBook::load()
{
    problem_.clear();
    contacts_.clear();
    byScript_.clear();
    unread_ = {};
    QFile file(file_);
    const QFileInfo info(file_);
    read_ = info.lastModified();
    readSize_ = info.exists() ? info.size() : -1;
    if (info.exists()) {
        // Held by another program, or a disk that does not answer: the file may be perfectly good. It is left where it is
        // and read again at the next occasion.
        const bool opened = info.size() <= LargestFile && file.open(QIODevice::ReadOnly);
        const auto bytes = opened ? file.readAll() : QByteArray{};
        const bool whole = opened && file.error() == QFileDevice::NoError && bytes.size() == file.size();
        file.close();
        const auto document = whole ? QJsonDocument::fromJson(bytes).object() : QJsonObject{};
        if (!whole) {
            problem_ = info.size() > LargestFile ? QStringLiteral("The file of the address book is far too large to be one, and was left as it is: %1").arg(QDir::toNativeSeparators(file_))
                                                 : QStringLiteral("The address book cannot be read just now: another program may be using it. Horizon tries again by itself.");
            readSize_ = Unread;
        } else if (document.value("schema") != Schema) {
            // Read, and not an address book: it stays as it is, under another name. Nothing is written over contacts that
            // cannot be read.
            const auto aside = file_ + QStringLiteral(".unreadable-") + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");
            const bool kept = QFile::rename(file_, aside);
            problem_ = kept ? QStringLiteral("The address book could not be read. It was kept as %1, and a new one starts empty.").arg(QDir::toNativeSeparators(aside))
                            : QStringLiteral("The address book is damaged, and another program holds its file. Close that program: Horizon tries again by itself.");
            readSize_ = kept ? -1 : Unread;
        }
        for (const auto& value : document.value("contacts").toArray()) {
            const auto row = value.toObject();
            Contact contact{cleanContactText(row.value("name").toString(), NameLength), bareAddress(row.value("address").toString()),
                            cleanContactText(row.value("note").toString(), NoteLength), std::clamp(row.value("color").toInt(), 0, ContactColors - 1),
                            QDateTime::fromString(row.value("added").toString(), Qt::ISODate)};
            const auto script = contact.name.isEmpty() ? QString{} : checkAddress(contact.address, testnet_).script;
            if (script.isEmpty()) { unread_.append(value); continue; }
            const auto [same, twice] = [&] { const auto at = byScript_.constFind(script); return std::pair(at == byScript_.cend() ? 0 : *at, at != byScript_.cend()); }();
            if (!twice) { byScript_.insert(script, int(contacts_.size())); contacts_.append(contact); continue; }
            // One address in two spellings is one contact: the first one, and its note keeps the other name.
            auto& kept = contacts_[same];
            QStringList note{kept.note};
            if (nameKey(contact.name) != nameKey(kept.name)) note.append(QStringLiteral("also named ") + contact.name);
            if (contact.note != kept.note) note.append(contact.note);
            note.removeAll(QString{});
            kept.note = cleanContactText(note.join(QStringLiteral(" \u00b7 ")), NoteLength);
        }
    }
    arrange();
}
void AddressBook::arrange()
{
    std::stable_sort(contacts_.begin(), contacts_.end(), [](const Contact& a, const Contact& b) { return a.name.localeAwareCompare(b.name) < 0; });
    byScript_.clear();
    byName_.clear();
    byLook_.clear();
    bySkeleton_.clear();
    for (int i = 0; i < contacts_.size(); ++i) index(i);
}
void AddressBook::index(int at)
{
    const auto& contact = contacts_[at];
    byScript_.insert(checkAddress(contact.address, testnet_).script, at);
    byName_.insert(nameKey(contact.name), at);
    byLook_.insert(addressLookKey(contact.address, testnet_), at);
    bySkeleton_.insert(nameSkeleton(contact.name), at);
}
QString AddressBook::problem() const
{
    if (!problem_.isEmpty() || unread_.isEmpty()) return problem_;
    return unread_.size() == 1 ? QStringLiteral("One contact of the file can't be read and isn't shown. It stays in the file as it is.")
                               : QStringLiteral("%1 contacts of the file can't be read and aren't shown. They stay in the file as they are.").arg(unread_.size());
}
void AddressBook::refresh()
{
    const QFileInfo info(file_);
    if (info.exists() ? info.lastModified() == read_ && info.size() == readSize_ : readSize_ == -1) return;
    const auto before = contacts_;
    const auto said = problem();
    load();
    if (contacts_ == before && problem() == said) return;
    for (const auto& watcher : QList<Watcher>(watchers_)) if (watcher.owner) watcher.changed();
}
QString AddressBook::write(const QList<Contact>& contacts)
{
    const auto folder = QFileInfo(file_).absolutePath();
    if (file_.isEmpty()) return QStringLiteral("Horizon has no folder to keep the address book in.");
    if (!QDir().mkpath(folder)) return QStringLiteral("The folder of the address book cannot be made, and nothing was changed: %1").arg(QDir::toNativeSeparators(folder));
    QJsonArray rows;
    for (const auto& contact : contacts)
        rows.append(QJsonObject{{"name", contact.name}, {"address", contact.address}, {"note", contact.note}, {"color", contact.color},
                                {"added", contact.added.toUTC().toString(Qt::ISODate)}});
    for (const auto& row : unread_) rows.append(row);
    const auto bytes = QJsonDocument(QJsonObject{{"schema", Schema}, {"contacts", rows}}).toJson();
    // Never a file that the next opening would refuse.
    if (bytes.size() > LargestFile) return QStringLiteral("The address book is full, and nothing was changed.");
    QSaveFile file(file_); // written beside, then put in place in one move: a full disk leaves the former book whole
    // flush() first: QSaveFile::commit() alone calls a full disk a success and puts an empty file in place (seen 23 Dec 2026).
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.flush() || !file.commit())
    {
        // In our words: those of the system come in its own language.
        const auto why = file.errorString();
        file.cancelWriting();
        const QStorageInfo disk(folder);
        if (disk.isValid() && disk.bytesAvailable() < bytes.size() + 4096)
            return QStringLiteral("The disk is full, so the address book was not saved. Your contacts are as they were. Free some space, then try again.");
        if (const QFileInfo now(file_); now.exists() ? !now.isWritable() : !QFileInfo(folder).isWritable())
            return QStringLiteral("Horizon may not write the file of the address book, so nothing was saved. Your contacts are as they were. Check that this file isn't read-only: %1").arg(QDir::toNativeSeparators(file_));
        return QStringLiteral("The address book was not saved, and your contacts are as they were. %1").arg(why);
    }
    const QFileInfo info(file_);
    read_ = info.lastModified();
    readSize_ = info.size();
    return {};
}
QString AddressBook::change(const std::function<QString(QList<Contact>&)>& edit)
{
    // Two windows that save together do it one after the other: the second one reads what the first has written.
    QLockFile turn(file_ + ".lock");
    turn.setStaleLockTime(10000);
    if (!file_.isEmpty() && QDir().mkpath(QFileInfo(file_).absolutePath()) && !turn.tryLock(3000) && turn.error() == QLockFile::LockFailedError)
        return QStringLiteral("Another Horizon window is saving the address book, and nothing was changed. Try again in a moment.");
    refresh(); // never over what another window has just saved
    if (!problem_.isEmpty() && QFileInfo::exists(file_)) return problem_;
    auto next = contacts_;
    if (const auto error = edit(next); !error.isEmpty()) return error;
    if (const auto error = write(next); !error.isEmpty()) return error;
    contacts_ = std::move(next);
    problem_.clear();
    arrange();
    for (const auto& watcher : QList<Watcher>(watchers_)) if (watcher.owner) watcher.changed();
    watchers_.removeIf([](const Watcher& watcher) { return !watcher.owner; });
    return {};
}
void AddressBook::watch(QObject* owner, std::function<void()> changed) { watchers_.append({owner, std::move(changed)}); }

QString AddressBook::key(const QString& text) const
{
    static const QRegularExpression script(QStringLiteral("^00(14[0-9a-f]{40}|20[0-9a-f]{64})$"));
    return script.match(text).hasMatch() ? text : checkAddress(text, testnet_).script;
}
const Contact* AddressBook::find(const QString& text) const
{
    const auto script = text.isEmpty() || contacts_.isEmpty() ? QString{} : key(text);
    const auto found = script.isEmpty() ? byScript_.cend() : byScript_.constFind(script);
    return found == byScript_.cend() ? nullptr : &contacts_[*found];
}
QString AddressBook::nameOf(const QString& text) const
{
    const auto* contact = find(text);
    return contact ? contact->name : QString{};
}
const Contact* AddressBook::findName(const QString& name) const
{
    const auto found = byName_.constFind(nameKey(name));
    return found == byName_.cend() ? nullptr : &contacts_[*found];
}
void AddressBook::alsoCompare(QObject* owner, std::function<QList<Likeness>()> known) { known_.append({owner, std::move(known)}); }
QMultiHash<QString, AddressBook::Likeness> AddressBook::others() const
{
    QMultiHash<QString, Likeness> all;
    for (const auto& known : known_) if (known.owner) for (const auto& one : known.addresses()) {
        auto look = looks_.constFind(one.address);
        if (look == looks_.cend()) look = looks_.insert(one.address, addressLookKey(one.address, testnet_));
        all.insert(*look, one);
    }
    return all;
}
AddressBook::Likeness AddressBook::likeness(const QString& address) const { return likeness(address, others()); }
AddressBook::Likeness AddressBook::likeness(const QString& address, const QMultiHash<QString, Likeness>& others) const
{
    const auto script = checkAddress(address, testnet_).script;
    if (script.isEmpty() || byScript_.contains(script)) return {};
    const auto look = addressLookKey(address, testnet_);
    for (auto [at, end] = byLook_.equal_range(look); at != end; ++at)
        return {QStringLiteral("the one of ") + contacts_[*at].name, contacts_[*at].address};
    Likeness found;
    for (auto [at, end] = others.equal_range(look); at != end; ++at) {
        if (checkAddress(at->address, testnet_).script == script) return {}; // this very address is known
        found = *at;
    }
    return found;
}
QString AddressBook::nameWarning(const QString& name, const QString& replaces) const
{
    const auto clean = cleanContactText(name, NameLength);
    if (clean.isEmpty()) return {};
    const auto* edited = replaces.isEmpty() ? nullptr : find(replaces);
    for (auto [at, end] = bySkeleton_.equal_range(nameSkeleton(clean)); at != end; ++at)
        if (&contacts_[*at] != edited && nameKey(contacts_[*at].name) != nameKey(clean))
            return QStringLiteral("Careful: this name looks like %1, one of your contacts, and it isn't written the same.").arg(contacts_[*at].name);
    // A Latin word with a few letters of an alphabet that has the same drawings.
    bool latin = false, other = false;
    for (const auto letter : clean) {
        const auto script = letter.script();
        latin = latin || script == QChar::Script_Latin;
        other = other || script == QChar::Script_Cyrillic || script == QChar::Script_Greek || script == QChar::Script_Armenian || script == QChar::Script_Cherokee;
    }
    return latin && other ? QStringLiteral("Careful: this name mixes letters of two alphabets. Some are drawn the same, and make one name pass for another.") : QString{};
}
QString AddressBook::fault(const Contact& contact, const QString& replaces) const
{
    const auto check = checkAddress(contact.address, testnet_);
    const auto* edited = replaces.isEmpty() ? nullptr : find(replaces);
    if (check.state == AddressState::Empty) return QStringLiteral("Paste the address of this contact.");
    if (check.state == AddressState::OtherNetwork)
        return testnet_ ? QStringLiteral("This is a mainnet address. This wallet works on the testnet.") : QStringLiteral("This is a testnet address. This wallet works on the mainnet.");
    if (!check.valid()) return QStringLiteral("This address is not right. Look for a missing or wrong letter, or copy it again.");
    if (const auto* same = find(contact.address); same && same != edited)
        return QStringLiteral("You already have this address: it belongs to %1.").arg(same->name);
    if (cleanContactText(contact.name, NameLength).isEmpty()) return QStringLiteral("Give this contact a name.");
    for (const bool network : {true, false})
        if (const auto state = checkAddress(cleanContactText(contact.name, NameLength), network).state; state == AddressState::Valid || state == AddressState::Damaged)
            return QStringLiteral("This name is an address. Give this contact the name of a person or a place.");
    if (const auto* same = findName(contact.name); same && same != edited)
        return QStringLiteral("You already have a contact named %1. Add a word to tell them apart.").arg(same->name);
    return {};
}
QString AddressBook::save(Contact contact, const QString& former)
{
    const auto replaces = former; // a copy: the text may belong to a contact that a fresh reading replaces
    return change([&](QList<Contact>& all) -> QString {
        contact.name = cleanContactText(contact.name, NameLength);
        contact.note = cleanContactText(contact.note, NoteLength);
        contact.address = bareAddress(contact.address);
        contact.color = std::clamp(contact.color, 0, ContactColors - 1);
        if (const auto error = fault(contact, replaces); !error.isEmpty()) return error;
        const auto* edited = replaces.isEmpty() ? nullptr : find(replaces);
        if (!replaces.isEmpty() && !edited) return QStringLiteral("This contact was deleted meanwhile. Add it again if you need it.");
        if (!contact.added.isValid()) contact.added = edited ? edited->added : QDateTime::currentDateTimeUtc();
        if (!edited && all.size() >= MostContacts) return QStringLiteral("The address book is full: it keeps %1 contacts.").arg(MostContacts);
        if (edited) all[edited - contacts_.constData()] = contact;
        else all.append(contact);
        return {};
    });
}
QString AddressBook::remove(const QString& chosen, Contact* removed)
{
    const auto address = chosen; // a copy, for the same reason
    return change([&](QList<Contact>& all) -> QString {
        const auto* contact = find(address);
        if (!contact) return QStringLiteral("This contact is no longer in the address book.");
        if (removed) *removed = *contact;
        all.removeAt(contact - contacts_.constData());
        return {};
    });
}
QString AddressBook::remove(const QList<Contact>& contacts)
{
    return change([&](QList<Contact>& all) -> QString {
        QSet<std::pair<QString, QString>> gone;
        for (const auto& contact : contacts) gone.insert({contact.address, contact.name});
        all.removeIf([&](const Contact& contact) { return gone.contains({contact.address, contact.name}); });
        return {};
    });
}

QByteArray AddressBook::exported() const
{
    QString text = QStringLiteral("name,address,note,color,added\r\n");
    for (const auto& contact : contacts_)
        text += QStringList{csvQuoted(contact.name), csvQuoted(contact.address), csvQuoted(contact.note), QString::number(contact.color),
                            contact.added.toUTC().toString(Qt::ISODate)}.join(',') + "\r\n";
    return CsvMark + text.toUtf8();
}
AddressBook::Import AddressBook::readImport(const QByteArray& csv) const
{
    Import result;
    if (csv.size() > LargestFile) {
        result.error = QStringLiteral("This file is too large to be a list of contacts: the address book keeps %1 at most.").arg(MostContacts);
        return result;
    }
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString text = QString(decoder(csv.startsWith(CsvMark) ? csv.sliced(3) : csv));
    if (text.trimmed().isEmpty() || decoder.hasError()) { result.error = QStringLiteral("This file holds no list of contacts."); return result; }
    const auto rows = csvRows(text);
    if (rows.isEmpty()) { result.error = QStringLiteral("This file holds no list of contacts."); return result; }
    if (rows.size() > MostContacts + 1) {
        result.error = QStringLiteral("This file has %1 lines, and the address book keeps %2 contacts at most. Import a shorter list.").arg(rows.size()).arg(MostContacts);
        return result;
    }
    // The columns by their titles; without titles, the address is the cell that is one. Electrum and Bitcoin Core call the
    // name "label".
    int name = -1, address = -1, note = -1, color = -1, added = -1, first = 0;
    for (int i = 0; i < rows.first().size(); ++i) {
        const auto title = rows.first()[i].trimmed().toLower();
        if (title == "name" || title == "label") name = i;
        else if (title == "address") address = i;
        else if (title == "note" || title == "notes") note = i;
        else if (title == "color") color = i;
        else if (title == "added") added = i;
    }
    if (address >= 0) first = 1;
    else {
        name = note = color = added = -1;
        // A list of contacts shows an address in its first lines; another file is not searched to its end.
        for (qsizetype line = 0; line < std::min<qsizetype>(rows.size(), 100) && address < 0; ++line)
            for (int i = 0; i < rows[line].size() && address < 0; ++i) if (checkAddress(rows[line][i], testnet_).valid()) address = i;
        if (address < 0) { result.error = QStringLiteral("No address of this network was found in this file. It needs one line for each contact: name, address."); return result; }
        name = address == 0 ? 1 : 0;
    }
    // Checked against the book and against the lines already taken from this file.
    AddressBook draft({}, testnet_);
    draft.contacts_ = contacts_;
    draft.arrange();
    const auto known = others();
    const auto unmarked = [](QString cell) { return cell.size() > 1 && cell[0] == '\'' && QStringLiteral("=+-@").contains(cell[1]) ? cell.sliced(1) : cell; };
    for (int i = first; i < rows.size(); ++i) {
        const auto& row = rows[i];
        const auto cell = [&row, &unmarked](int column) { return column >= 0 && column < row.size() ? unmarked(row[column].trimmed()) : QString{}; };
        if (std::all_of(row.begin(), row.end(), [](const QString& value) { return value.trimmed().isEmpty(); })) continue;
        Contact contact{cleanContactText(cell(name), NameLength), bareAddress(cell(address)), cleanContactText(cell(note), NoteLength),
                        color >= 0 ? std::clamp(cell(color).toInt(), 0, ContactColors - 1) : int(draft.contacts_.size() % ContactColors),
                        QDateTime::fromString(cell(added), Qt::ISODate)};
        if (!contact.added.isValid()) contact.added = QDateTime::currentDateTimeUtc();
        if (const auto* same = draft.find(contact.address); same && same->name == contact.name) { ++result.known; continue; }
        if (const auto error = draft.fault(contact); !error.isEmpty()) {
            result.refused.append(QStringLiteral("Line %1 (%2): %3").arg(i + 1).arg(contact.name.isEmpty() ? contact.address.left(16) : contact.name, error));
            continue;
        }
        if (draft.contacts_.size() >= MostContacts) {
            result.refused.append(QStringLiteral("Line %1 and the next ones: the address book keeps %2 contacts at most.").arg(i + 1).arg(MostContacts));
            break;
        }
        if (const auto twin = draft.likeness(contact.address, known))
            result.careful.append(QStringLiteral("%1: its address starts and ends like %2, but it is another one.").arg(contact.name, twin.of));
        if (const auto warning = draft.nameWarning(contact.name); !warning.isEmpty()) result.careful.append(contact.name + QStringLiteral(": ") + QString(warning).remove(QStringLiteral("Careful: ")));
        draft.contacts_.append(contact);
        draft.index(int(draft.contacts_.size()) - 1);
        result.fresh.append(contact);
    }
    return result;
}
QString AddressBook::add(const QList<Contact>& contacts)
{
    return change([&](QList<Contact>& all) -> QString {
        for (const auto& contact : contacts) if (!find(contact.address) && !findName(contact.name)) all.append(contact);
        return all.size() > MostContacts ? QStringLiteral("The address book keeps %1 contacts at most, and nothing was changed.").arg(MostContacts) : QString{};
    });
}
}
