#include "wallet/address_book.h"
#include "app/horizon_home.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringDecoder>
#include <algorithm>
#include <memory>

namespace pgn::wallet {
namespace {
const QString Schema = QStringLiteral("PGN_ADDRESS_BOOK_V1");
constexpr qint64 LargestFile = 32 * 1024 * 1024;

QString quoted(QString cell)
{
    // A spreadsheet runs a cell that starts with one of these signs: the apostrophe keeps it a text.
    if (!cell.isEmpty() && QStringLiteral("=+-@").contains(cell.front())) cell.prepend('\'');
    return '"' + cell.replace('"', "\"\"") + '"';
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

QString cleanContactText(const QString& text, int length)
{
    QString clean;
    for (const auto letter : text) {
        const auto kind = letter.category();
        if (kind == QChar::Other_Control || kind == QChar::Separator_Line || kind == QChar::Separator_Paragraph) clean += ' ';
        else if (kind != QChar::Other_Format || letter.unicode() == 0x200d) clean += letter; // U+200D joins the parts of an emoji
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
    QFile file(file_);
    const QFileInfo info(file_);
    read_ = info.lastModified();
    readSize_ = info.exists() ? info.size() : -1;
    if (info.exists()) {
        const auto document = info.size() <= LargestFile && file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
        file.close();
        if (document.value("schema") != Schema) {
            // The file stays as it is, under another name: nothing is written over contacts that cannot be read.
            const auto aside = file_ + QStringLiteral(".unreadable-") + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");
            problem_ = file.exists() && QFile::rename(file_, aside)
                ? QStringLiteral("The address book could not be read. It was kept as %1, and a new one starts empty.").arg(QDir::toNativeSeparators(aside))
                : QStringLiteral("The address book cannot be read just now. Close the program that uses it, then open this page again.");
            readSize_ = QFileInfo::exists(file_) ? QFileInfo(file_).size() : -1;
        }
        for (const auto& value : document.value("contacts").toArray()) {
            const auto row = value.toObject();
            Contact contact{cleanContactText(row.value("name").toString(), NameLength), row.value("address").toString(),
                            cleanContactText(row.value("note").toString(), NoteLength), std::clamp(row.value("color").toInt(), 0, ContactColors - 1),
                            QDateTime::fromString(row.value("added").toString(), Qt::ISODate)};
            if (!contact.name.isEmpty() && checkAddress(contact.address, testnet_).valid()) contacts_.append(contact);
        }
    }
    arrange();
}
void AddressBook::arrange()
{
    std::stable_sort(contacts_.begin(), contacts_.end(), [](const Contact& a, const Contact& b) { return a.name.localeAwareCompare(b.name) < 0; });
    byScript_.clear();
    for (int i = 0; i < contacts_.size(); ++i) byScript_.insert(checkAddress(contacts_[i].address, testnet_).script, i);
}
void AddressBook::refresh()
{
    const QFileInfo info(file_);
    if (info.exists() ? info.lastModified() == read_ && info.size() == readSize_ : readSize_ < 0) return;
    load();
    for (const auto& watcher : QList<Watcher>(watchers_)) if (watcher.owner) watcher.changed();
}
QString AddressBook::write(const QList<Contact>& contacts)
{
    if (file_.isEmpty() || !QDir().mkpath(QFileInfo(file_).absolutePath())) return QStringLiteral("Horizon has no folder to keep the address book in.");
    QJsonArray rows;
    for (const auto& contact : contacts)
        rows.append(QJsonObject{{"name", contact.name}, {"address", contact.address}, {"note", contact.note}, {"color", contact.color},
                                {"added", contact.added.toUTC().toString(Qt::ISODate)}});
    const auto bytes = QJsonDocument(QJsonObject{{"schema", Schema}, {"contacts", rows}}).toJson();
    QSaveFile file(file_); // written beside, then put in place in one move: a full disk leaves the former book whole
    // flush() first: QSaveFile::commit() alone calls a full disk a success and puts an empty file in place (seen 23 Dec 2026).
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.flush() || !file.commit())
        return QStringLiteral("The address book could not be saved, and nothing was changed. %1").arg(file.errorString());
    const QFileInfo info(file_);
    read_ = info.lastModified();
    readSize_ = info.size();
    return {};
}
QString AddressBook::change(const std::function<QString(QList<Contact>&)>& edit)
{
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
    const auto wanted = cleanContactText(name, NameLength);
    for (const auto& contact : contacts_) if (contact.name.compare(wanted, Qt::CaseInsensitive) == 0) return &contact;
    return nullptr;
}
const Contact* AddressBook::lookAlike(const QString& address) const
{
    if (find(address)) return nullptr;
    for (const auto& contact : contacts_) if (addressesLookAlike(address, contact.address, testnet_)) return &contact;
    return nullptr;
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
    if (const auto* same = findName(contact.name); same && same != edited)
        return QStringLiteral("You already have a contact named %1. Add a word to tell them apart.").arg(same->name);
    return {};
}
QString AddressBook::save(Contact contact, const QString& replaces)
{
    return change([&](QList<Contact>& all) -> QString {
        contact.name = cleanContactText(contact.name, NameLength);
        contact.note = cleanContactText(contact.note, NoteLength);
        contact.address = contact.address.trimmed();
        contact.color = std::clamp(contact.color, 0, ContactColors - 1);
        if (const auto error = fault(contact, replaces); !error.isEmpty()) return error;
        const auto* edited = replaces.isEmpty() ? nullptr : find(replaces);
        if (!replaces.isEmpty() && !edited) return QStringLiteral("This contact was deleted meanwhile. Add it again if you need it.");
        if (!contact.added.isValid()) contact.added = edited ? edited->added : QDateTime::currentDateTimeUtc();
        if (edited) all[edited - contacts_.constData()] = contact;
        else all.append(contact);
        return {};
    });
}
QString AddressBook::remove(const QString& address, Contact* removed)
{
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
        for (const auto& gone : contacts)
            all.removeIf([&](const Contact& contact) { return contact.address == gone.address && contact.name == gone.name; });
        return {};
    });
}

QByteArray AddressBook::exported() const
{
    QString text = QStringLiteral("name,address,note,color,added\r\n");
    for (const auto& contact : contacts_)
        text += QStringList{quoted(contact.name), quoted(contact.address), quoted(contact.note), QString::number(contact.color),
                            contact.added.toUTC().toString(Qt::ISODate)}.join(',') + "\r\n";
    return QByteArray("\xef\xbb\xbf") + text.toUtf8(); // the mark that makes Excel read the accents
}
AddressBook::Import AddressBook::readImport(const QByteArray& csv) const
{
    Import result;
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString text = csv.size() > LargestFile ? QString{} : QString(decoder(csv.startsWith("\xef\xbb\xbf") ? csv.sliced(3) : csv));
    if (text.trimmed().isEmpty() || decoder.hasError()) { result.error = QStringLiteral("This file holds no list of contacts."); return result; }
    const auto rows = csvRows(text);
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
        for (const auto& row : rows)
            for (int i = 0; i < row.size() && address < 0; ++i) if (checkAddress(row[i], testnet_).valid()) address = i;
        if (address < 0) { result.error = QStringLiteral("No address of this network was found in this file. It needs one line for each contact: name, address."); return result; }
        name = address == 0 ? 1 : 0;
    }
    // Checked against the book and against the lines already taken from this file.
    AddressBook draft({}, testnet_);
    draft.contacts_ = contacts_;
    draft.arrange();
    const auto unmarked = [](QString cell) { return cell.size() > 1 && cell[0] == '\'' && QStringLiteral("=+-@").contains(cell[1]) ? cell.sliced(1) : cell; };
    for (int i = first; i < rows.size(); ++i) {
        const auto& row = rows[i];
        const auto cell = [&row, &unmarked](int column) { return column >= 0 && column < row.size() ? unmarked(row[column].trimmed()) : QString{}; };
        if (std::all_of(row.begin(), row.end(), [](const QString& value) { return value.trimmed().isEmpty(); })) continue;
        Contact contact{cleanContactText(cell(name), NameLength), cell(address), cleanContactText(cell(note), NoteLength),
                        color >= 0 ? std::clamp(cell(color).toInt(), 0, ContactColors - 1) : int(draft.contacts_.size() % ContactColors),
                        QDateTime::fromString(cell(added), Qt::ISODate)};
        if (!contact.added.isValid()) contact.added = QDateTime::currentDateTimeUtc();
        if (const auto* known = draft.find(contact.address); known && known->name == contact.name) { ++result.known; continue; }
        if (const auto error = draft.fault(contact); !error.isEmpty()) {
            result.refused.append(QStringLiteral("Line %1 (%2): %3").arg(i + 1).arg(contact.name.isEmpty() ? contact.address.left(16) : contact.name, error));
            continue;
        }
        draft.contacts_.append(contact);
        draft.byScript_.insert(checkAddress(contact.address, testnet_).script, int(draft.contacts_.size()) - 1);
        result.fresh.append(contact);
    }
    return result;
}
QString AddressBook::add(const QList<Contact>& contacts)
{
    return change([&](QList<Contact>& all) -> QString {
        for (const auto& contact : contacts) if (!find(contact.address) && !findName(contact.name)) all.append(contact);
        return {};
    });
}
}
