#include "ui/wallet_contacts.h"
#include <QButtonGroup>
#include <QFile>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPainter>
#include "wallet/csv_text.h"
#include <QShortcut>
#include <QStandardPaths>

namespace pgn::ui {
using wallet::AddressBook;
using wallet::Contact;

QColor contactColor(int color)
{
    static const QColor colors[]{"#69efc5", "#5cc8ff", "#ffad4a", "#b79cff", "#ff8a73", "#c3e35b", "#ff8ec7", "#a9c1cd"};
    return colors[std::clamp(color, 0, AddressBook::ContactColors - 1)];
}
QPixmap contactBadge(const QString& name, int color, int size)
{
    const double ratio = qApp->devicePixelRatio();
    QPixmap badge(QSize(size, size) * ratio);
    badge.setDevicePixelRatio(ratio);
    badge.fill(Qt::transparent);
    QPainter p(&badge);
    p.setRenderHint(QPainter::Antialiasing);
    const auto tint = contactColor(color);
    p.setPen(QPen(tint, size > 30 ? 1.6 : 1.2));
    p.setBrush(QColor(tint.red(), tint.green(), tint.blue(), 46));
    p.drawEllipse(QRectF(1, 1, size - 2, size - 2));
    // The first letter of the first word and of the last one, whole signs only (an emoji counts as one letter).
    const auto words = name.split(' ', Qt::SkipEmptyParts);
    const auto letter = [](const QString& word) { return word.left(word.front().isHighSurrogate() ? 2 : 1).toUpper(); };
    const auto text = words.isEmpty() ? QString("?") : words.size() == 1 ? letter(words.first()) : letter(words.first()) + letter(words.last());
    QFont font("Segoe UI");
    font.setPixelSize(int(size * (text.size() > 1 ? 0.38 : 0.46)));
    font.setWeight(QFont::DemiBold);
    p.setFont(font);
    p.setPen(tint.lighter(118));
    p.drawText(QRectF(0, 0, size, size), Qt::AlignCenter, text);
    return badge;
}
void openContactDialog(QWidget* parent, bool testnet, const QString& address, const QString& suggestedName, std::function<void(const Contact&)> saved)
{
    auto& book = AddressBook::shared(testnet);
    book.refresh();
    const auto* known = book.find(address);
    auto draft = known ? *known : Contact{suggestedName, address, {}, int(book.contacts().size() % AddressBook::ContactColors), {}};
    auto* dialog = new ContactDialog(book, known ? known->address : QString{}, draft, parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->onSaved = std::move(saved);
    dialog->open();
}

// ---- Add or edit -------------------------------------------------------------------------------------------------
ContactDialog::ContactDialog(AddressBook& book, const QString& edited, const Contact& draft, QWidget* parent)
    : QDialog(parent), book_(book), edited_(edited), first_(draft)
{
    setObjectName("pgn-contact-dialog");
    setWindowTitle(edited.isEmpty() ? "Add a contact" : "Edit contact");
    setStyleSheet("QDialog{background:#04161b;}" + WalletPanelStyle());
    setModal(true);
    setFixedWidth(560);
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(24, 20, 24, 18);
    box->setSpacing(5);
    auto* head = new QHBoxLayout;
    head->setSpacing(12);
    badge_ = new QLabel;
    head->addWidget(badge_);
    auto* title = walletLabel(windowTitle());
    title->setStyleSheet("font:600 16px 'Segoe UI';color:#e8fffb;");
    head->addWidget(title, 1);
    box->addLayout(head);
    box->addSpacing(6);
    const auto field = [&](const QString& caption, const char* object, const QString& hint, const QString& value, int length) {
        auto* label = walletLabel(caption, "title");
        box->addWidget(label);
        auto* line = new QLineEdit(value);
        line->setObjectName(object);
        line->setPlaceholderText(hint);
        line->setMaxLength(length);
        label->setBuddy(line);
        line->setAccessibleName(caption);
        box->addWidget(line);
        return line;
    };
    const auto state = [&](const char* object) {
        auto* label = walletLabel({}, "quiet");
        label->setObjectName(object);
        label->setTextFormat(Qt::PlainText);
        label->setMinimumHeight(20);
        box->addWidget(label);
        return label;
    };
    name_ = field("Name", "pgn-contact-name", "A person, a miner, an exchange…", draft.name, AddressBook::NameLength);
    nameState_ = state("pgn-contact-name-state");
    address_ = field("Address", "pgn-contact-address", book.testnet() ? "tpgn1…" : "pgn1…", draft.address, 128);
    address_->setStyleSheet(walletMonoStyle(13));
    addressState_ = state("pgn-contact-address-state");
    paste_ = new QPushButton;
    paste_->setObjectName("pgn-contact-paste");
    paste_->setProperty("walletRole", "link");
    paste_->setCursor(Qt::PointingHandCursor);
    box->addWidget(paste_, 0, Qt::AlignLeft);
    warning_ = walletLabel({}, "note");
    warning_->setObjectName("pgn-contact-warning");
    warning_->setTextFormat(Qt::PlainText);
    box->addWidget(warning_);
    box->addSpacing(4);
    note_ = field("Note", "pgn-contact-note", "Optional, only for you", draft.note, AddressBook::NoteLength);
    box->addSpacing(8);
    box->addWidget(walletLabel("Color", "title"));
    auto* palette = new QHBoxLayout;
    palette->setSpacing(6);
    colors_ = new QButtonGroup(this);
    static const char* names[]{"Mint", "Sky", "Amber", "Violet", "Coral", "Lime", "Pink", "Silver"};
    for (int i = 0; i < AddressBook::ContactColors; ++i) {
        auto* dot = new QPushButton;
        dot->setCheckable(true);
        dot->setObjectName(QString("pgn-contact-color-%1").arg(i));
        dot->setAccessibleName(names[i]);
        dot->setToolTip(names[i]);
        dot->setCursor(Qt::PointingHandCursor);
        const auto tint = contactColor(i).name();
        dot->setStyleSheet(QString("QPushButton{min-width:18px;max-width:18px;min-height:18px;max-height:18px;padding:0;border-radius:13px;border:4px solid #04161b;background:%1;}"
                                   "QPushButton:hover{border-color:#17434d;}QPushButton:checked{border:4px solid #e8fffb;}QPushButton:focus{border-color:#9fc4c4;}QPushButton:checked:focus{border-color:#ffffff;}").arg(tint));
        colors_->addButton(dot, i);
        palette->addWidget(dot);
    }
    palette->addStretch();
    colors_->button(std::clamp(draft.color, 0, AddressBook::ContactColors - 1))->setChecked(true);
    box->addLayout(palette);
    error_ = walletLabel({}, "note");
    error_->setObjectName("pgn-contact-error");
    error_->setTextFormat(Qt::PlainText);
    error_->hide();
    box->addSpacing(6);
    box->addWidget(error_);
    box->addSpacing(8);
    auto* row = new QHBoxLayout;
    row->addWidget(walletLabel("Kept only on this computer.", "quiet"), 1);
    cancel_ = new QPushButton("Cancel");
    cancel_->setObjectName("pgn-contact-cancel");
    cancel_->setAutoDefault(false);
    save_ = new QPushButton(edited.isEmpty() ? "Add contact" : "Save");
    save_->setObjectName("pgn-contact-save");
    save_->setProperty("pgn_primary", true);
    save_->setDefault(true);
    row->addWidget(cancel_);
    row->addWidget(save_);
    box->addLayout(row);

    connect(name_, &QLineEdit::textChanged, this, [this] { check(); });
    connect(address_, &QLineEdit::textChanged, this, [this] { check(); });
    connect(name_, &QLineEdit::editingFinished, this, [this] { touchedName_ = true; check(); });
    connect(address_, &QLineEdit::editingFinished, this, [this] { touchedAddress_ = !address_->text().isEmpty(); check(); });
    connect(note_, &QLineEdit::textChanged, this, [this] { leaving_ = false; });
    connect(colors_, &QButtonGroup::idClicked, this, [this](int) { check(); });
    connect(paste_, &QPushButton::clicked, this, [this] { address_->setText(copied_); (name_->text().isEmpty() ? name_ : note_)->setFocus(); });
    connect(cancel_, &QPushButton::clicked, this, [this] { leaving_ = true; reject(); });
    connect(save_, &QPushButton::clicked, this, [this] { store(); });
    copied_ = wallet::bareAddress(QGuiApplication::clipboard()->text().left(1000));
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        copied_ = wallet::bareAddress(QGuiApplication::clipboard()->text().left(1000));
        const bool leaving = leaving_;
        check();
        leaving_ = leaving;
    });
    check();
    // The first thing still to be typed; everything else can be left as it is.
    (name_->text().isEmpty() ? name_ : address_->text().isEmpty() ? address_ : name_)->setFocus();
    if (!edited.isEmpty()) name_->selectAll();
}
Contact ContactDialog::typed() const
{
    return {name_->text(), wallet::bareAddress(address_->text()), note_->text(), colors_->checkedId(), first_.added};
}
void ContactDialog::check()
{
    leaving_ = false;
    error_->hide();
    const auto contact = typed();
    badge_->setPixmap(contactBadge(contact.name, contact.color, 40));
    const auto address = wallet::checkAddress(contact.address, book_.testnet());
    const auto* edited = edited_.isEmpty() ? nullptr : book_.find(edited_);
    const auto* sameAddress = address.valid() ? book_.find(contact.address) : nullptr;
    const auto* sameName = book_.findName(contact.name);
    const auto show = [](QLabel* label, const QString& text, const char* role) { setWalletRole(label, role); label->setText(text); };
    if (sameName && sameName != edited) show(nameState_, QString("You already have a contact named %1. Add a word to tell them apart.").arg(sameName->name), "attention");
    else if (touchedName_ && contact.name.trimmed().isEmpty()) show(nameState_, "Give this contact a name.", "attention");
    else if (const auto warning = book_.nameWarning(contact.name, edited_); !warning.isEmpty()) show(nameState_, warning, "attention");
    else show(nameState_, {}, "quiet");
    if (sameAddress && sameAddress != edited) show(addressState_, QString("You already have this address: it belongs to %1.").arg(sameAddress->name), "attention");
    else if (address.valid()) show(addressState_, QString("\u2713 Valid %1 address").arg(book_.testnet() ? "testnet" : "mainnet"), "good");
    else if (address.state == wallet::AddressState::Empty) show(addressState_, touchedAddress_ ? "Paste the address of this contact." : QString{}, "quiet");
    // Someone who types letter after letter is not told that every letter is wrong: only a full text, or a field left.
    else if (address.state == wallet::AddressState::NotAnAddress && !touchedAddress_ && contact.address.size() < 20) show(addressState_, {}, "quiet");
    else show(addressState_, book_.fault({"\u2013", contact.address}, edited_), "attention");
    // The contact being edited counts too: its new address may only look like the former one.
    const auto twin = book_.likeness(contact.address);
    warning_->setVisible(bool(twin));
    if (twin) warning_->setText(QString("Careful: this address starts and ends like %1, but it is another one. Swindlers make such addresses. Compare every letter.\n%2")
                                    .arg(edited && twin.address == edited->address ? QString("the one this contact has now") : twin.of, twin.address));
    const auto& copied = copied_;
    const bool offer = contact.address.isEmpty() && copied.size() < 128 && wallet::checkAddress(copied, book_.testnet()).valid() && !book_.find(copied);
    paste_->setVisible(offer);
    if (offer) paste_->setText("Use the address you copied:\n" + copied);
    save_->setEnabled(book_.fault(contact, edited_).isEmpty());
    adjustSize();
}
void ContactDialog::store()
{
    if (!save_->isEnabled()) return;
    const auto contact = typed();
    if (const auto error = book_.save(contact, edited_); !error.isEmpty()) {
        error_->setText(error);
        error_->show();
        adjustSize();
        return;
    }
    const auto* saved = book_.find(contact.address);
    if (onSaved && saved) onSaved(*saved);
    QDialog::accept();
}
void ContactDialog::reject()
{
    auto now = typed();
    now.name = now.name.trimmed();
    // What was typed is not lost by one key pressed too fast.
    if (!leaving_ && !(now == first_) && !(now.name.isEmpty() && now.address.isEmpty() && now.note.isEmpty())) {
        error_->setText("This contact isn't saved. Press Esc again, or Cancel, to leave without saving.");
        error_->show();
        adjustSize();
        leaving_ = true;
        return;
    }
    QDialog::reject();
}

// ---- The page ----------------------------------------------------------------------------------------------------
namespace {
enum ContactColumn { NameColumn, AddressColumn, NoteColumn, PaidColumn, ContactColumns };
QPushButton* linkButton(const QString& text)
{
    auto* button = new QPushButton(text);
    button->setProperty("walletRole", "link");
    button->setCursor(Qt::PointingHandCursor);
    return button;
}
}
WalletContactsPage::WalletContactsPage(AddressBook& book, QWidget* parent) : QWidget(parent), book_(book)
{
    setObjectName("pgn-wallet-contacts-page");
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(0, 10, 0, 4);
    box->setSpacing(8);
    auto* tools = new QHBoxLayout;
    tools->setSpacing(8);
    search_ = new QLineEdit;
    search_->setObjectName("pgn-contacts-search");
    search_->setPlaceholderText("Search a name, an address or a note");
    search_->setAccessibleName("Search the contacts");
    search_->setClearButtonEnabled(true);
    search_->setMaximumWidth(420);
    tools->addWidget(search_, 1);
    count_ = walletLabel({}, "quiet");
    count_->setObjectName("pgn-contacts-count");
    count_->setWordWrap(false);
    tools->addWidget(count_);
    tools->addStretch();
    import_ = new QPushButton("Import…");
    import_->setObjectName("pgn-contacts-import");
    import_->setToolTip("Add contacts from a CSV file: one line for each, with its name and address.");
    export_ = new QPushButton("Export…");
    export_->setObjectName("pgn-contacts-export");
    export_->setToolTip("Save every contact in a CSV file, to keep a copy or take them to another computer.");
    add_ = new QPushButton("Add contact");
    add_->setObjectName("pgn-contacts-add");
    add_->setProperty("pgn_primary", true);
    add_->setToolTip("Ctrl+N");
    for (auto* button : {import_, export_, add_}) tools->addWidget(button);
    box->addLayout(tools);
    me_ = walletCard();
    me_->setObjectName("pgn-contacts-me");
    auto* mine = new QHBoxLayout(me_);
    mine->setContentsMargins(12, 6, 8, 6);
    mine->setSpacing(12);
    auto* face = new QLabel;
    face->setPixmap(contactBadge("You", 0, 28));
    mine->addWidget(face);
    myWallet_ = walletLabel({}, "value");
    myWallet_->setTextFormat(Qt::PlainText);
    myWallet_->setWordWrap(false);
    mine->addWidget(myWallet_);
    myAddress_ = new WalletCodeLabel;
    myAddress_->setObjectName("pgn-contacts-my-address");
    myAddress_->setStyleSheet(walletMonoStyle(13));
    myAddress_->setAccessibleName("Your own address");
    mine->addWidget(myAddress_, 1);
    copyMine_ = linkButton("Copy my address");
    copyMine_->setObjectName("pgn-contacts-copy-mine");
    copyMine_->setToolTip("The address to give to someone who wants to pay you.");
    mine->addWidget(copyMine_);
    auto* receive = linkButton("Receive…");
    receive->setObjectName("pgn-contacts-receive");
    mine->addWidget(receive);
    bindWalletCopy(copyMine_, [this] { return mine_; });
    connect(receive, &QPushButton::clicked, this, [this] { if (onReceive) onReceive(); });
    me_->hide();
    box->addWidget(me_);
    problem_ = walletLabel({}, "note");
    problem_->setObjectName("pgn-contacts-problem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->hide();
    box->addWidget(problem_);

    auto* row = new QHBoxLayout;
    row->setSpacing(12);
    list_ = new QWidget;
    list_->setProperty("walletPlain", true);
    auto* listBox = new QVBoxLayout(list_);
    listBox->setContentsMargins(0, 0, 0, 0);
    listBox->setSpacing(6);
    nothing_ = walletLabel({}, nullptr);
    nothing_->setObjectName("pgn-contacts-nothing");
    nothing_->setStyleSheet(WalletHintStyle());
    nothing_->hide();
    listBox->addWidget(nothing_);
    table_ = walletTable({"Name", "Address", "Note", "Last paid"}, {});
    table_->setObjectName("pgn-contacts-table");
    table_->setAccessibleName("Contacts");
    table_->verticalHeader()->setDefaultSectionSize(40);
    table_->setIconSize(QSize(26, 26));
    table_->horizontalHeader()->setSectionResizeMode(NameColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(NoteColumn, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionsClickable(true);
    table_->horizontalHeader()->setSortIndicatorShown(true);
    table_->horizontalHeader()->setSortIndicator(NameColumn, Qt::AscendingOrder);
    table_->setColumnWidth(NameColumn, 230);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    table_->installEventFilter(this);
    listBox->addWidget(table_, 1);
    row->addWidget(list_, 1);

    // An empty book says what it is for and offers the first gesture.
    empty_ = new QWidget;
    empty_->setProperty("walletPlain", true);
    auto* emptyBox = new QVBoxLayout(empty_);
    emptyBox->setContentsMargins(0, 28, 0, 0);
    emptyBox->setSpacing(10);
    auto* faces = new QLabel;
    {
        QPixmap group(QSize(148, 64) * qApp->devicePixelRatio());
        group.setDevicePixelRatio(qApp->devicePixelRatio());
        group.fill(Qt::transparent);
        QPainter p(&group);
        p.drawPixmap(0, 6, contactBadge("A", 1, 52));
        p.drawPixmap(96, 6, contactBadge("R", 3, 52));
        p.drawPixmap(42, 0, contactBadge("+", 0, 64));
        p.end();
        faces->setPixmap(group);
    }
    emptyBox->addWidget(faces, 0, Qt::AlignHCenter);
    auto* welcome = walletLabel("Pay people by name");
    welcome->setObjectName("pgn-contacts-welcome");
    welcome->setWordWrap(false);
    welcome->setStyleSheet("font:600 18px 'Segoe UI';color:#e8fffb;");
    emptyBox->addWidget(welcome, 0, Qt::AlignHCenter);
    auto* explain = walletLabel("Save an address once with a name. Then type the name in Send, and read it in History instead of a long address.\n"
                                "Your contacts stay on this computer and serve both wallets.");
    explain->setObjectName("pgn-contacts-explain");
    explain->setAlignment(Qt::AlignHCenter);
    explain->setFixedWidth(480);
    // Between two stretches, so that its height is worked out for its own width and not for that of the page.
    auto* middle = new QHBoxLayout;
    middle->addStretch();
    middle->addWidget(explain);
    middle->addStretch();
    emptyBox->addLayout(middle);
    auto* start = new QHBoxLayout;
    auto* first = new QPushButton("Add your first contact");
    first->setObjectName("pgn-contacts-first");
    first->setProperty("pgn_primary", true);
    auto* bring = new QPushButton("Import a list…");
    bring->setObjectName("pgn-contacts-first-import");
    start->addStretch();
    start->addWidget(first);
    start->addWidget(bring);
    start->addStretch();
    emptyBox->addLayout(start);
    emptyBox->addStretch();
    row->addWidget(empty_, 1);

    auto* side = new QWidget;
    side->setProperty("walletPlain", true);
    side->setFixedWidth(340);
    auto* sideBox = new QVBoxLayout(side);
    sideBox->setContentsMargins(0, 0, 0, 0);
    sideBox->setSpacing(12);
    card_ = walletCard();
    card_->setObjectName("pgn-contact-card");
    auto* cardBox = new QVBoxLayout(card_);
    cardBox->setContentsMargins(16, 16, 16, 14);
    cardBox->setSpacing(8);
    auto* who = new QHBoxLayout;
    who->setSpacing(12);
    badge_ = new QLabel;
    who->addWidget(badge_, 0, Qt::AlignTop);
    name_ = walletLabel({});
    name_->setObjectName("pgn-contact-shown-name");
    name_->setTextFormat(Qt::PlainText);
    name_->setStyleSheet("font:600 17px 'Segoe UI';color:#e8fffb;");
    who->addWidget(name_, 1);
    cardBox->addLayout(who);
    address_ = new WalletCodeLabel;
    address_->setObjectName("pgn-contact-shown-address");
    address_->setStyleSheet(walletMonoStyle(14));
    address_->setAccessibleName("Address of the contact");
    cardBox->addWidget(address_);
    note_ = walletLabel({}, "value");
    note_->setObjectName("pgn-contact-shown-note");
    note_->setTextFormat(Qt::PlainText);
    cardBox->addWidget(note_);
    facts_ = walletLabel({}, "quiet");
    facts_->setObjectName("pgn-contact-facts");
    cardBox->addWidget(facts_);
    auto* past = linkButton("Payments with this contact");
    past->setObjectName("pgn-contact-history");
    past->setToolTip("Opens the History, with this address in its search.");
    cardBox->addWidget(past, 0, Qt::AlignLeft);
    pay_ = new QPushButton("Send to this contact");
    pay_->setObjectName("pgn-contact-pay");
    pay_->setProperty("pgn_primary", true);
    cardBox->addWidget(pay_);
    auto* deeds = new QHBoxLayout;
    deeds->setSpacing(6);
    copy_ = new QPushButton("Copy address");
    copy_->setObjectName("pgn-contact-copy");
    edit_ = new QPushButton("Edit…");
    edit_->setObjectName("pgn-contact-edit");
    delete_ = new QPushButton("Delete");
    delete_->setObjectName("pgn-contact-delete");
    for (auto* button : {copy_, edit_, delete_}) { button->setStyleSheet("padding:0 11px;"); deeds->addWidget(button, button == copy_ ? 1 : 0); }
    cardBox->addLayout(deeds);
    sideBox->addWidget(card_);
    suggestions_ = walletCard();
    suggestions_->setObjectName("pgn-contacts-suggestions");
    auto* suggestBox = new QVBoxLayout(suggestions_);
    suggestBox->setContentsMargins(16, 12, 16, 12);
    suggestBox->setSpacing(6);
    suggestBox->addWidget(walletLabel("Paid lately, not named yet", "title"));
    suggestionRows_ = new QVBoxLayout;
    suggestionRows_->setSpacing(4);
    suggestBox->addLayout(suggestionRows_);
    sideBox->addWidget(suggestions_);
    sideBox->addStretch();
    row->addWidget(side);
    box->addLayout(row, 1);
    notice_ = new WalletNotice;
    notice_->setObjectName("pgn-contacts-notice");
    box->addWidget(notice_);

    chooseFile = [this](bool save) {
        const auto folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        return save ? QFileDialog::getSaveFileName(this, "Export the contacts", folder + "/PGN contacts.csv", "CSV table (*.csv)")
                    : QFileDialog::getOpenFileName(this, "Import contacts", folder, "CSV table (*.csv *.txt);;All files (*)");
    };
    connect(search_, &QLineEdit::textChanged, this, [this] { filter(); });
    connect(search_, &QLineEdit::returnPressed, this, [this] { if (chosen()) table_->setFocus(Qt::TabFocusReason); });
    search_->installEventFilter(this);
    connect(table_, &QTableWidget::itemSelectionChanged, this, [this] { presentChosen(); });
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int, int) { edit(); });
    connect(table_, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& at) { menu(at); });
    connect(table_->horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int column) {
        const auto order = table_->horizontalHeader()->sortIndicatorOrder();
        table_->sortItems(column, order);
        if (table_->currentRow() >= 0) table_->scrollToItem(table_->currentItem());
    });
    for (auto* button : {add_, first}) connect(button, &QPushButton::clicked, this, [this] { create(); });
    for (auto* button : {import_, bring}) connect(button, &QPushButton::clicked, this, [this] { importFile(); });
    connect(export_, &QPushButton::clicked, this, [this] { exportFile(); });
    connect(edit_, &QPushButton::clicked, this, [this] { edit(); });
    connect(delete_, &QPushButton::clicked, this, [this] { remove(); });
    connect(pay_, &QPushButton::clicked, this, [this] { if (const auto* contact = chosen(); contact && onPay) onPay(contact->address); });
    connect(past, &QPushButton::clicked, this, [this] { if (const auto* contact = chosen(); contact && onSee) onSee(contact->address); });
    bindWalletCopy(copy_, [this] { const auto* contact = chosen(); return contact ? contact->address : QString{}; });
    const auto shortcut = [this](const QKeySequence& keys, auto act) {
        auto* key = new QShortcut(keys, this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
        connect(key, &QShortcut::activated, this, act);
    };
    shortcut(QKeySequence("Ctrl+N"), [this] { create(); });
    shortcut(QKeySequence("Ctrl+F"), [this] { search_->setFocus(Qt::ShortcutFocusReason); search_->selectAll(); });
    shortcut(QKeySequence("Ctrl+Z"), [this] { notice_->act(); });
    book_.watch(this, [this] { present(); });
    present();
}
void WalletContactsPage::presentMe(const QString& wallet, const QString& address)
{
    mine_ = address;
    myWallet_->setText("You · " + wallet);
    myAddress_->setText(walletBreakable(address));
    me_->setVisible(!address.isEmpty());
}
const Contact* WalletContactsPage::chosen() const
{
    const int row = table_->currentRow();
    const auto* item = row < 0 || table_->isRowHidden(row) ? nullptr : table_->item(row, NameColumn);
    return item ? book_.find(item->data(Qt::UserRole).toString()) : nullptr;
}
void WalletContactsPage::present()
{
    const auto& contacts = book_.contacts();
    const auto kept = table_->currentRow() >= 0 && table_->item(table_->currentRow(), 0) ? table_->item(table_->currentRow(), 0)->data(Qt::UserRole).toString() : QString{};
    const int place = table_->currentRow();
    {
        const QSignalBlocker quiet(table_);
        table_->setUpdatesEnabled(false);
        table_->setRowCount(int(contacts.size()));
        for (int row = 0; row < contacts.size(); ++row) {
            const auto& contact = contacts[row];
            const auto summary = paid ? paid(contact.address) : wallet::PaidSummary{};
            const QString cells[ContactColumns]{contact.name, contact.address, contact.note, summary.times ? walletWhen(summary.last.toSecsSinceEpoch()) : QString{}};
            for (int column = 0; column < ContactColumns; ++column) {
                auto* item = table_->item(row, column);
                if (!item) table_->setItem(row, column, item = column == PaidColumn ? new WalletWhenItem : new QTableWidgetItem);
                if (item->text() != cells[column]) item->setText(cells[column]);
                item->setToolTip(plainTip(cells[column]));
                if (column == AddressColumn) { QFont mono; mono.setFamilies({"Cascadia Mono", "Consolas"}); mono.setPointSize(9); item->setFont(mono); }
                if (column == NoteColumn || column == PaidColumn) item->setForeground(QColor("#9fc4c4"));
                if (column == PaidColumn) item->setData(Qt::UserRole, summary.times ? summary.last.toSecsSinceEpoch() : 0);
            }
            auto* name = table_->item(row, NameColumn);
            const auto face = contact.name + QChar('\n') + QString::number(contact.color);
            name->setData(Qt::UserRole, contact.address);
            if (name->data(Qt::UserRole + 1) != face) { name->setData(Qt::UserRole + 1, face); name->setIcon(contactBadge(contact.name, contact.color, 26)); }
        }
        const auto* header = table_->horizontalHeader();
        table_->sortItems(header->sortIndicatorSection(), header->sortIndicatorOrder());
        table_->setUpdatesEnabled(true);
    }
    const bool any = !contacts.isEmpty();
    list_->setVisible(any);
    empty_->setVisible(!any);
    for (auto* widget : std::initializer_list<QWidget*>{search_, import_, export_, add_}) widget->setVisible(any);
    problem_->setText(book_.problem());
    problem_->setVisible(!book_.problem().isEmpty());
    int at = -1;
    for (int row = 0; row < table_->rowCount() && at < 0; ++row) if (table_->item(row, 0)->data(Qt::UserRole) == kept) at = row;
    if (at < 0 && any) at = std::clamp(place, 0, table_->rowCount() - 1); // after a deletion, its neighbour
    if (at >= 0) table_->setCurrentCell(at, 0);
    filter();
    presentSuggestions();
}
void WalletContactsPage::filter()
{
    const auto text = search_->text().trimmed();
    int shown = 0, first = -1;
    for (int row = 0; row < table_->rowCount(); ++row) {
        bool match = text.isEmpty();
        for (const int column : {NameColumn, AddressColumn, NoteColumn}) match = match || table_->item(row, column)->text().contains(text, Qt::CaseInsensitive);
        table_->setRowHidden(row, !match);
        shown += match;
        if (match && first < 0) first = row;
    }
    const int all = table_->rowCount();
    count_->setText(!all ? QString{} : text.isEmpty() ? (all == 1 ? QString("1 contact") : QString("%1 contacts").arg(all)) : QString("%1 of %2").arg(shown).arg(all));
    nothing_->setVisible(all && !shown);
    if (all && !shown) nothing_->setText(QString("No contact matches “%1”.").arg(text));
    if (first >= 0 && (table_->currentRow() < 0 || table_->isRowHidden(table_->currentRow()))) table_->setCurrentCell(first, 0);
    presentChosen();
}
void WalletContactsPage::presentChosen()
{
    const auto* contact = chosen();
    card_->setVisible(contact);
    if (!contact) return;
    badge_->setPixmap(contactBadge(contact->name, contact->color, 48));
    name_->setText(contact->name);
    address_->setText(walletBreakable(contact->address));
    note_->setText(contact->note);
    note_->setVisible(!contact->note.isEmpty());
    const auto summary = paid ? paid(contact->address) : wallet::PaidSummary{};
    facts_->setText((summary.times ? QString("Paid %1 from Horizon · %2 %3 in all · last %4")
                                         .arg(summary.times == 1 ? QString("once") : QString("%1 times").arg(summary.times),
                                              shownMoney(wallet::formatAtomicPgn(summary.total, true)), unit_, walletWhen(summary.last.toSecsSinceEpoch()).toLower())
                                   : QString("Not paid from Horizon yet")) + " · added " + contact->added.toLocalTime().toString("yyyy-MM-dd"));
}
void WalletContactsPage::presentSuggestions()
{
    while (auto* item = suggestionRows_->takeAt(0)) { delete item->widget(); delete item; }
    int shown = 0;
    for (const auto& address : unnamed ? unnamed() : QStringList{}) {
        if (shown == 4) break;
        auto* line = new QWidget;
        line->setProperty("walletPlain", true);
        auto* row = new QHBoxLayout(line);
        row->setContentsMargins(0, 0, 0, 0);
        auto* text = new WalletCodeLabel(walletBreakable(address));
        text->setStyleSheet(walletMonoStyle(12));
        text->setToolTip(address);
        row->addWidget(text, 1);
        auto* name = linkButton("Name it");
        name->setObjectName(QString("pgn-contacts-name-%1").arg(shown));
        name->setAccessibleName("Name " + address);
        row->addWidget(name);
        // After the click: saving fills these rows again.
        connect(name, &QPushButton::clicked, this, [this, address] {
            auto* dialog = new ContactDialog(book_, {}, {{}, address, {}, int(book_.contacts().size() % AddressBook::ContactColors), {}}, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->onSaved = [this](const Contact& contact) { welcome(contact); };
            dialog->open();
        }, Qt::QueuedConnection);
        suggestionRows_->addWidget(line);
        ++shown;
    }
    suggestions_->setVisible(shown);
    // Nothing to say beside an empty book: its first gesture then stands in the middle of the page.
    card_->parentWidget()->setVisible(shown || !book_.contacts().isEmpty());
}
void WalletContactsPage::select(const QString& address)
{
    const auto* contact = book_.find(address);
    if (!contact) return;
    if (!search_->text().isEmpty()) search_->clear();
    for (int row = 0; row < table_->rowCount(); ++row)
        if (table_->item(row, NameColumn)->data(Qt::UserRole) == contact->address) { table_->setCurrentCell(row, 0); table_->scrollToItem(table_->item(row, 0)); }
}
// It is in the file: its row is there, chosen, and outlined once.
void WalletContactsPage::welcome(const Contact& contact)
{
    select(contact.address);
    const int row = table_->currentRow();
    if (!arrived_) arrived_ = new WalletOutline(table_->viewport());
    if (row >= 0) arrived_->close(table_->visualRect(table_->model()->index(row, 0)).united(table_->visualRect(table_->model()->index(row, ContactColumns - 1))));
    notice_->say(contact.name + " is in your contacts.");
}
void WalletContactsPage::create()
{
    auto* dialog = new ContactDialog(book_, {}, {{}, {}, {}, int(book_.contacts().size() % AddressBook::ContactColors), {}}, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->onSaved = [this](const Contact& contact) { table_->setFocus(); welcome(contact); };
    dialog->open();
}
void WalletContactsPage::edit()
{
    const auto* contact = chosen();
    if (!contact) return;
    auto* dialog = new ContactDialog(book_, contact->address, *contact, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->onSaved = [this, former = *contact](const Contact& now) {
        select(now.address);
        if (now == former) return;
        notice_->say("Saved.", "Undo", [this, former, address = now.address] {
            const auto error = book_.save(former, address);
            select(former.address);
            notice_->say(error.isEmpty() ? QString("%1 is as before.").arg(former.name) : error, {}, {}, !error.isEmpty());
        });
    };
    dialog->open();
}
void WalletContactsPage::remove()
{
    const auto* contact = chosen();
    if (!contact) return;
    // No question before: the contact comes back with one click, for as long as the line is there.
    Contact gone;
    if (const auto error = book_.remove(contact->address, &gone); !error.isEmpty()) { notice_->say(error, {}, {}, true); return; }
    if (table_->isVisible()) table_->setFocus();
    notice_->say(gone.name + " was deleted.", "Undo", [this, gone] {
        const auto error = book_.save(gone);
        select(gone.address);
        notice_->say(error.isEmpty() ? gone.name + " is back." : error, {}, {}, !error.isEmpty());
    });
}
void WalletContactsPage::importFile()
{
    const auto path = chooseFile(false);
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { notice_->say("This file could not be opened. " + file.errorString(), {}, {}, true); return; }
    const auto found = book_.readImport(file.read(AddressBook::LargestFile + 1)); // a larger file is refused without being read whole
    if (!found.error.isEmpty()) { notice_->say(found.error, {}, {}, true); return; }
    // What will change is said before it changes.
    auto* ask = new QDialog(this);
    ask->setObjectName("pgn-contacts-import-review");
    ask->setAttribute(Qt::WA_DeleteOnClose);
    ask->setWindowTitle("Import contacts");
    ask->setStyleSheet("QDialog{background:#04161b;}" + WalletPanelStyle());
    ask->setFixedWidth(560);
    auto* box = new QVBoxLayout(ask);
    box->setContentsMargins(24, 20, 24, 18);
    box->setSpacing(10);
    const int fresh = int(found.fresh.size());
    auto* title = walletLabel(!fresh ? QString("No new contact in this file") : fresh == 1 ? QString("1 new contact") : QString("%1 new contacts").arg(fresh));
    title->setStyleSheet("font:600 16px 'Segoe UI';color:#e8fffb;");
    box->addWidget(title);
    if (fresh) {
        // All of them, each with its whole address: a file can come from anybody.
        QStringList lines;
        for (const auto& contact : found.fresh) lines.append(contact.name + "\n    " + contact.address);
        auto* who = new QPlainTextEdit(lines.join('\n'));
        who->setObjectName("pgn-contacts-import-list");
        who->setAccessibleName("Contacts to add");
        who->setReadOnly(true);
        who->setLineWrapMode(QPlainTextEdit::NoWrap);
        who->setTabChangesFocus(true);
        who->setStyleSheet("QPlainTextEdit{background:#061b22;color:#e8fffb;border:1px solid #17434d;border-radius:7px;padding:6px;font:12px 'Cascadia Mono','Consolas',monospace;}");
        who->setFixedHeight(std::min(fresh, 5) * 2 * 17 + 30);
        box->addWidget(who);
    }
    if (!found.careful.isEmpty()) {
        auto* careful = walletLabel(found.careful.mid(0, 4).join('\n') + (found.careful.size() > 4 ? QString("\n…and %1 more").arg(found.careful.size() - 4) : QString{}) +
                                    "\nAdd them only if you trust who gave you this file.", "note");
        careful->setTextFormat(Qt::PlainText);
        careful->setObjectName("pgn-contacts-import-careful");
        box->addWidget(careful);
    }
    if (found.known) box->addWidget(walletLabel(found.known == 1 ? QString("1 is already in your contacts and stays as it is.") : QString("%1 are already in your contacts and stay as they are.").arg(found.known)));
    if (!found.refused.isEmpty()) {
        auto* refused = walletLabel(QString("%1 left out:\n").arg(found.refused.size() == 1 ? QString("1 line is") : QString("%1 lines are").arg(found.refused.size())) +
                                    found.refused.mid(0, 5).join('\n') + (found.refused.size() > 5 ? QString("\n…and %1 more").arg(found.refused.size() - 5) : QString{}), "note");
        refused->setTextFormat(Qt::PlainText);
        refused->setObjectName("pgn-contacts-import-refused");
        box->addWidget(refused);
    }
    auto* row = new QHBoxLayout;
    row->addStretch();
    auto* cancel = new QPushButton(fresh ? "Cancel" : "Close");
    row->addWidget(cancel);
    connect(cancel, &QPushButton::clicked, ask, &QDialog::reject);
    if (fresh) {
        auto* go = new QPushButton(fresh == 1 ? QString("Add it") : QString("Add %1 contacts").arg(fresh));
        go->setObjectName("pgn-contacts-import-go");
        go->setProperty("pgn_primary", true);
        go->setDefault(true);
        row->addWidget(go);
        connect(go, &QPushButton::clicked, ask, [this, ask, fresh, contacts = found.fresh] {
            const auto error = book_.add(contacts);
            ask->accept();
            if (!error.isEmpty()) { notice_->say(error, {}, {}, true); return; }
            select(contacts.first().address);
            notice_->say(fresh == 1 ? QString("1 contact added.") : QString("%1 contacts added.").arg(fresh), "Undo", [this, contacts] {
                const auto error = book_.remove(contacts);
                notice_->say(error.isEmpty() ? QString("The import was undone.") : error, {}, {}, !error.isEmpty());
            });
        });
    }
    box->addLayout(row);
    ask->open();
}
void WalletContactsPage::exportFile()
{
    auto path = chooseFile(true);
    if (path.isEmpty()) return;
    if (!path.contains('.')) path += ".csv";
    const auto fault = wallet::saveWhole(path, book_.exported());
    const bool good = fault.isEmpty();
    notice_->say(good ? QString("%1 contacts saved in %2").arg(book_.contacts().size()).arg(QDir::toNativeSeparators(path)) + ". Anyone who opens this file can read them." : "The contacts could not be saved there. " + fault, {}, {}, !good);
}
void WalletContactsPage::menu(const QPoint& at)
{
    if (!table_->itemAt(at) || !chosen()) return;
    QMenu menu(this);
    menu.setObjectName("pgn-contacts-menu");
    menu.addAction("Send to this contact", pay_, &QPushButton::click);
    menu.addAction("Copy address", copy_, &QPushButton::click);
    menu.addAction("Copy name", this, [this] { if (const auto* contact = chosen()) QGuiApplication::clipboard()->setText(contact->name); });
    menu.addSeparator();
    menu.addAction("Edit…", this, [this] { edit(); });
    menu.addAction("Delete", this, [this] { remove(); });
    menu.exec(table_->viewport()->mapToGlobal(at));
}
bool WalletContactsPage::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::KeyPress) {
        const auto key = static_cast<QKeyEvent*>(event)->key();
        if (watched == search_ && key == Qt::Key_Down) { table_->setFocus(Qt::TabFocusReason); return true; }
        if (watched == search_ && key == Qt::Key_Escape && !search_->text().isEmpty()) { search_->clear(); return true; }
        if (watched == table_) {
            if (key == Qt::Key_Return || key == Qt::Key_Enter) { pay_->click(); return true; }
            if (key == Qt::Key_F2) { edit(); return true; }
            if (key == Qt::Key_Delete) { remove(); return true; }
        }
    }
    return QWidget::eventFilter(watched, event);
}
void WalletContactsPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    book_.refresh();
    present();
}
void WalletContactsPage::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    // On a narrow window the note gives its room to the address, which must stay whole.
    table_->setColumnHidden(NoteColumn, width() < 1100);
    table_->horizontalHeader()->setSectionResizeMode(AddressColumn, width() < 1100 ? QHeaderView::Stretch : QHeaderView::ResizeToContents);
}
}
