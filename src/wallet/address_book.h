#pragma once
#include "wallet/address_check.h"
#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <functional>
#include <optional>

// The address book of Horizon: the people and places the user pays, by name. One book for each network, shared by the
// Mining wallet and the PGN Core wallet, kept in a file of this computer and never sent anywhere.
//
// For the other pages (the Explorer, the chat):
//     auto& book = pgn::wallet::AddressBook::shared(testnet);
//     book.nameOf(addressOrScript)      the name, or an empty text when nobody is known by it
//     book.watch(this, [this]{ ... })   called after every change, as long as `this` lives
//     pgn::ui::openContactDialog(this, testnet, address, suggestedName)   (ui/wallet_contacts.h)
//                                       adds the address, or edits the contact it already belongs to
// A name is a help to read, never a proof: wherever coins are about to leave, show the whole address beside it.
namespace pgn::wallet {
struct Contact {
    QString name, address, note;
    int color{}; // one of ContactColors, chosen by the user or given by turn
    QDateTime added;
    bool operator==(const Contact&) const = default;
};

class AddressBook final {
public:
    static constexpr int NameLength = 60, NoteLength = 300, ContactColors = 8;
    // The page draws a thousand contacts in 0.1 to 0.2 s (measured 23 Dec 2026): ten thousand is the last size it still
    // draws in about two seconds, and far more people than anybody pays by hand.
    static constexpr int MostContacts = 10000;
    // A full book at its longest: every letter of a name, a note and an address escaped in six signs. No file of contacts,
    // kept or imported, is larger.
    static constexpr qint64 LargestFile = qint64(MostContacts) * (NameLength + NoteLength + 128 + 32) * 6;

    static AddressBook& shared(bool testnet);
    AddressBook(QString file, bool testnet);
    AddressBook(const AddressBook&) = delete;

    bool testnet() const { return testnet_; }
    QString file() const { return file_; }
    // What stopped the book from being read, for the page to say; empty when all is well.
    QString problem() const;
    const QList<Contact>& contacts() const { return contacts_; } // in the order of their names

    // By address in any spelling, or by script in hexadecimal ("0014…"), as the chain and the Explorer name a miner.
    const Contact* find(const QString& addressOrScript) const;
    QString nameOf(const QString& addressOrScript) const;
    const Contact* findName(const QString& name) const;
    // Another address this one could be mistaken for: of a contact, or one the wallets already know (paid, or their own).
    struct Likeness {
        QString of; // "the one of Robert", "one you have paid", "your own"
        QString address;
        explicit operator bool() const { return !of.isEmpty(); }
    };
    Likeness likeness(const QString& address) const;
    // Each wallet on screen tells the addresses it has paid and its own, as long as `owner` lives.
    void alsoCompare(QObject* owner, std::function<QList<Likeness>()> known);
    // A name that is allowed and could still be taken for another one, or an empty text.
    QString nameWarning(const QString& name, const QString& replaces = {}) const;

    // Why this contact cannot be saved, or an empty text. `replaces`: the address of the contact being edited.
    QString fault(const Contact& contact, const QString& replaces = {}) const;
    // The three changes answer with an error to show, or an empty text once the file is written.
    QString save(Contact contact, const QString& replaces = {});
    QString remove(const QString& address, Contact* removed = nullptr);
    QString remove(const QList<Contact>& contacts);

    // A comma-separated file that any spreadsheet opens: name, address, note, color, added.
    QByteArray exported() const;
    struct Import {
        QList<Contact> fresh;
        int known{};         // already in the book under the same name
        QStringList careful; // one readable line for each new contact that could be taken for another
        QStringList refused; // one readable line for each row left out, with its reason
        QString error;
    };
    Import readImport(const QByteArray& csv) const;
    QString add(const QList<Contact>& contacts);

    void watch(QObject* owner, std::function<void()> changed);
    // Another Horizon window may have written the file.
    void refresh();

private:
    void load();
    void arrange();
    QString write(const QList<Contact>& contacts);
    QString change(const std::function<QString(QList<Contact>&)>& edit);
    void index(int at);
    QString key(const QString& addressOrScript) const;
    QMultiHash<QString, Likeness> others() const;
    Likeness likeness(const QString& address, const QMultiHash<QString, Likeness>& others) const;

    const QString file_;
    const bool testnet_;
    QString problem_;
    QList<Contact> contacts_;
    QHash<QString, int> byScript_, byName_;
    QMultiHash<QString, int> byLook_, bySkeleton_;
    QJsonArray unread_; // lines this version cannot read: written back as they are
    QDateTime read_;
    qint64 readSize_{-1}; // -1: no file; Unread: there is one, and it could not be read yet
    static constexpr qint64 Unread = -2;
    mutable QHash<QString, QString> looks_; // of the addresses the wallets know: compared again at each key
    struct Watcher { QPointer<QObject> owner; std::function<void()> changed; };
    QList<Watcher> watchers_;
    struct Known { QPointer<QObject> owner; std::function<QList<Likeness>()> addresses; };
    QList<Known> known_;
};
// A name made of what the eye can read: no line break, no invisible or direction-changing sign.
QString cleanContactText(const QString& text, int length);
}
