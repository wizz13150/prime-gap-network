#pragma once
#include "ui/wallet_widgets.h"
#include "wallet/address_book.h"
#include "wallet/payment_journal.h"
#include <QDialog>
#include <QLineEdit>
#include <QTableWidget>
#include <QWidget>
#include <functional>
class QButtonGroup;

// The address book on screen: the round badge of a contact, the window that adds or edits one, and the Contacts page.
// The Explorer and the other pages need two calls only: contactBadge and openContactDialog.
namespace pgn::ui {
// The initials of a contact in its colour, the same everywhere the contact appears.
QPixmap contactBadge(const QString& name, int color, int size);
QColor contactColor(int color);

// Adds this address to the book, or edits the contact it already belongs to. `saved` receives the contact once it is
// written; nothing is called when the window is closed without saving.
void openContactDialog(QWidget* parent, bool testnet, const QString& address = {}, const QString& suggestedName = {},
                       std::function<void(const wallet::Contact&)> saved = {});

class ContactDialog final : public QDialog {
public:
    // `edited`: the address of the contact to edit; empty to add one.
    ContactDialog(wallet::AddressBook& book, const QString& edited, const wallet::Contact& draft, QWidget* parent);
    std::function<void(const wallet::Contact&)> onSaved;
    void reject() override;

private:
    wallet::Contact typed() const;
    void check();
    void store();
    wallet::AddressBook& book_;
    const QString edited_;
    wallet::Contact first_;
    QLineEdit *name_{}, *address_{}, *note_{};
    QButtonGroup* colors_{};
    QLabel *badge_{}, *nameState_{}, *addressState_{}, *warning_{}, *error_{};
    QPushButton *save_{}, *paste_{}, *cancel_{};
    QString copied_; // what the clipboard holds: read when it changes, not at every key
    bool leaving_{}, touchedName_{}, touchedAddress_{};
};

class WalletContactsPage final : public QWidget {
public:
    WalletContactsPage(wallet::AddressBook& book, QWidget* parent = nullptr);
    std::function<void(const QString& address)> onPay, onSee; // see: the payments of this address in the History
    std::function<wallet::PaidSummary(const QString& address)> paid;
    // Addresses paid lately that have no name yet, the latest first.
    std::function<QStringList()> unnamed;
    // The file dialogs, replaced in the tests; an empty answer means the user closed them.
    std::function<QString(bool save)> chooseFile;
    void setUnit(const QString& unit) { unit_ = unit; }
    // The user's own card, first of all: the address to give to others.
    void presentMe(const QString& wallet, const QString& address);
    std::function<void()> onReceive;
    void present();
    void select(const QString& address);
    void create();

protected:
    void showEvent(QShowEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    const wallet::Contact* chosen() const;
    void filter();
    void presentChosen();
    void presentSuggestions();
    void edit();
    void remove();
    void importFile();
    void exportFile();
    void menu(const QPoint& at);

    wallet::AddressBook& book_;
    QString unit_;
    QLineEdit* search_{};
    QPushButton *add_{}, *import_{}, *export_{};
    QTableWidget* table_{};
    QLabel *count_{}, *nothing_{}, *problem_{};
    QWidget *empty_{}, *list_{};
    QFrame *card_{}, *suggestions_{};
    QVBoxLayout* suggestionRows_{};
    QLabel *badge_{}, *name_{}, *address_{}, *note_{}, *facts_{};
    QPushButton *pay_{}, *copy_{}, *edit_{}, *delete_{};
    QFrame* me_{};
    QLabel *myWallet_{}, *myAddress_{};
    QPushButton *copyMine_{};
    QString mine_;
    WalletNotice* notice_{};
    WalletOutline* arrived_{}; // goes once round the row of a contact that has just been saved
    void welcome(const wallet::Contact& contact);
};
}
