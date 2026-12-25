#pragma once
#include "ui/wallet_widgets.h"
#include "wallet/address_book.h"
#include "wallet/payment_plan.h"
#include "wallet/wallet_refusals.h"
#include <QDialog>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTabWidget>

// Proves that an address is yours without paying anything, or checks the proof of someone else.
namespace pgn::ui {
// Horizon signs its own statements (chat, names, audits) with the same addresses, and each of them starts with this mark.
// A text that starts with it could be one of them, given by a swindler to be signed by hand: it never is.
inline bool reservedMessage(const QString& text) { return wallet::reservedStatement(text); }
class WalletMessageDialog final : public QDialog {
public:
    WalletMessageDialog(wallet::WalletRequest request, const QString& address, bool testnet, QWidget* parent) : QDialog(parent), request_(std::move(request)), testnet_(testnet)
    {
        setObjectName("pgn-wallet-message");
        setWindowTitle("Sign or check a message");
        setStyleSheet("QDialog{background:#04161b;}" + WalletPanelStyle());
        setModal(true);
        setMinimumWidth(620);
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(18, 14, 18, 14);
        auto* pages = new QTabWidget;
        box->addWidget(pages);
        for (int i = 0; i < 2; ++i) {
            const bool sign = i == 0;
            auto& page = pages_[size_t(i)];
            auto* sheet = new QWidget;
            auto* column = new QVBoxLayout(sheet);
            column->setContentsMargins(4, 12, 4, 4);
            column->setSpacing(8);
            column->addWidget(walletLabel(sign ? "Whoever reads the signature knows that this address is yours. It costs nothing and moves no coin. Never sign a text you don't understand."
                                               : "Paste the three parts you were given, exactly as they are.", "quiet"));
            const auto line = [&](const char* name, const QString& hint, const QString& object) {
                column->addWidget(walletLabel(name));
                auto* edit = new QLineEdit;
                edit->setPlaceholderText(hint);
                edit->setAccessibleName(name);
                edit->setObjectName(object);
                column->addWidget(edit);
                return edit;
            };
            const QString prefix = sign ? "pgn-wallet-sign-" : "pgn-wallet-check-";
            page.address = line("Address", {}, prefix + "address");
            if (sign) { page.address->setText(address); page.address->setReadOnly(true); }
            column->addWidget(walletLabel("Message"));
            page.text = new QPlainTextEdit;
            page.text->setObjectName(prefix + "text");
            page.text->setAccessibleName("Message");
            page.text->setTabChangesFocus(true);
            page.text->setStyleSheet("QPlainTextEdit{font:13px 'Segoe UI';padding:6px;}"); // without it, a tiny fixed font
            page.text->setFixedHeight(90);
            column->addWidget(page.text);
            page.signature = line("Signature", sign ? "Appears here once signed" : "", prefix + "signature");
            page.signature->setReadOnly(sign);
            page.outline = new WalletOutline(page.signature);
            page.answer = walletLabel({});
            page.answer->setObjectName(prefix + "answer");
            page.answer->setTextFormat(Qt::PlainText);
            page.answer->setMinimumHeight(20);
            column->addWidget(page.answer);
            auto* row = new QHBoxLayout;
            page.go = new QPushButton(sign ? "Sign" : "Check");
            page.go->setObjectName(prefix + "go");
            page.go->setProperty("pgn_primary", true);
            page.go->setAutoDefault(false);
            row->addWidget(page.go);
            if (sign) {
                copy_ = new QPushButton("Copy the three parts");
                copy_->setObjectName("pgn-wallet-sign-copy");
                copy_->setAutoDefault(false);
                copy_->hide();
                bindWalletCopy(copy_, [this] { const auto& p = pages_[0]; return "Address: " + p.address->text() + "\nMessage: " + signed_ + "\nSignature: " + p.signature->text(); });
                row->addWidget(copy_);
            }
            row->addStretch();
            column->addLayout(row);
            pages->addTab(sheet, sign ? "Sign" : "Check");
            const auto changed = [this, i] { auto& p = pages_[size_t(i)]; p.answer->clear(); if (i == 0) { p.signature->clear(); copy_->hide(); } };
            connect(page.text, &QPlainTextEdit::textChanged, this, changed);
            if (!sign) for (auto* edit : {page.address, page.signature}) connect(edit, &QLineEdit::textChanged, this, changed);
            connect(page.go, &QPushButton::clicked, this, [this, sign] { sign ? this->sign() : check(); });
        }
        if (address.isEmpty()) pages->setCurrentIndex(1);
        pages_[address.isEmpty() ? 1 : 0].text->setFocus();
    }

private:
    struct Page { QLineEdit *address{}, *signature{}; QPlainTextEdit* text{}; QLabel* answer{}; QPushButton* go{}; WalletOutline* outline{}; };
    static void say(Page& page, const QString& text, const char* role) { setWalletRole(page.answer, role); page.answer->setText(text); }
    void sign()
    {
        auto& page = pages_[0];
        const auto text = page.text->toPlainText();
        if (page.address->text().isEmpty()) return say(page, "Create a receiving address first.", "attention");
        if (text.trimmed().isEmpty()) return say(page, "Write the message first.", "attention");
        if (reservedMessage(text)) return say(page, "Horizon keeps this text for its own messages, in the chat and on the network. It is never signed by hand.", "attention");
        page.go->setEnabled(false);
        const QPointer<WalletMessageDialog> weak(this);
        request_("signmessage", {page.address->text(), text}, [weak, text](QJsonValue value, QString error) {
            if (!weak) return;
            auto& page = weak->pages_[0];
            page.go->setEnabled(true);
            if (page.text->toPlainText() != text) return; // changed meanwhile: this signature is of another text
            if (!error.isEmpty() || value.toString().isEmpty())
                return say(page, wallet::coreErrorCode(error) == -13 ? QString("This wallet is locked. Close this window, choose Unlock, then sign.") : "Not signed. " + late(error), "attention");
            weak->signed_ = text;
            page.signature->setText(value.toString());
            page.signature->setCursorPosition(0);
            weak->copy_->show();
            say(page, "Signed. Send the three parts together.", "good");
            page.outline->close();
        });
    }
    void check()
    {
        auto& page = pages_[1];
        const auto address = page.address->text().trimmed(), signature = page.signature->text().trimmed(), text = page.text->toPlainText();
        if (!wallet::checkAddress(address, testnet_).valid()) return say(page, "This is not a complete address.", "attention");
        if (signature.isEmpty() || text.isEmpty()) return say(page, "The message and the signature are both needed.", "attention");
        page.go->setEnabled(false);
        const QPointer<WalletMessageDialog> weak(this);
        request_("verifymessage", {address, signature, text}, [weak, address, signature, text](QJsonValue value, QString error) {
            if (!weak) return;
            auto& page = weak->pages_[1];
            page.go->setEnabled(true);
            if (page.address->text().trimmed() != address || page.signature->text().trimmed() != signature || page.text->toPlainText() != text) return;
            const auto name = wallet::AddressBook::shared(weak->testnet_).nameOf(address);
            // Only the answer of the wallet draws: the contour closes on a good signature, and stops on a false one.
            if (error.isEmpty() && value.isBool()) { if (value.toBool()) page.outline->close(); else page.outline->stop(); }
            if (value.isBool() && value.toBool()) return say(page, "\u2713 Signed by the owner of this address" + (name.isEmpty() ? QString(".") : ": " + name + "."), "good");
            say(page, error.isEmpty() || wallet::coreErrorCode(error) == -3 || wallet::coreErrorCode(error) == -5 ? "This signature is NOT of this address and this message. One changed letter or space is enough." : "Not checked. " + late(error), "attention");
        });
    }
    // Asked again, both questions are harmless: a late answer only asks for another try.
    static QString late(const QString& error) { return error.contains("Core RPC read failed") ? QString("The node is busy and answers late. Try again in a moment.") : error; }
    wallet::WalletRequest request_;
    const bool testnet_;
    std::array<Page, 2> pages_;
    QPushButton* copy_{};
    QString signed_;
};
}
