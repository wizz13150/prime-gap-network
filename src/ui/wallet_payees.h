#pragma once
#include "ui/wallet_contacts.h"
#include <QCompleter>
#include <QWidget>
class QGridLayout;
class QStandardItemModel;

// Who the user pays, offered wherever an address is asked: while typing in Send, and under its form.
namespace pgn::ui {
// Typing "Rob" proposes Robert with its address; choosing it writes the address in the field, never the name, so the
// field always holds what will be paid.
class PayeeCompleter final : public QCompleter {
public:
    PayeeCompleter(wallet::AddressBook& book, QObject* parent);
    // The address the typed text stands for: an address, the exact name of a contact, or the only contact it can be.
    QString resolved(const QString& typed) const;
    QString pathFromIndex(const QModelIndex& index) const override;
    QStringList splitPath(const QString& path) const override;
private:
    void fill();
    wallet::AddressBook& book_;
    QStandardItemModel* model_{};
};

// Under the Send form: the contacts, those paid lately first, and the latest payments with "Pay again".
class PayeePanel final : public QWidget {
public:
    PayeePanel(wallet::AddressBook& book, wallet::PaymentJournal& journal, const QString& unit, QWidget* parent = nullptr);
    std::function<void(const QString& address)> onChoose;
    std::function<void(const wallet::JournalPayment&)> onAgain;
    std::function<void()> onContacts; // opens the Contacts page
    void present(const QString& wallet);
protected:
    void resizeEvent(QResizeEvent*) override;
private:
    void presentContacts();
    void presentPayments();
    wallet::AddressBook& book_;
    wallet::PaymentJournal& journal_;
    const QString unit_;
    QString wallet_;
    QFrame *contacts_{}, *payments_{};
    QGridLayout *tiles_{}, *latest_{};
    QLabel *noContact_{}, *noPayment_{};
    QPushButton* all_{};
    int columns_{}, rows_{}, lines_{};
};
}
