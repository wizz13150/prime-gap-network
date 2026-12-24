#include "ui/wallet_payees.h"
#include <QAbstractItemView>
#include <QResizeEvent>
#include <QStandardItemModel>
#include <algorithm>

namespace pgn::ui {
using wallet::Contact;
namespace {
enum PayeeRole { AddressRole = Qt::UserRole, SearchRole };
constexpr int TileHeight = 54, TileWidth = 212, PaymentHeight = 40, TallPaymentHeight = 60;
void clear(QGridLayout* grid)
{
    while (auto* item = grid->takeAt(0)) { if (item->widget()) { item->widget()->hide(); item->widget()->deleteLater(); } delete item; }
}
}

PayeeCompleter::PayeeCompleter(wallet::AddressBook& book, QObject* parent) : QCompleter(parent), book_(book), model_(new QStandardItemModel(this))
{
    setModel(model_);
    setCompletionRole(SearchRole);
    setCaseSensitivity(Qt::CaseInsensitive);
    setFilterMode(Qt::MatchContains);
    setMaxVisibleItems(7);
    popup()->setObjectName("pgn-payee-suggestions");
    popup()->setIconSize(QSize(24, 24));
    popup()->setStyleSheet("QAbstractItemView{background:#061b22;color:#e8fffb;font:13px 'Segoe UI';border:1px solid #2a737e;outline:0;padding:4px;}"
                           "QAbstractItemView::item{min-height:32px;padding:0 8px;}QAbstractItemView::item:selected,QAbstractItemView::item:hover{background:#0d4948;color:#ffffff;}");
    book_.watch(this, [this] { fill(); });
    fill();
}
void PayeeCompleter::fill()
{
    model_->clear();
    for (const auto& contact : book_.contacts()) {
        auto* item = new QStandardItem(QIcon(contactBadge(contact.name, contact.color, 24)), contact.name + QStringLiteral("    ") + contact.address);
        item->setData(contact.address, AddressRole);
        item->setData(contact.name + ' ' + contact.address + ' ' + contact.note, SearchRole);
        item->setEditable(false);
        model_->appendRow(item);
    }
}
QString PayeeCompleter::pathFromIndex(const QModelIndex& index) const { return index.data(AddressRole).toString(); }
QStringList PayeeCompleter::splitPath(const QString& path) const
{
    // A whole address needs no suggestion.
    const auto text = path.trimmed();
    return {wallet::checkAddress(text, book_.testnet()).valid() ? QString(QChar(1)) : text};
}
QString PayeeCompleter::resolved(const QString& typed) const
{
    const auto text = typed.trimmed();
    if (text.isEmpty() || wallet::checkAddress(text, book_.testnet()).valid()) return text;
    if (const auto* contact = book_.findName(text)) return contact->address;
    const Contact* only = nullptr;
    for (const auto& contact : book_.contacts())
        if (contact.name.startsWith(text, Qt::CaseInsensitive)) { if (only) return {}; only = &contact; }
    return only ? only->address : QString{};
}

PayeePanel::PayeePanel(wallet::AddressBook& book, wallet::PaymentJournal& journal, const QString& unit, QWidget* parent)
    : QWidget(parent), book_(book), journal_(journal), unit_(unit)
{
    setObjectName("pgn-wallet-payees");
    setProperty("walletPlain", true);
    // The two cards end where their contents end; what is left of the page stays free.
    auto* page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);
    auto* row = new QHBoxLayout;
    row->setSpacing(12);
    page->addLayout(row);
    page->addStretch(1);
    const auto card = [&](QFrame*& frame, const QString& title, QGridLayout*& grid, QLabel*& nothing, int stretch) {
        frame = walletCard();
        auto* box = new QVBoxLayout(frame);
        box->setContentsMargins(18, 12, 18, 12);
        box->setSpacing(8);
        auto* head = new QHBoxLayout;
        head->addWidget(walletLabel(title, "title"), 1);
        box->addLayout(head);
        nothing = walletLabel({});
        box->addWidget(nothing);
        grid = new QGridLayout;
        grid->setSpacing(8);
        box->addLayout(grid);
        box->addStretch();
        row->addWidget(frame, stretch);
        return head;
    };
    auto* head = card(contacts_, "Send to a contact", tiles_, noContact_, 13);
    all_ = new QPushButton("All contacts");
    all_->setObjectName("pgn-wallet-all-contacts");
    all_->setProperty("walletRole", "link");
    all_->setCursor(Qt::PointingHandCursor);
    head->addWidget(all_);
    connect(all_, &QPushButton::clicked, this, [this] { if (onContacts) onContacts(); });
    card(payments_, "Latest payments", latest_, noPayment_, 9);
    noContact_->setText("Save an address with a name and it waits here: one click fills the form.");
    noPayment_->setText("What you send from Horizon is listed here, ready to be sent again.");
    latest_->setVerticalSpacing(0);
    latest_->setColumnStretch(1, 1);
    // An empty list and a list that does not fit both leave the form its room.
    setMinimumHeight(96);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    book_.watch(this, [this] { presentContacts(); presentPayments(); });
}
void PayeePanel::present(const QString& wallet)
{
    wallet_ = wallet;
    presentContacts();
    presentPayments();
}
void PayeePanel::presentContacts()
{
    clear(tiles_);
    auto contacts = book_.contacts();
    QHash<QString, qint64> last;
    for (const auto& contact : contacts) {
        const auto summary = journal_.paid(wallet::checkAddress(contact.address, book_.testnet()).script);
        if (summary.times) last.insert(contact.address, summary.last.toSecsSinceEpoch());
    }
    std::stable_sort(contacts.begin(), contacts.end(), [&](const Contact& a, const Contact& b) { return last.value(a.address) > last.value(b.address); });
    noContact_->setVisible(contacts.isEmpty());
    all_->setText(contacts.isEmpty() ? QString("Add a contact") : QString("All contacts"));
    columns_ = std::max(1, (contacts_->width() - 36 + 8) / (TileWidth + 8));
    rows_ = std::max(1, (height() - 56) / (TileHeight + 8));
    const int room = std::min<int>(columns_ * rows_, int(contacts.size()));
    for (int i = 0; i < room; ++i) {
        const auto& contact = contacts[i];
        auto* tile = new QPushButton;
        tile->setObjectName(QString("pgn-payee-%1").arg(i));
        tile->setAccessibleName("Send to " + contact.name);
        tile->setToolTip(plainTip(contact.name + '\n' + contact.address + (contact.note.isEmpty() ? QString{} : '\n' + contact.note)));
        tile->setCursor(Qt::PointingHandCursor);
        tile->setStyleSheet(QString("QPushButton{min-height:%1px;max-height:%1px;padding:0;}").arg(TileHeight - 2));
        tile->setMinimumWidth(120); // the window may still be made narrower than these columns
        auto* inside = new QHBoxLayout(tile);
        inside->setContentsMargins(10, 4, 8, 4);
        inside->setSpacing(10);
        auto* badge = new QLabel;
        badge->setPixmap(contactBadge(contact.name, contact.color, 34));
        inside->addWidget(badge);
        auto* text = new QVBoxLayout;
        text->setSpacing(0);
        auto* name = new QLabel;
        name->setTextFormat(Qt::PlainText);
        name->setStyleSheet("font:600 13px 'Segoe UI';color:#e8fffb;");
        name->setText(QFontMetrics(QFont("Segoe UI", 10, QFont::DemiBold)).elidedText(contact.name, Qt::ElideRight, TileWidth - 66));
        auto* when = new QLabel(last.contains(contact.address) ? "Paid " + walletWhen(last.value(contact.address)).toLower() : QString("Never paid yet"));
        when->setProperty("walletRole", "quiet");
        for (auto* label : {badge, name, when}) label->setAttribute(Qt::WA_TransparentForMouseEvents);
        text->addStretch();
        text->addWidget(name);
        text->addWidget(when);
        text->addStretch();
        inside->addLayout(text, 1);
        connect(tile, &QPushButton::clicked, this, [this, address = contact.address] { if (onChoose) onChoose(address); }, Qt::QueuedConnection);
        tiles_->addWidget(tile, i / columns_, i % columns_);
    }
    for (int i = 0; i < 12; ++i) tiles_->setColumnStretch(i, i < columns_ ? 1 : 0);
}
void PayeePanel::presentPayments()
{
    clear(latest_);
    auto payments = journal_.payments(wallet_, std::max(1, (height() - 56) / PaymentHeight));
    // An address without a name is written whole, on two lines when the card is narrow.
    const bool narrow = payments_->width() < 600;
    int room = height() - 56;
    lines_ = 0;
    for (const auto& payment : payments) {
        room -= narrow && !book_.find(payment.outputs.first().address) ? TallPaymentHeight : PaymentHeight;
        if (lines_ && room < 0) break;
        ++lines_;
    }
    payments = payments.mid(0, lines_);
    noPayment_->setVisible(payments.isEmpty());
    for (int i = 0; i < payments.size(); ++i) {
        const auto& payment = payments[i];
        const auto& first = payment.outputs.first();
        const auto* contact = book_.find(first.address);
        auto* badge = new QLabel;
        badge->setMinimumHeight(PaymentHeight);
        badge->setPixmap(contactBadge(contact ? contact->name : QString{}, contact ? contact->color : 7, 26));
        latest_->addWidget(badge, i, 0);
        auto* who = new QLabel;
        who->setTextFormat(Qt::RichText);
        who->setWordWrap(!contact);
        who->setText(QString("<span style='color:#e8fffb'>%1%2</span><br><span style='font-size:12px;color:#7fa3a7'>%3%4</span>")
            .arg((contact ? contact->name.left(26) : walletBreakable(first.address)).toHtmlEscaped(),
                 payment.outputs.size() > 1 ? QString(" and %1 more").arg(payment.outputs.size() - 1) : QString{},
                 payment.txid.isEmpty() ? QString("No answer yet · look in History") : (payment.guessed ? "Probably sent · " : "") + walletWhen(payment.at.toSecsSinceEpoch()),
                 payment.note.isEmpty() ? QString{} : QStringLiteral(" · ") + payment.note.left(28).toHtmlEscaped()));
        who->setToolTip(plainTip(first.address + (payment.note.isEmpty() ? QString{} : '\n' + payment.note)));
        who->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        latest_->addWidget(who, i, 1);
        auto* amount = new QLabel(shownMoney(QString(QChar(0x2212)) + wallet::formatAtomicPgn(payment.total(), true)));
        amount->setStyleSheet(walletMonoStyle(13));
        amount->setToolTip(shownMoney(wallet::formatAtomicPgn(payment.total())) + ' ' + unit_);
        latest_->addWidget(amount, i, 2, Qt::AlignRight);
        auto* again = new QPushButton("Pay again");
        again->setObjectName(QString("pgn-pay-again-%1").arg(i));
        again->setAccessibleName("Pay again " + (contact ? contact->name : first.address));
        again->setProperty("walletRole", "link");
        again->setCursor(Qt::PointingHandCursor);
        connect(again, &QPushButton::clicked, this, [this, payment] { if (onAgain) onAgain(payment); }, Qt::QueuedConnection);
        latest_->addWidget(again, i, 3);
    }
}
void PayeePanel::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    const int columns = std::max(1, (contacts_->width() - 36 + 8) / (TileWidth + 8)), rows = std::max(1, (height() - 56) / (TileHeight + 8));
    if (columns != columns_ || rows != rows_) presentContacts();
    if (event->size() != event->oldSize()) presentPayments();
}
}
