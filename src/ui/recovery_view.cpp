#include "ui/recovery_view.h"
#include "app/card_name.h"
#include "ui/refresh_button.h"
#include "ui/slider_style.h"

#include "ui/explorer_widgets.h"
#include "ui/loading_outline.h"
#include "ui/motion.h"
#include "ui/motion_marks.h"
#include "ui/motion_material.h"
#include "ui/motion_paint.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDate>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedLayout>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace pgn::ui {
namespace {

const QColor background("#010b10"), panel("#061b22"), border("#17434d");
const QColor ink("#e8fffb"), dim("#9fc4c4"), quiet("#789da0");
const QColor mint("#69efc5"), amber("#ffad4a"), rust("#ff6474"), blue("#7fd0ff"), violet("#b7a3ff");
const QColor searching("#2fd6d0");
const QColor presentColor("#14695f"), unreadColor("#0a232a"), subduedHole("#6d5438");
const QString unknown = QStringLiteral("—");
constexpr int Rows = 8, Columns = 140, Cells = Rows * Columns;
constexpr int DashboardMs = 820, SelectionMs = 480;
constexpr std::size_t MaxTrails = 24;

QFont type(int pixels, bool bold = false, bool mono = false)
{
    QFont font(mono ? QStringLiteral("Consolas") : QStringLiteral("Segoe UI"));
    font.setPixelSize(pixels);
    if (bold) font.setWeight(QFont::DemiBold);
    return font;
}

QString number(std::uint64_t value)
{
    // Keep the mockup's grouped digits without relying on the machine's locale.
    QString text = QString::number(value);
    for (qsizetype i = text.size() - 3; i > 0; i -= 3) text.insert(i, QChar(0x202f));
    return text;
}

QString number(std::optional<std::uint64_t> value) { return value ? number(*value) : unknown; }

QString bytes(std::optional<std::uint64_t> value)
{
    if (!value) return unknown;
    constexpr std::array units{"B", "kB", "MB", "GB", "TB", "PB", "EB"};
    double amount = double(*value);
    std::size_t unit = 0;
    while (amount >= 1000 && unit + 1 < units.size()) { amount /= 1000; ++unit; }
    return QStringLiteral("%1 %2").arg(QString::number(amount, 'f', unit && amount < 10 ? 1 : 0), units[unit]);
}

QString wallTime(double milliseconds)
{
    if (!std::isfinite(milliseconds) || milliseconds < 0) return unknown;
    const double seconds = milliseconds / 1000.;
    if (seconds < 60) return QStringLiteral("%1 s").arg(QString::number(seconds, 'f', seconds > 0 && seconds < 10 ? 1 : 0));
    if (seconds < 3600) return QStringLiteral("%1 min").arg(int(std::ceil(seconds / 60.)));
    return QStringLiteral("%1 h").arg(QString::number(seconds / 3600., 'f', 1));
}

QString estimatedTime(std::optional<std::uint64_t> hundredths,
                      std::optional<std::chrono::milliseconds> measured)
{
    if (hundredths == 0) return wallTime(0);
    if (!hundredths || !measured || measured->count() <= 0) return unknown;
    return wallTime(double(*hundredths) * double(measured->count()));
}

QString text(const std::string& value) { return QString::fromStdString(value); }
// A ticket number is a name: its digits stay together. Only amounts are grouped.
QString ticketName(RecoveryTicketId id) { return QStringLiteral("Ticket %1").arg(id); }

QString reportName(const RecoveryReportKey& key)
{
    const auto name = ticketName(key.number);
    return key.report.empty() ? name : name + QStringLiteral(" · ") + text(key.report);
}

QString hundredthRanges(const RecoveryHundredths& cells)
{
    QStringList ranges;
    for (unsigned index = 0; index < cells.size();) {
        if (!cells.test(index)) {
            ++index;
            continue;
        }
        const auto first = ++index;
        while (index < cells.size() && cells.test(index)) ++index;
        ranges += first == index ? number(first) : number(first) + u'–' + number(index);
    }
    return ranges.join(QStringLiteral(", "));
}

struct ReportHash {
    std::size_t operator()(const RecoveryReportKey& key) const
    {
        return std::hash<RecoveryTicketId>{}(key.number) ^ std::hash<std::string>{}(key.report);
    }
};

RecoveryHundredths savedCells(const RecoveryWork& work)
{
    if (work.verified) return *work.verified;
    RecoveryHundredths cells;
    for (unsigned i = 0; i < std::min(work.saved.value_or(0), 100u); ++i) cells.set(i);
    return cells;
}

QLabel* label(const QString& words, int size, bool bold = false, const QColor& color = ink, bool mono = false)
{
    auto* out = new QLabel(words);
    out->setTextFormat(Qt::PlainText);
    out->setFont(type(size, bold, mono));
    out->setStyleSheet(QStringLiteral("color:%1").arg(color.name()));
    return out;
}

void color(QLabel* out, const QColor& tone)
{
    out->setStyleSheet(QStringLiteral("color:%1").arg(tone.name()));
}

QFrame* card(const char* name)
{
    auto* frame = new QFrame;
    frame->setObjectName(name);
    frame->setProperty("recoveryCard", true);
    return frame;
}

QPushButton* button(const QString& title, const char* name)
{
    auto* out = new QPushButton(title);
    out->setObjectName(name);
    out->setCursor(Qt::PointingHandCursor);
    return out;
}

QLineEdit* field(const QString& title, const char* name, bool date = false)
{
    auto* out = new QLineEdit;
    out->setObjectName(name);
    out->setAccessibleName(title);
    out->setPlaceholderText(title);
    out->setMaxLength(date ? 10 : 20);
    out->setValidator(new QRegularExpressionValidator(
        QRegularExpression(date ? "[0-9]{0,4}(-[0-9]{0,2}){0,2}" : "[0-9]{0,20}"), out));
    return out;
}

QString recoveryStyle()
{
    return QStringLiteral(R"(
    QWidget { background:transparent; }
    QWidget#pgn-recovery { background:#010b10; color:#e8fffb; }
    QFrame[recoveryCard="true"] { background:#061b22; border:1px solid #17434d; border-radius:12px; }
    QLabel { border:0; background:transparent; color:#e8fffb; }
    QPushButton, QLineEdit, QComboBox {
        background:#04161b; border:1px solid #256573; border-radius:7px;
        color:#e8fffb; padding:0 12px; min-height:30px; font:13px 'Segoe UI';
    }
    QPushButton:hover { background:#0b3035; border-color:#4cb6ad; }
    QPushButton:checked { color:#e8fffb; background:#0c3a34; border-color:#69efc5; font-weight:600; }
    QPushButton:focus, QLineEdit:focus, QComboBox:focus { border-color:#4cb6ad; }
    QPushButton[primary="true"]:enabled { color:#05221e; background:#69efc5; border-color:#69efc5; font-weight:600; }
    QPushButton[primary="true"]:enabled:hover { background:#a0f7df; }
    QPushButton#recoveryTurnOff { min-height:20px; max-height:20px; border-color:#17434d; color:#9fc4c4; font:12px 'Segoe UI'; }
    QPushButton#recoveryTurnOff:hover { color:#e8fffb; border-color:#4cb6ad; }
    QPushButton#recoveryTurnOff:focus { border-color:#4cb6ad; }
    QPushButton:disabled { background:#081d22; color:#789da0; border-color:#193941; }
    QComboBox { padding-right:30px; }
    QComboBox::drop-down { subcontrol-origin:padding; subcontrol-position:top right; border:0; width:28px; }
    QComboBox::down-arrow { image:url(:/frontier/chevron-down.png); width:11px; height:7px; }
    QComboBox QAbstractItemView { background:#061b22; color:#e8fffb; border:1px solid #256573;
        selection-background-color:#123a40; selection-color:#e8fffb; outline:0; padding:4px; }
    QLineEdit { padding:0 9px; selection-background-color:#14695f; }
    QTableWidget#recoveryHoles {
        background:#061b22; alternate-background-color:#082129; color:#e8fffb; border:0;
        selection-background-color:#123a40; selection-color:#e8fffb;
    }
    QScrollArea { background:transparent; border:0; }
    QScrollBar:vertical { width:8px; background:#061b22; margin:0; }
    QScrollBar::handle:vertical { border-radius:4px; background:#256573; min-height:24px; }
    QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
)") + sliderStyle();
}

QHBoxLayout* pageHeader()
{
    auto* header = new QHBoxLayout;
    auto* title = label(QStringLiteral("RECOVERY"), 13, true, mint);
    QFont titleFont = title->font();
    titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 1.15);
    title->setFont(titleFont);
    header->addWidget(title);
    header->addSpacing(8);
    header->addWidget(label(QStringLiteral("Extra corpus of this node"), 13, false, dim), 1);
    return header;
}

std::optional<std::uint64_t> unsignedValue(const QLineEdit* edit)
{
    bool ok = false;
    const auto value = edit->text().toULongLong(&ok);
    return ok ? std::optional<std::uint64_t>(value) : std::nullopt;
}

std::optional<std::chrono::sys_days> day(const QLineEdit* edit)
{
    using namespace std::chrono;
    const auto date = QDate::fromString(edit->text(), Qt::ISODate);
    if (!date.isValid() || date.toString(Qt::ISODate) != edit->text()) return {};
    return sys_days{year{date.year()} / month{unsigned(date.month())} / unsigned(date.day())};
}

bool valid(const RecoverySelection& selection)
{
    switch (selection.scope) {
    case RecoveryScope::All: return true;
    case RecoveryScope::Zone: return selection.firstTicket && selection.lastTicket && *selection.firstTicket <= *selection.lastTicket;
    case RecoveryScope::Dates: return selection.firstDate && selection.lastDate && *selection.firstDate <= *selection.lastDate;
    case RecoveryScope::Count: return selection.count && *selection.count > 0;
    case RecoveryScope::Duration: return selection.duration && selection.duration->count() > 0;
    }
    return false;
}

bool mismatch(const std::optional<RecoveryWork>& work)
{
    return work && work->expected && work->calculated && *work->expected != *work->calculated;
}

bool running(const RecoveryState& state)
{
    return state.phase == RecoveryPhase::Running || state.phase == RecoveryPhase::Resumed;
}

class Canvas final : public QWidget {
public:
    using Draw = std::function<void(QPainter&, const QRectF&)>;
    explicit Canvas(Draw draw, QWidget* parent = nullptr) : QWidget(parent), draw_(std::move(draw))
    {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
private:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        draw_(p, QRectF(rect()));
    }
    Draw draw_;
};

struct Bin {
    int present{}, missing{}, unknown{}, selected{}, recovered{};
};

struct HoleRow {
    RecoveryReportKey id;
    QString status;
    QColor shade;
    bool active{};
    QString hundredths;
    QString reportSuffix;
    bool operator==(const HoleRow&) const = default;
};

struct Changes {
    std::array<bool, Cells> opened{}, closed{};
    std::optional<int> firstScan, lastScan;
    RecoveryHundredths newlySaved;
    std::vector<RecoveryTransfer> transfers;
    bool stopped{}, resumed{}, mismatch{}, complete{};
    bool band() const { return firstScan || stopped || resumed || complete
        || std::ranges::any_of(opened, std::identity{}) || std::ranges::any_of(closed, std::identity{}); }
    bool grid() const { return newlySaved.any() || stopped || resumed || mismatch; }
    bool any() const { return !transfers.empty() || band() || grid(); }
};

QIcon holeIcon(const QColor& tone)
{
    QPixmap icon(12, 12);
    icon.fill(Qt::transparent);
    QPainter p(&icon);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(tone, 1.4));
    p.drawRoundedRect(QRectF(2, 2, 8, 8), 1.7, 1.7);
    return QIcon(icon);
}

QPointF centerOfBin(const QRectF& rect, int bin)
{
    return {rect.left() + (bin / Rows + .5) * rect.width() / Columns,
            rect.top() + (bin % Rows + .5) * rect.height() / Rows};
}

void fingerprint(QLabel* out, const std::optional<std::string>& value)
{
    const auto full = value ? text(*value) : unknown;
    out->setText(full.size() > 24 ? full.left(12) + u'…' + full.right(10) : full);
    out->setToolTip(full.size() > 24 ? full : QString{});
    out->setAccessibleDescription(full);
}

} // namespace

struct RecoveryView::Display {
    RecoveryView* view;
    Actions actions;
    RecoveryState state;
    bool asked = false;
    RecoverySelection selection;
    RecoveryPlan plan;
    bool hasReading{};
    std::array<Bin, Cells> bins{};
    mutable QPixmap bandTiles;
    mutable QColor bandTileColor;
    std::array<int, Cells> beforeSelection{};
    std::optional<std::pair<int, int>> zone, beforeZone;
    std::unordered_map<RecoveryReportKey, std::size_t, ReportHash> index;
    std::unordered_map<RecoveryTicketId, unsigned> numberUses;
    std::unordered_set<RecoveryReportKey, ReportHash> recovered; // lists that came back while this screen was open
    std::vector<HoleRow> holes;
    std::unordered_map<RecoveryReportKey, std::size_t, ReportHash> holeIndex;
    std::array<QIcon, 4> holeIcons{holeIcon(amber), holeIcon(blue), holeIcon(mint), holeIcon(rust)};
    std::optional<std::uint64_t> lastTransfer;
    std::uint64_t here{};
    bool allCompared{};
    Changes changes;
    motion::Motion dashboard;
    motion::Motion choosing;
    std::array<QString, 3> figures{unknown, unknown, unknown}, beforeFigures{figures};
    std::array<QPushButton*, 5> choices{};
    std::optional<std::pair<RecoveryScope, RecoveryScope>> scopeChange;
    std::unordered_map<std::string, QWidget*> peerMarks;

    QLabel *coverage{}, *total{}, *summary{}, *missing{}, *speed{}, *space{}, *holeCount{};
    QLabel *workTitle{}, *saved{}, *workEmpty{}, *expected{}, *calculated{}, *workNote{};
    QWidget *workDetails{}, *peerList{};
    QVBoxLayout* peers{};
    ExplorerTable* holesTable{};
    QStackedWidget *holeStack{}, *inputs{};
    QStackedLayout* workStack{};
    Canvas *band{}, *grid{}, *stages{}, *overlay{}, *previewBand{}, *estimates{}, *noHoles{};
    QPushButton *refresh{}, *start{}, *stop{}, *newStart{};
    LoadingOutline* loading{};
    QLineEdit *zoneFirst{}, *zoneLast{}, *dateFirst{}, *dateLast{}, *count{}, *duration{};
    QComboBox* device{};
    QSlider* durationSlider{};

    Display(RecoveryView* owner, Actions callbacks);
    ~Display() { delete loading; }
    void setState(RecoveryState next);
    void prepareTickets(const RecoveryState& previous, Changes& next);
    QString cardName(const std::string& id) const;
    void showFacts();
    void showHoles();
    void updateWorkRows(const std::optional<RecoveryWork>& previous);
    HoleRow holeRow(const RecoveryTicket& ticket) const;
    void writeHole(std::size_t row, const HoleRow& value);
    void showPeers();
    void showWork();
    void readSelection(RecoveryScope scope);
    void showDevices();
    void showPlan(bool animate, std::optional<RecoveryScope> oldScope = {});
    void updateActions();
    void repaintDashboard();
    void paintBandTiles(QPainter& p, const QRectF& rect, const QColor& green) const;
    void drawBand(QPainter& p, const QRectF& rect) const;
    void drawGrid(QPainter& p, const QRectF& rect) const;
    void drawStages(QPainter& p, const QRectF& rect) const;
    void drawOverlay(QPainter& p);
    void drawPreview(QPainter& p, const QRectF& rect) const;
    void drawEstimates(QPainter& p, const QRectF& rect) const;
    void drawComplete(QPainter& p, const QRectF& rect) const;
    std::optional<int> binFor(const RecoveryReportKey& id) const;
    std::optional<QPointF> peerPoint(const std::string& id) const;
    QRectF ribbon(QRectF rect) const { return {rect.left(), rect.top() + 4, rect.width(), 64}; }
    QPointF atBand(int cell) const { return band->mapTo(view, QPoint{}) + centerOfBin(ribbon(band->rect()), cell); }
};

RecoveryView::Display::Display(RecoveryView* owner, Actions callbacks)
    : view(owner), actions(std::move(callbacks)), dashboard(view), choosing(view)
{
    view->setObjectName("pgn-recovery");
    view->setAccessibleName(QStringLiteral("Recovery"));
    view->setMinimumWidth(950);
    view->setFont(type(13));
    view->setStyleSheet(recoveryStyle());

    auto* layout = new QVBoxLayout(view);
    layout->setContentsMargins(20, 9, 20, 11);
    layout->setSpacing(5);

    auto* header = pageHeader();
    auto* off = button(QStringLiteral("Turn off"), "recoveryTurnOff");
    off->setVisible(bool(actions.turnOff));
    QObject::connect(off, &QPushButton::clicked, view, [this] { actions.turnOff(); });
    header->addWidget(off);
    refresh = button(QStringLiteral("Refresh"), "recoveryRefresh");
    dressRefreshButton(refresh);
    header->addWidget(refresh);
    layout->addLayout(header);
    loading = new LoadingOutline(refresh, [this] { return text(state.refreshStep); });
    QObject::connect(refresh, &QPushButton::clicked, view, [this] { if (actions.refresh) actions.refresh(); });

    auto* hero = new QHBoxLayout;
    hero->setSpacing(10);
    coverage = label(unknown, 34, true, ink, true);
    coverage->setObjectName("recoveryCoverage");
    coverage->setMinimumHeight(49);
    total = label({}, 15, false, dim);
    hero->addWidget(coverage, 0, Qt::AlignBottom);
    hero->addWidget(total, 0, Qt::AlignVCenter);
    hero->addStretch();
    const auto fact = [hero](const QString& name, const char* id) {
        auto* stack = new QVBoxLayout;
        stack->setSpacing(3);
        stack->addWidget(label(name, 12, false, dim));
        auto* value = label(unknown, 15, true);
        value->setMinimumWidth(134);
        value->setObjectName(id);
        stack->addWidget(value);
        hero->addLayout(stack);
        hero->addSpacing(16);
        return value;
    };
    missing = fact(QStringLiteral("Missing"), "recoveryMissing");
    speed = fact(QStringLiteral("Measured speed"), "recoverySpeed");
    space = fact(QStringLiteral("Free space"), "recoveryFreeSpace");
    layout->addLayout(hero);

    summary = label({}, 14, true);
    summary->setObjectName("recoveryStatus");
    summary->setMinimumHeight(22);
    layout->addWidget(summary);
    band = new Canvas([this](auto& p, auto rect) { drawBand(p, rect); });
    band->setFixedHeight(100);
    band->setAccessibleName(QStringLiteral("Chain coverage"));
    layout->addWidget(band);

    auto* cards = new QHBoxLayout;
    cards->setSpacing(16);
    auto* holeCard = card("recoveryHoleCard");
    auto* holeLayout = new QVBoxLayout(holeCard);
    holeLayout->setContentsMargins(12, 9, 12, 10);
    auto* holeHeader = new QHBoxLayout;
    holeHeader->addWidget(label(QStringLiteral("Missing lists"), 14, true));
    holeCount = label(unknown, 14, true, amber, true);
    holeHeader->addWidget(holeCount, 0, Qt::AlignRight);
    holeLayout->addLayout(holeHeader);
    holesTable = new ExplorerTable("recoveryHoles", {QStringLiteral("Ticket"), QStringLiteral("Status")}, 27);
    holesTable->setAccessibleName(QStringLiteral("Missing lists"));
    holesTable->horizontalHeader()->hide();
    holesTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    holesTable->setColumnWidth(0, 118);
    holesTable->setIconSize(QSize(12, 12));
    holesTable->setMinimumHeight(9 * 27);
    holesTable->setVerticalScrollMode(QAbstractItemView::ScrollPerItem);
    holesTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    holeStack = new QStackedWidget;
    holeStack->addWidget(holesTable);
    noHoles = new Canvas([this](auto& p, auto rect) { drawComplete(p, rect); });
    noHoles->setAccessibleName(QStringLiteral("No hole left"));
    holeStack->addWidget(noHoles);
    holeLayout->addWidget(holeStack, 1);
    cards->addWidget(holeCard, 340);

    auto* workCard = card("recoveryWorkCard");
    auto* workLayout = new QVBoxLayout(workCard);
    workLayout->setContentsMargins(15, 9, 15, 10);
    workLayout->setSpacing(5);
    auto* workHeader = new QHBoxLayout;
    workTitle = label(QStringLiteral("Rebuilding"), 14, true);
    saved = label({}, 13, true, mint, true);
    saved->setObjectName("recoverySaved");
    workHeader->addWidget(workTitle, 1);
    workHeader->addWidget(saved);
    workLayout->addLayout(workHeader);
    workStack = new QStackedLayout;
    workEmpty = label({}, 14, false, quiet);
    workEmpty->setAlignment(Qt::AlignCenter);
    workEmpty->setWordWrap(true);
    workStack->addWidget(workEmpty);
    workDetails = new QWidget;
    auto* workBody = new QVBoxLayout(workDetails);
    workBody->setContentsMargins(0, 2, 0, 0);
    workBody->setSpacing(3);
    auto* chart = new QHBoxLayout;
    chart->setSpacing(11);
    grid = new Canvas([this](auto& p, auto rect) { drawGrid(p, rect); });
    grid->setFixedSize(180, 180);
    chart->addWidget(grid);
    stages = new Canvas([this](auto& p, auto rect) { drawStages(p, rect); });
    stages->setFixedHeight(180);
    stages->setMinimumWidth(142);
    chart->addWidget(stages, 1);
    workBody->addLayout(chart);
    auto* hashes = new QGridLayout;
    hashes->setHorizontalSpacing(8);
    hashes->setVerticalSpacing(2);
    hashes->addWidget(label(QStringLiteral("On the chain"), 12, false, dim), 0, 0);
    hashes->addWidget(label(QStringLiteral("Computed"), 12, false, dim), 1, 0);
    expected = label(unknown, 13, false, ink, true);
    expected->setObjectName("recoveryExpected");
    calculated = label(unknown, 13, true, ink, true);
    calculated->setObjectName("recoveryCalculated");
    hashes->addWidget(expected, 0, 1);
    hashes->addWidget(calculated, 1, 1);
    hashes->setColumnStretch(1, 1);
    workBody->addLayout(hashes);
    workNote = label({}, 12, true, dim);
    workNote->setObjectName("recoveryWorkNote");
    workBody->addWidget(workNote);
    workBody->addStretch();
    workStack->addWidget(workDetails);
    workLayout->addLayout(workStack);
    cards->addWidget(workCard, 364);

    auto* peerCard = card("recoveryPeerCard");
    auto* peerLayout = new QVBoxLayout(peerCard);
    peerLayout->setContentsMargins(15, 9, 15, 10);
    peerLayout->addWidget(label(QStringLiteral("Other extra-corpus nodes"), 14, true));
    auto* peerScroll = new QScrollArea;
    peerScroll->setWidgetResizable(true);
    peerScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    peerList = new QWidget;
    peers = new QVBoxLayout(peerList);
    peers->setContentsMargins(0, 1, 4, 0);
    peers->setSpacing(8);
    peerScroll->setWidget(peerList);
    peerLayout->addWidget(peerScroll, 1);
    cards->addWidget(peerCard, 380);
    for (auto* tile : {holeCard, workCard, peerCard}) tile->setMinimumHeight(296);
    layout->addLayout(cards, 1);
    layout->addSpacing(9);

    auto* planCard = card("recoveryPlan");
    auto* planLayout = new QVBoxLayout(planCard);
    planLayout->setContentsMargins(15, 9, 15, 8);
    planLayout->setSpacing(4);
    auto* planHeader = new QHBoxLayout;
    planHeader->addWidget(label(QStringLiteral("What to rebuild"), 14, true), 1);
    stop = button(QStringLiteral("Pause"), "recoveryStop");
    start = button(QStringLiteral("Start"), "recoveryStart");
    start->setProperty("primary", true);
    stop->setMinimumWidth(124);
    start->setMinimumWidth(124);
    device = new QComboBox;
    device->setObjectName("recoveryDevice");
    device->setAccessibleName(QStringLiteral("GPU for Recovery"));
    device->hide();
    planHeader->addWidget(device);
    planHeader->addSpacing(6);
    planHeader->addWidget(stop);
    newStart = button(QStringLiteral("Start selected plan"), "recoveryNewStart");
    newStart->hide();
    planHeader->addWidget(newStart);
    planHeader->addWidget(start);
    planLayout->addLayout(planHeader);
    QObject::connect(start, &QPushButton::clicked, view, [this] {
        asked = true;  // one request until the next state answers it
        start->setEnabled(false);
        if (state.phase == RecoveryPhase::Stopped) {
            if (actions.resume) actions.resume();
        } else if (actions.start) {
            const auto requested = selection;
            actions.start(requested);
        }
    });
    QObject::connect(stop, &QPushButton::clicked, view, [this] { if (actions.stop) actions.stop(); });
    QObject::connect(newStart, &QPushButton::clicked, view, [this] {
        const auto requested = selection;
        if (actions.start) actions.start(requested);
    });

    auto* options = new QHBoxLayout;
    auto* modes = new QButtonGroup(view);
    const std::array modeNames{QStringLiteral("Recover all"), QStringLiteral("One zone"),
        QStringLiteral("Dates"), QStringLiteral("Count"), QStringLiteral("Duration")};
    const std::array modeIds{"recoveryAll", "recoveryZone", "recoveryDates", "recoveryCount", "recoveryDuration"};
    for (int i = 0; i < int(modeNames.size()); ++i) {
        auto* choice = button(modeNames[i], modeIds[i]);
        choices[i] = choice;
        choice->setCheckable(true);
        choice->setFixedWidth(QFontMetrics(type(13, true)).horizontalAdvance(modeNames[i]) + 28); // the chosen one is bold: nothing moves
        modes->addButton(choice, i);
        options->addWidget(choice);
    }
    modes->button(0)->setChecked(true);
    options->addSpacing(10);
    inputs = new QStackedWidget;
    inputs->setFixedHeight(32);
    inputs->addWidget(new QWidget);
    const auto inputRow = [this](std::initializer_list<QWidget*> controls) {
        auto* page = new QWidget;
        auto* row = new QHBoxLayout(page);
        row->setContentsMargins(0, 0, 0, 0);
        for (auto* control : controls) row->addWidget(control);
        inputs->addWidget(page);
    };
    zoneFirst = field(QStringLiteral("First ticket"), "recoveryFirstTicket");
    zoneLast = field(QStringLiteral("Last ticket"), "recoveryLastTicket");
    inputRow({zoneFirst, label(QStringLiteral("to"), 12, false, dim), zoneLast});
    dateFirst = field(QStringLiteral("YYYY-MM-DD"), "recoveryFirstDate", true);
    dateFirst->setAccessibleName(QStringLiteral("First date"));
    dateLast = field(QStringLiteral("YYYY-MM-DD"), "recoveryLastDate", true);
    dateLast->setAccessibleName(QStringLiteral("Last date"));
    inputRow({dateFirst, label(QStringLiteral("to"), 12, false, dim), dateLast});
    count = field(QStringLiteral("Number of lists"), "recoveryCountValue");
    inputRow({count});
    durationSlider = new QSlider(Qt::Horizontal);
    durationSlider->setObjectName("recoveryDurationSlider");
    durationSlider->setAccessibleName(QStringLiteral("Duration in minutes"));
    durationSlider->setMinimumWidth(90);
    duration = field(QStringLiteral("Minutes"), "recoveryDurationValue");
    duration->setFixedWidth(76);
    inputRow({durationSlider, duration, label(QStringLiteral("min"), 12, false, dim)});
    options->addWidget(inputs, 1);
    planLayout->addLayout(options);
    QObject::connect(device, &QComboBox::currentIndexChanged, view, [this] {
        selection.device = device->currentData().toString().toStdString();
        showPlan(true);
    });
    QObject::connect(modes, &QButtonGroup::idClicked, view, [this](int id) { readSelection(RecoveryScope(id)); });
    for (auto* edit : {zoneFirst, zoneLast, dateFirst, dateLast, count, duration})
        QObject::connect(edit, &QLineEdit::textChanged, view, [this] { readSelection(selection.scope); });
    QObject::connect(durationSlider, &QSlider::valueChanged, view, [this](int value) {
        duration->setText(value > 0 ? QString::number(value) : QString{});
    });

    previewBand = new Canvas([this](auto& p, auto rect) { drawPreview(p, rect); });
    previewBand->setFixedHeight(36);
    previewBand->setAccessibleName(QStringLiteral("Selected holes"));
    planLayout->addWidget(previewBand);
    estimates = new Canvas([this](auto& p, auto rect) { drawEstimates(p, rect); });
    estimates->setObjectName("recoveryEstimate");
    estimates->setFixedHeight(48);
    planLayout->addWidget(estimates);
    layout->addWidget(planCard);

    overlay = new Canvas([this](auto& p, auto) { drawOverlay(p); }, view);
    overlay->setAttribute(Qt::WA_TransparentForMouseEvents);
    overlay->setAttribute(Qt::WA_NoSystemBackground);
    overlay->setGeometry(view->rect());
    overlay->raise();
    dashboard.onStep = [this] { repaintDashboard(); };
    choosing.onStep = [this] {
        previewBand->update();
        estimates->update();
        if (scopeChange) {
            const auto first = choices[int(scopeChange->first)];
            const auto last = choices[int(scopeChange->second)];
            const QRect firstRect(first->mapTo(view, QPoint{}), first->size());
            const QRect lastRect(last->mapTo(view, QPoint{}), last->size());
            overlay->update(firstRect.united(lastRect).adjusted(-2, -2, 2, 2));
        }
    };
    showFacts();
    showHoles();
    showPeers();
    showWork();
    showPlan(false);
}

std::optional<int> RecoveryView::Display::binFor(const RecoveryReportKey& id) const
{
    const auto at = index.find(id);
    if (at == index.end()) return {};
    return int(at->second * Cells / index.size());
}

std::optional<QPointF> RecoveryView::Display::peerPoint(const std::string& id) const
{
    const auto peer = peerMarks.find(id);
    if (peer == peerMarks.end() || peer->second->visibleRegion().isEmpty()) return {};
    return peer->second->mapTo(view, peer->second->rect().center());
}

void RecoveryView::Display::prepareTickets(const RecoveryState& previous, Changes& next)
{
    bins = {};
    bandTiles = {};
    here = 0;
    numberUses.clear();
    allCompared = state.tickets.has_value();
    std::unordered_map<RecoveryReportKey, std::size_t, ReportHash> current;
    if (state.tickets) {
        const auto size = state.tickets->size();
        current.reserve(size);
        for (std::size_t i = 0; i < size; ++i) {
            const auto& ticket = (*state.tickets)[i];
            ++numberUses[ticket.id.number];
            current.emplace(ticket.id, i);
            const int cell = int(i * Cells / size);
            auto& bin = bins[cell];
            if (!ticket.local) { ++bin.unknown; allCompared = false; }
            else if (*ticket.local) { ++bin.present; ++here; }
            else ++bin.missing;

            if (!hasReading || !ticket.local) continue;
            const auto oldIndex = index.find(ticket.id);
            const auto was = oldIndex != index.end() ? (*previous.tickets)[oldIndex->second].local : std::nullopt;
            if (!was) {
                if (!next.firstScan) next.firstScan = cell;
                next.lastScan = cell;
                if (!*ticket.local) next.opened[cell] = true;
            } else if (*was != *ticket.local) {
                next.closed[cell] |= *ticket.local;
                if (*ticket.local) recovered.insert(ticket.id);
                else recovered.erase(ticket.id);
                next.opened[cell] |= !*ticket.local;
            }
        }
    }
    for (const auto& id : recovered)
        if (const auto at = current.find(id); at != current.end()) ++bins[at->second * Cells / current.size()].recovered;
    index = std::move(current);
}

void RecoveryView::Display::setState(RecoveryState next)
{
    asked = false;
    if (hasReading && state == next) {
        showPlan(false);
        return;
    }
    auto previous = std::exchange(state, std::move(next));
    const bool ticketsChanged = previous.tickets != state.tickets;
    const bool phaseChanged = previous.phase != state.phase;
    const bool workChanged = previous.work != state.work || phaseChanged;
    const bool issueChanged = mismatch(previous.work) != mismatch(state.work);
    const bool markChanged = phaseChanged || issueChanged || previous.work.has_value() != state.work.has_value()
        || (previous.work && state.work && previous.work->ticket != state.work->ticket);
    const bool peersChanged = previous.peers != state.peers;
    const bool rateChanged = previous.measuredHundredthTime != state.measuredHundredthTime;
    const bool cardsChanged = previous.devices != state.devices || previous.deviceAdmissionKnown != state.deviceAdmissionKnown
        || previous.activeDevice != state.activeDevice || previous.devicesRead != state.devicesRead
        || previous.stoppingCard != state.stoppingCard || previous.cardNote != state.cardNote;
    if (cardsChanged || phaseChanged) showDevices();
    Changes event;
    if (ticketsChanged) {
        choosing.finish();
        prepareTickets(previous, event);
    }
    if (hasReading) {
        const bool sameWork = state.work && previous.work && state.work->ticket == previous.work->ticket;
        if (state.work)
            event.newlySaved = savedCells(*state.work) & ~(sameWork ? savedCells(*previous.work) : RecoveryHundredths{});
        event.stopped = state.phase == RecoveryPhase::Stopped && previous.phase != state.phase;
        event.resumed = (state.phase == RecoveryPhase::Resumed && previous.phase != state.phase)
            || (previous.phase == RecoveryPhase::Stopped && running(state));
        event.mismatch = mismatch(state.work) && (!sameWork || !mismatch(previous.work)
            || state.work->calculated != previous.work->calculated || state.work->expected != previous.work->expected);
        const bool complete = allCompared && state.tickets && here == state.tickets->size();
        const bool wasComplete = previous.tickets && std::ranges::all_of(*previous.tickets,
            [](const auto& ticket) { return ticket.local == true; });
        event.complete = complete && (!wasComplete || (state.phase == RecoveryPhase::Complete && previous.phase != state.phase));
        for (const auto& transfer : state.transfers) {
            if (event.transfers.size() == MaxTrails) break;
            if ((!lastTransfer || transfer.serial > *lastTransfer) && binFor(transfer.ticket))
                event.transfers.push_back(transfer);
        }
    }
    for (const auto& transfer : state.transfers)
        if (!lastTransfer || transfer.serial > *lastTransfer) lastTransfer = transfer.serial;
    hasReading = true;

    if (ticketsChanged || markChanged || peersChanged || rateChanged
        || previous.devices != state.devices || previous.activeDevice != state.activeDevice
        || previous.freeBytes != state.freeBytes || previous.refreshStep != state.refreshStep
        || previous.stoppingCard != state.stoppingCard || previous.ownLists != state.ownLists || previous.status != state.status || previous.workStatus != state.workStatus) showFacts();
    if (ticketsChanged) showHoles();
    else if (workChanged) updateWorkRows(previous.work);
    if (peersChanged
        || (ticketsChanged && (!previous.tickets || !state.tickets || previous.tickets->size() != state.tickets->size())))
        showPeers();
    if (ticketsChanged || workChanged || rateChanged || cardsChanged) showWork(); // its text names the cards
    showPlan(false);
    loading->observe();
    if (ticketsChanged || markChanged) band->update();
    if (ticketsChanged || markChanged || peersChanged) overlay->update();

    if (event.any()) {
        dashboard.finish();
        changes = std::move(event);
        dashboard.play(DashboardMs, QEasingCurve::Linear);
    }
}

QString RecoveryView::Display::cardName(const std::string& id) const
{
    const auto known = std::ranges::find(state.devices, id, &RecoveryDevice::id);
    const auto* card = known != state.devices.end() ? &*known : id.empty() && state.devices.size() == 1 ? &state.devices.front() : nullptr;
    return card && !card->name.empty() ? app::shortCardName(text(card->name)) : QStringLiteral("card");
}

void RecoveryView::Display::showFacts()
{
    coverage->setText(allCompared ? number(here) : unknown);
    total->setText(QStringLiteral("of %1 lists").arg(state.tickets ? number(state.tickets->size()) : unknown));
    missing->setText(allCompared ? number(state.tickets->size() - here) : unknown);
    holeCount->setText(missing->text());
    const bool complete = allCompared && here == state.tickets->size();
    color(coverage, complete ? mint : ink);
    color(missing, complete ? mint : allCompared ? amber : ink);
    color(holeCount, complete ? mint : allCompared ? amber : dim);
    const auto rate = state.measuredHundredthTime;
    speed->setText(rate && rate->count() > 0 ? QStringLiteral("%1 each").arg(wallTime(double(rate->count()))) : unknown);
    speed->setAccessibleDescription(rate && rate->count() > 0
        ? QStringLiteral("%1 per hundredth").arg(wallTime(double(rate->count()))) : unknown);
    space->setText(bytes(state.freeBytes));

    auto message = QStringLiteral("Compare the chain with your lists.");
    auto tone = dim;
    if (!state.status.empty()) {
        message = text(state.status);
        tone = amber;
    } else if (mismatch(state.work)) {
        message = QStringLiteral("Fingerprint differs.");
        tone = rust;
    } else if (!state.stoppingCard.empty()) {
        message = QStringLiteral("Taking %1 from mining.").arg(text(state.stoppingCard));
        tone = blue;
    } else if (!state.workStatus.empty()) {
        message = text(state.workStatus);
        tone = amber;
    } else if (state.phase == RecoveryPhase::Stopped) {
        message = QStringLiteral("Recovery is paused. Finished work is kept.");
        tone = amber;
    } else if (running(state) && !state.work) {
        // The lists other computers have come first: the card has nothing to compute yet (seen 31 Dec 2026).
        message = QStringLiteral("Receiving the lists other computers have. This %1 then rebuilds the rest.").arg(cardName(state.activeDevice));
        tone = blue;
    } else if (state.phase == RecoveryPhase::Resumed) {
        message = QStringLiteral("Recovery resumed.");
        tone = mint;
    } else if (running(state)) {
        message = QStringLiteral("Rebuilding on this %1.").arg(cardName(state.activeDevice));
        tone = mint;
    } else if (complete) {
        message = QStringLiteral("Every list is here.");
        tone = mint;
    } else if (state.phase == RecoveryPhase::Complete) {
        message = QStringLiteral("Selected work complete.");
        tone = mint;
    } else if (state.ownLists) {
        message = QStringLiteral("Reading your miner's lists: %1 left.").arg(number(state.ownLists));
        tone = blue;
    } else if (state.peers && std::ranges::any_of(*state.peers, [](const auto& peer) { return peer.incoming.has_value(); })) {
        message = QStringLiteral("Receiving lists.");
        tone = blue;
    } else if (allCompared) {
        const auto count = state.tickets->size() - here;
        message = count == 1 ? QStringLiteral("1 list is missing.") : QStringLiteral("%1 lists are missing.").arg(number(count));
        tone = amber;
    } else if (!state.refreshStep.empty()) {
        message = text(state.refreshStep) + u'…';
    } else if (state.tickets) {
        message = QStringLiteral("Local coverage is still unknown.");
    }
    summary->setText(message);
    color(summary, tone);
}

HoleRow RecoveryView::Display::holeRow(const RecoveryTicket& ticket) const
{
    HoleRow row{ticket.id, unknown, dim, false};
    if (numberUses.at(ticket.id.number) > 1 && !ticket.id.report.empty()) {
        const auto report = text(ticket.id.report);
        const auto closing = report.lastIndexOf(u'"');
        const auto opening = closing > 0 ? report.lastIndexOf(u'"', closing - 1) : -1;
        const auto fingerprint = opening >= 0 ? report.mid(opening + 1, closing - opening - 1) : report;
        row.reportSuffix = QStringLiteral(" · ") + fingerprint.left(8);
    }
    if (ticket.verified && (ticket.verified->any() || ticket.conflicts.any() || ticket.unavailable.any())) {
        const auto remaining = ~(*ticket.verified | ticket.conflicts | ticket.unavailable);
        QStringList details;
        if (remaining.any()) details += QStringLiteral("Missing %1").arg(hundredthRanges(remaining));
        if (ticket.conflicts.any()) details += QStringLiteral("Fingerprint differs at %1").arg(hundredthRanges(ticket.conflicts));
        if (ticket.unavailable.any()) details += QStringLiteral("Verification unavailable at %1").arg(hundredthRanges(ticket.unavailable));
        row.hundredths = details.join(u'\n');
    }
    if (state.work && state.work->ticket == ticket.id) {
        row.active = true;
        row.status = !state.work->status.empty() ? text(state.work->status)
            : mismatch(state.work) ? QStringLiteral("Fingerprint differs")
            : state.phase == RecoveryPhase::Stopped ? QStringLiteral("Paused")
            : state.work->saved ? QStringLiteral("%1 of 100").arg(*state.work->saved) : unknown;
        row.shade = mismatch(state.work) ? rust : state.phase == RecoveryPhase::Stopped ? amber : mint;
    } else if (ticket.conflicts.any()) {
        row.status = QStringLiteral("Fingerprint differs");
        row.shade = rust;
    } else if (ticket.unavailable.any()) {
        row.status = QStringLiteral("Verification unavailable");
        row.shade = amber;
    } else if (ticket.source == RecoverySource::Receiving) {
        row.status = QStringLiteral("Arriving");
        row.shade = blue;
    } else if (ticket.source == RecoverySource::Requested) {
        row.status = QStringLiteral("Requested");
        row.shade = dim;
    } else if (ticket.source == RecoverySource::Available) {
        row.status = ticket.sourceName.empty() ? QStringLiteral("Source available") : text(ticket.sourceName);
        row.shade = blue;
    } else if (ticket.verified && ticket.verified->any()) {
        row.status = QStringLiteral("%1 of 100").arg(number(ticket.verified->count()));
        row.shade = mint;
    } else if (ticket.source == RecoverySource::NoKnownSource) {
        row.status = QStringLiteral("No known source");
        row.shade = amber;
    }
    return row;
}

void RecoveryView::Display::writeHole(std::size_t row, const HoleRow& value)
{
    static const auto idFont = type(13, false, true);
    auto* id = holesTable->cell(int(row), 0, ticketName(value.id.number) + value.reportSuffix);
    id->setFont(idFont);
    id->setToolTip(reportName(value.id));
    const auto& iconTone = value.shade;
    id->setIcon(holeIcons[iconTone == rust ? 3 : iconTone == mint ? 2 : iconTone == blue ? 1 : 0]);
    auto* status = holesTable->cell(int(row), 1, value.status, true);
    status->setToolTip(value.hundredths.isEmpty() ? value.status : value.hundredths);
    status->setForeground(value.shade);
    const auto fill = value.active ? QBrush(motion::between(panel, value.shade, .13)) : QBrush{};
    id->setBackground(fill);
    status->setBackground(fill);
}

void RecoveryView::Display::updateWorkRows(const std::optional<RecoveryWork>& previous)
{
    const auto update = [this](const std::optional<RecoveryWork>& work) {
        if (!work) return;
        const auto row = holeIndex.find(work->ticket);
        if (row == holeIndex.end()) return;
        auto current = holeRow((*state.tickets)[index.at(work->ticket)]);
        if (holes[row->second] == current) return;
        writeHole(row->second, current);
        holes[row->second] = std::move(current);
    };
    update(previous);
    if (!previous || !state.work || previous->ticket != state.work->ticket) update(state.work);
}

void RecoveryView::Display::showHoles()
{
    std::vector<HoleRow> next;
    if (state.tickets) {
        next.reserve(state.tickets->size() - here);
        for (const auto& ticket : *state.tickets) {
            if (ticket.local == false) next.push_back(holeRow(ticket));
        }
    }
    const bool complete = allCompared && here == state.tickets->size();
    holeStack->setCurrentWidget(complete ? static_cast<QWidget*>(noHoles) : holesTable);
    holesTable->setEmptyText(state.tickets ? QStringLiteral("No holes found yet.") : QStringLiteral("Not compared yet."));
    if (next == holes) return;

    // Keep existing cells (and the reader's scroll position) for single insertions and closures.
    const auto common = std::min(next.size(), holes.size());
    std::size_t first = 0;
    while (first < common && next[first] == holes[first]) ++first;
    holesTable->setUpdatesEnabled(false);
    auto end = next.size();
    if (next.size() + 1 == holes.size() && std::equal(next.begin() + first, next.end(), holes.begin() + first + 1)) {
        holesTable->removeRow(int(first));
        end = first;
    } else if (holes.size() + 1 == next.size() && std::equal(holes.begin() + first, holes.end(), next.begin() + first + 1)) {
        holesTable->insertRow(int(first));
        end = first + 1;
    } else {
        holesTable->setRowCount(int(next.size()));
    }
    const auto writeChangedRows = [&] {
        for (auto i = first; i < end; ++i) {
            if (next.size() == holes.size() && next[i] == holes[i]) continue;
            writeHole(i, next[i]);
        }
    };
    if (end - first > 256) {
        auto* model = holesTable->model();
        {
            const QSignalBlocker block(model);
            writeChangedRows();
        }
        emit model->dataChanged(model->index(int(first), 0), model->index(int(end - 1), 1));
    } else {
        writeChangedRows();
    }
    holesTable->setUpdatesEnabled(true);
    holes = std::move(next);
    holeIndex.clear();
    holeIndex.reserve(holes.size());
    for (std::size_t i = 0; i < holes.size(); ++i) holeIndex.emplace(holes[i].id, i);
}

void RecoveryView::Display::showPeers()
{
    peerMarks.clear();
    while (auto* item = peers->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    if (!state.peers || state.peers->empty()) {
        auto* empty = label(state.peers ? QStringLiteral("No other node keeps the extra corpus right now.") : unknown, 14, false, quiet);
        empty->setAlignment(Qt::AlignCenter);
        empty->setWordWrap(true);
        peers->addWidget(empty, 1);
        return;
    }
    const std::array tones{blue, QColor("#f29cc2"), QColor("#ffd46b"), mint};
    for (std::size_t i = 0; i < state.peers->size(); ++i) {
        const auto& peer = (*state.peers)[i];
        const auto tone = tones[i % tones.size()];
        const auto name = text(peer.name.empty() ? peer.id : peer.name);
        auto* block = new QWidget;
        block->setMinimumHeight(67);
        block->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        auto* row = new QHBoxLayout(block);
        row->setContentsMargins(0, 3, 0, 5);
        row->setSpacing(10);
        auto* mark = label(name.isEmpty() ? unknown : name.left(1).toUpper(), 13, true, tone);
        mark->setStyleSheet(QStringLiteral("background:%1; border:1px solid %2; color:%2; border-radius:14px;")
                            .arg(motion::between(panel, tone, .22).name(), tone.name()));
        mark->setFixedSize(28, 28);
        mark->setAlignment(Qt::AlignCenter);
        row->addWidget(mark, 0, Qt::AlignTop);
        peerMarks.emplace(peer.id, mark);
        auto* details = new QVBoxLayout;
        details->setSpacing(5);
        auto* headline = new QHBoxLayout;
        auto* peerName = label(name.isEmpty() ? unknown : name, 13, true);
        peerName->setWordWrap(true);
        headline->addWidget(peerName, 1);
        QString countText = number(peer.lists);
        if (peer.lists)
            countText = state.tickets && *peer.lists <= state.tickets->size()
                ? QStringLiteral("%1 of %2").arg(countText, number(state.tickets->size()))
                : QStringLiteral("%1 lists").arg(countText);
        headline->addWidget(label(countText, 12, false, dim, true), 0, Qt::AlignTop);
        details->addLayout(headline);
        if (peer.lists && state.tickets && !state.tickets->empty() && *peer.lists <= state.tickets->size()) {
            const auto ratio = double(*peer.lists) / double(state.tickets->size());
            auto* meter = new Canvas([ratio, tone](QPainter& p, const QRectF& rect) {
                p.setPen(Qt::NoPen);
                p.setBrush(border);
                p.drawRoundedRect(rect, 2.5, 2.5);
                p.setBrush(ratio == 1 ? mint : tone);
                p.drawRoundedRect(QRectF(0, 0, rect.width() * ratio, rect.height()), 2.5, 2.5);
            });
            meter->setFixedHeight(5);
            details->addWidget(meter);
        }
        QString now = QStringLiteral("connected");
        if (peer.incoming) {
            now = peer.incoming->lists == 1 ? QStringLiteral("sending 1 list") : QStringLiteral("sending %1 lists").arg(number(peer.incoming->lists));
            if (peer.incoming->bytes) now += QStringLiteral(" · ") + bytes(peer.incoming->bytes);
        } else if (peer.lists && state.tickets && !state.tickets->empty() && *peer.lists == state.tickets->size()) {
            now = QStringLiteral("full copy");
        }
        auto* doing = label(now, 12, false, peer.incoming ? tone : quiet);
        doing->setWordWrap(true);
        details->addWidget(doing);
        details->addStretch();
        row->addLayout(details, 1);
        peers->addWidget(block);
    }
    peers->addStretch();
}

void RecoveryView::Display::showWork()
{
    workStack->setCurrentWidget(state.work ? workDetails : workEmpty);
    workTitle->setText(state.work ? QStringLiteral("Rebuilding ticket %1").arg(state.work->ticket.number) : QStringLiteral("Rebuilding"));
    workTitle->setToolTip(state.work ? reportName(state.work->ticket) : QString{});
    saved->setText(state.work && state.work->saved ? QStringLiteral("%1 of 100").arg(*state.work->saved) : unknown);
    color(saved, mismatch(state.work) ? rust : mint);
    if (!state.work) {
        const bool complete = allCompared && here == state.tickets->size();
        workEmpty->setText(complete ? QStringLiteral("Nothing to rebuild.")
            : state.phase == RecoveryPhase::Complete ? QStringLiteral("Plan complete.")
            : running(state) ? QStringLiteral("Your card starts when no other computer has the next list.")
            : !state.stoppingCard.empty() ? QStringLiteral("%1 stops mining and rebuilds the lists.\nThen it mines again by itself.").arg(text(state.stoppingCard))
            : !state.cardNote.empty() ? text(state.cardNote)
            : !state.deviceAdmissionKnown || std::ranges::any_of(state.devices, [](const auto& each) { return each.idle && !each.elsewhere; })
                ? QStringLiteral("Nothing starts before you press Start.")
            : std::ranges::all_of(state.devices, &RecoveryDevice::elsewhere) && !state.devices.empty()
                ? QStringLiteral("Press Start: %1 rebuilds the lists,\nand they arrive here by themselves.").arg(text(state.devices.front().name))
            : !state.devices.empty() ? QStringLiteral("Your card is mining. Press Start: it rebuilds the lists now, then mines again by itself.")
            : !state.devicesRead ? QStringLiteral("Looking for your graphics cards…")
                                 : QStringLiteral("No supported graphics card in this computer.\nLists that another node has still arrive by themselves."));
        return;
    }
    fingerprint(expected, state.work->expected);
    fingerprint(calculated, state.work->calculated);
    color(calculated, mismatch(state.work) ? rust : state.work->calculated && state.work->expected ? mint : ink);
    QString note;
    auto tone = dim;
    if (!state.work->status.empty()) {
        note = text(state.work->status);
        tone = amber;
    } else if (mismatch(state.work)) {
        tone = rust;
    } else if (state.phase == RecoveryPhase::Stopped || state.phase == RecoveryPhase::Resumed) {
        if (state.work->saved) note = QStringLiteral("%1 hundredths saved").arg(*state.work->saved);
        if (state.phase == RecoveryPhase::Resumed && state.work->current)
            note += note.isEmpty() ? QStringLiteral("At %1").arg(*state.work->current)
                                  : QStringLiteral(" · continues at %1").arg(*state.work->current);
        tone = state.phase == RecoveryPhase::Stopped ? amber : mint;
    } else if (state.work->current) {
        note = QStringLiteral("Hundredth %1").arg(*state.work->current);
    }
    workNote->setText(note.isEmpty() ? unknown : note);
    color(workNote, tone);
    grid->setAccessibleName(QStringLiteral("Saved hundredths: %1").arg(saved->text()));
    grid->update();
    stages->update();
}

void RecoveryView::Display::readSelection(RecoveryScope scope)
{
    RecoverySelection draft;
    draft.scope = scope;
    draft.device = selection.device;
    switch (scope) {
    case RecoveryScope::All: break;
    case RecoveryScope::Zone:
        draft.firstTicket = unsignedValue(zoneFirst);
        draft.lastTicket = unsignedValue(zoneLast);
        break;
    case RecoveryScope::Dates:
        draft.firstDate = day(dateFirst);
        draft.lastDate = day(dateLast);
        break;
    case RecoveryScope::Count:
        draft.count = unsignedValue(count);
        break;
    case RecoveryScope::Duration: {
        const auto minutes = unsignedValue(duration);
        if (minutes && *minutes <= std::uint64_t(std::numeric_limits<int>::max()))
            draft.duration = std::chrono::minutes(*minutes);
        break;
    }
    }
    inputs->setCurrentIndex(int(scope));
    if (draft == selection) return;
    const auto oldScope = selection.scope;
    selection = draft;
    showPlan(true, oldScope == scope ? std::nullopt : std::optional(oldScope));
}

void RecoveryView::Display::showDevices()
{
    const QSignalBlocker blocker(device);
    device->setVisible(state.deviceAdmissionKnown);
    device->setEnabled(!running(state) && state.stoppingCard.empty());
    device->clear();
    device->addItem(!state.devices.empty() ? QStringLiteral("Any card") : state.devicesRead ? QStringLiteral("No card") : QStringLiteral("Looking for cards…"), QString{});
    for (const auto& candidate : state.devices) {
        const auto id = text(candidate.id);
        auto name = candidate.name.empty() ? id : cardName(candidate.id);
        if (std::ranges::count(state.devices, candidate.name, &RecoveryDevice::name) > 1) name += QStringLiteral(" · ") + id.right(8);
        if (!candidate.idle) name += QStringLiteral(" · mining");
        device->addItem(name, id);
    }
    const auto selected = running(state) ? state.activeDevice : selection.device;
    const auto index = device->findData(text(selected));
    if (index < 0 && !selected.empty()) {
        device->addItem(text(selected) + QStringLiteral(" · unavailable"), text(selected));
        device->setCurrentIndex(device->count() - 1);
    } else {
        device->setCurrentIndex(std::max(0, index));
    }
}

void RecoveryView::Display::showPlan(bool animate, std::optional<RecoveryScope> oldScope)
{
    const auto oldPlan = plan;
    std::array<int, Cells> oldSelected{};
    for (int i = 0; i < Cells; ++i) {
        oldSelected[i] = bins[i].selected;
        bins[i].selected = 0;
    }
    plan = hasReading && actions.preview && valid(selection) ? actions.preview(state, selection) : RecoveryPlan{};
    if (plan.tickets) {
        for (const auto& id : *plan.tickets) {
            const auto at = index.find(id);
            if (at != index.end() && (*state.tickets)[at->second].local == false)
                ++bins[at->second * Cells / index.size()].selected;
        }
    }
    const auto oldZone = zone;
    zone = {};
    if (selection.scope == RecoveryScope::Zone && valid(selection) && state.tickets && !state.tickets->empty()) {
        const auto size = state.tickets->size();
        for (std::size_t i = 0; i < size; ++i) {
            const auto id = (*state.tickets)[i].id.number;
            if (id < *selection.firstTicket || id > *selection.lastTicket) continue;
            const auto bin = int(i * Cells / size);
            if (!zone) zone = {bin, bin};
            zone->second = bin;
        }
    }

    // The slider runs to the measured time for the full plan. The exact field also takes longer durations.
    const auto measured = recoveryHundredthTime(state, selection);
    if (selection.scope == RecoveryScope::Duration) {
        RecoverySelection allSelection;
        allSelection.device = selection.device;
        const auto all = actions.preview ? actions.preview(state, allSelection) : RecoveryPlan{};
        const auto fullMinutes = all.hundredths && measured
            ? std::ceil(double(*all.hundredths) * double(measured->count()) / 60000.) : 0.;
        const auto limit = std::clamp(fullMinutes, 0., double(std::numeric_limits<int>::max()));
        const QSignalBlocker blocker(durationSlider);
        durationSlider->setRange(0, int(limit));
        durationSlider->setEnabled(limit > 0);
        durationSlider->setValue(int(std::min<double>(double(selection.duration.value_or(std::chrono::seconds{}).count()) / 60., limit)));
    }

    const auto oldFigures = figures;
    figures = {plan.tickets ? number(plan.tickets->size()) : unknown,
        estimatedTime(plan.hundredths, measured), bytes(plan.bytes)};
    estimates->setAccessibleName(QStringLiteral("Lists: %1. Time on this card: %2. Space for the lists: %3.")
                                 .arg(figures[0], figures[1], figures[2]));
    updateActions();

    if (animate && (oldScope || oldPlan != plan || oldZone != zone || oldFigures != figures)) {
        choosing.finish();
        scopeChange = oldScope ? std::optional(std::pair{*oldScope, selection.scope}) : std::nullopt;
        beforeSelection = oldSelected;
        beforeZone = oldZone;
        beforeFigures = oldFigures;
        choosing.play(SelectionMs, QEasingCurve::Linear);
    } else if (!animate && (oldPlan != plan || oldZone != zone || oldFigures != figures)) {
        choosing.finish();
    }
    previewBand->update();
    estimates->update();
}

void RecoveryView::Display::updateActions()
{
    refresh->setEnabled(bool(actions.refresh));
    const bool stopped = state.phase == RecoveryPhase::Stopped;
    // A card that mines can be asked too: Start stops its mining at once.
    const bool waiting = !state.stoppingCard.empty();
    const auto usable = [this, waiting](const std::string& id) {
        return !waiting && (!state.deviceAdmissionKnown || std::ranges::any_of(state.devices, [&id](const auto& candidate) {
            return id.empty() || candidate.id == id;
        }));
    };
    // A linked computer rebuilds what it lacks itself: only "Recover all" can be asked there.
    const bool elsewhere = !state.devices.empty() && std::ranges::all_of(state.devices, [this](const auto& each) {
        return each.elsewhere || (!selection.device.empty() && each.id != selection.device);
    });
    for (std::size_t i = 1; i < choices.size(); ++i) choices[i]->setEnabled(!elsewhere);
    const bool canStart = state.canStart && usable(selection.device) && bool(actions.start) && !running(state)
        && (!elsewhere || selection.scope == RecoveryScope::All)
        && valid(selection) && (plan.startWithoutEstimate || (plan.tickets && !plan.tickets->empty()));
    const bool canResume = state.canStart && usable(state.activeDevice) && bool(actions.resume);
    start->setText(stopped ? QStringLiteral("Resume") : QStringLiteral("Start"));
    start->setEnabled(!asked && (stopped ? canResume : canStart));
    newStart->setVisible(stopped && state.deviceAdmissionKnown);
    newStart->setEnabled(!asked && canStart);
    stop->setText(waiting ? QStringLiteral("Cancel") : QStringLiteral("Pause"));
    stop->setEnabled(bool(actions.stop) && (waiting || running(state)));
    stop->setVisible(waiting || running(state));
    start->setVisible(!waiting && !running(state));
}

void RecoveryView::Display::repaintDashboard()
{
    if (changes.band()) band->update();
    if (changes.grid()) grid->update();
    if (changes.complete) noHoles->update();
    for (const auto& transfer : changes.transfers) {
        const auto at = binFor(transfer.ticket);
        const auto end = peerPoint(transfer.peer);
        if (at && end) {
            const auto area = QRectF(atBand(*at), *end).normalized().adjusted(-34, -42, 34, 30);
            overlay->update(area.toAlignedRect());
        }
    }
}

void RecoveryView::Display::paintBandTiles(QPainter& p, const QRectF& rect, const QColor& green) const
{
    const auto line = ribbon(rect);
    const auto pitch = line.width() / Columns;
    const auto width = std::max(2., pitch - 1.4);
    const bool complete = allCompared && here == state.tickets->size();
    p.setPen(Qt::NoPen);
    for (int i = 0; i < Cells; ++i) {
        const auto at = centerOfBin(line, i);
        const QRectF tile(at.x() - width / 2, at.y() - 3.3, width, 6.6);
        const auto& bin = bins[i];
        auto fill = bin.present ? green : unreadColor;
        if (bin.present && bin.unknown)
            fill = motion::between(unreadColor, green, double(bin.present) / (bin.present + bin.unknown));
        p.setBrush(fill);
        p.drawRect(tile);
        if (bin.recovered && !bin.missing) {
            p.setBrush(motion::between(mint, green, .27 * (complete ? 1 : 0)));
            p.drawRoundedRect(tile.adjusted(-.6, -.6, .6, .6), 1.25, 1.25);
        }
        if (bin.missing) {
            p.setBrush(background);
            p.setPen(QPen(amber, 1.25));
            p.drawRoundedRect(tile.adjusted(-.35, -.35, .35, .35), 1.25, 1.25);
            p.setPen(Qt::NoPen);
            if (bin.present) {  // several tickets share a tile: the part already here fills it from the bottom
                const auto inside = tile.adjusted(.6, .6, -.6, -.6);
                const auto part = std::max(1.4, inside.height() * bin.present / (bin.present + bin.missing + bin.unknown));
                p.setBrush(green);
                p.drawRect(QRectF(inside.left(), inside.bottom() - part, inside.width(), part));
            }
        }
    }
}

void RecoveryView::Display::drawBand(QPainter& p, const QRectF& rect) const
{
    const auto line = ribbon(rect);
    const auto pitch = line.width() / Columns;
    const auto width = std::max(2., pitch - 1.4);
    const auto u = dashboard.at();
    const bool complete = allCompared && here == state.tickets->size();
    qreal paused = state.phase == RecoveryPhase::Stopped ? 1 : 0;
    if (u < 1 && changes.stopped) paused = motion::soft(u);
    if (u < 1 && changes.resumed) paused = 1 - motion::soft(u);
    const auto green = motion::between(complete ? QColor("#1f9080") : presentColor, background, .27 * paused);
    if (paused > 0 && paused < 1) {
        paintBandTiles(p, rect, green);
    } else {
        const auto scale = p.device()->devicePixelRatioF();
        const auto pixels = (rect.size() * scale).toSize();
        if (bandTiles.size() != pixels || bandTiles.devicePixelRatio() != scale || bandTileColor != green) {
            bandTiles = QPixmap(pixels);
            bandTiles.setDevicePixelRatio(scale);
            bandTiles.fill(Qt::transparent);
            QPainter tiles(&bandTiles);
            tiles.setRenderHint(QPainter::Antialiasing);
            paintBandTiles(tiles, rect, green);
            bandTileColor = green;
        }
        p.drawPixmap(rect.topLeft(), bandTiles);
    }

    if (u < 1 && changes.firstScan)
        motion::sweep(p, QRectF(line.left() + (*changes.firstScan / Rows) * pitch, line.top(),
                               ((*changes.lastScan / Rows) - (*changes.firstScan / Rows) + 1) * pitch, line.height()), mint, u);
    if (u < 1 && changes.complete) motion::sweep(p, line, mint, u);
    if (u < 1) {
        const qreal seal = motion::soft(motion::part(u, 0, .48));
        for (int i = 0; i < Cells; ++i) {
            if (!changes.closed[i] || bins[i].missing) continue;
            const auto at = centerOfBin(line, i);
            const QRectF tile(at.x() - width / 2, at.y() - 3.3, width, 6.6);
            p.setPen(QPen(motion::between(amber, mint, seal), 1.1));
            p.setBrush(background);
            p.drawRoundedRect(tile, 1.25, 1.25);
            p.fillRect(QRectF(tile.left(), tile.bottom() - tile.height() * seal, tile.width(), tile.height() * seal),
                       mint);
        }
        // Keep the visual cost and intensity bounded when a refresh finds a whole band of holes.
        const auto total = std::ranges::count(changes.opened, true) + std::ranges::count(changes.closed, true);
        const auto stride = std::max<std::ptrdiff_t>(1, (total + 23) / 24);
        std::ptrdiff_t noticed = 0;
        for (int i = 0; i < Cells; ++i) {
            if (!changes.opened[i] && !changes.closed[i]) continue;
            if (noticed++ % stride) continue;
            const auto at = centerOfBin(line, i);
            const auto phase = motion::part(u - qreal(i) / Cells * .12, 0, .86);
            const auto tone = changes.opened[i] ? amber : mint;
            material::ripple(p, at, 4, 17, tone, phase, 1.6);
            if (changes.closed[i]) motion::drawGlow(p, at, 15, mint, .7 * motion::bump(phase, 0, 1));
        }
    }

    if (state.work) {
        if (const auto cell = binFor(state.work->ticket)) {
            const auto at = centerOfBin(line, *cell);
            const auto tone = mismatch(state.work) ? rust : state.phase == RecoveryPhase::Stopped ? amber : mint;
            p.setPen(QPen(tone, 1.45));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(at.x() - width / 2 - 2.6, at.y() - 6, width + 5.2, 12), 2.5, 2.5);
        }
    }

    const bool read = state.tickets && !state.tickets->empty();
    const auto first = read ? ticketName(state.tickets->front().id.number) : QString{};
    const auto last = read ? ticketName(state.tickets->back().id.number) : QString{};
    const QRectF captions(0, line.bottom() + 5, rect.width(), 19);
    p.setFont(type(12));
    p.setPen(quiet);
    p.drawText(captions, Qt::AlignLeft | Qt::AlignVCenter, first);
    p.drawText(captions, Qt::AlignRight | Qt::AlignVCenter, last);
}

void RecoveryView::Display::drawGrid(QPainter& p, const QRectF& rect) const
{
    if (!state.work) return;
    const auto& work = *state.work;
    const auto u = dashboard.at();
    const auto width = rect.width() / 10;
    const auto saved = savedCells(work);
    const auto current = work.current;
    for (unsigned i = 0; i < 100; ++i) {
        const QRectF cell(i % 10 * width + 1, i / 10 * width + 1, width - 3, width - 3);
        const bool kept = saved.test(i);
        const bool active = current == i + 1 && (!kept || mismatch(state.work)) && state.phase != RecoveryPhase::Stopped;
        auto tone = border;
        if (active) {
            tone = mismatch(state.work) ? rust : work.step == RecoveryStep::Check ? violet
                : work.step == RecoveryStep::SaveAndShare ? mint : searching;
        }
        const bool justSaved = kept && u < 1 && changes.newlySaved.test(i);
        auto fill = kept ? QColor("#29947e") : active ? motion::between(panel, tone, .27) : QColor("#0a2830");
        if (justSaved) fill = motion::between(fill, mint, .60 * (1 - motion::soft(u)));
        p.setPen(QPen(kept ? fill : tone, 1));
        p.setBrush(fill);
        p.drawRoundedRect(cell, 2.5, 2.5);
        if (justSaved) material::gleam(p, cell, 2.5, mint, u, .75);
        if (kept && u < 1 && (changes.resumed || changes.stopped)) {
            p.setPen(QPen(motion::faded(changes.resumed ? mint : amber, .85 * motion::bump(u, 0, 1)), 1.4));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(cell, 2.5, 2.5);
        }
        if (active && mismatch(state.work)) {
            const auto mid = cell.center();
            p.setPen(QPen(rust, 1.4, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(mid + QPointF(-2.8, -2.8), mid + QPointF(2.8, 2.8));
            p.drawLine(mid + QPointF(-2.8, 2.8), mid + QPointF(2.8, -2.8));
            if (changes.mismatch && u < 1) material::ripple(p, mid, 5, 13, rust, u);
        }
    }
}

void RecoveryView::Display::drawStages(QPainter& p, const QRectF& rect) const
{
    if (!state.work) return;
    const std::array names{QStringLiteral("Compute"), QStringLiteral("Check the fingerprint"), QStringLiteral("Save, then share")};
    const std::array tones{searching, mismatch(state.work) ? rust : violet, mint};
    for (int i = 0; i < 3; ++i) {
        const auto y = 12. + i * 28;
        const bool active = state.work->step == RecoveryStep(i) && state.phase != RecoveryPhase::Stopped;
        p.setPen(QPen(active ? tones[i] : border, 1.4));
        p.setBrush(active ? QBrush(tones[i]) : Qt::NoBrush);
        p.drawEllipse(QPointF(6, y), 4.5, 4.5);
        if (i < 2) {
            p.setPen(QPen(border, 1));
            p.drawLine(QPointF(6, y + 7), QPointF(6, y + 21));
        }
        p.setFont(type(13, active));
        p.setPen(active ? ink : dim);
        p.drawText(QRectF(19, y - 10, rect.width() - 19, 20), Qt::AlignVCenter, names[i]);
    }
    if (const auto rate = state.measuredHundredthTime; rate && rate->count() > 0) {
        p.setFont(type(12));
        p.setPen(quiet);
        p.drawText(QRectF(19, 96, rect.width() - 19, 30), Qt::TextWordWrap,
                   QStringLiteral("%1 each").arg(wallTime(double(rate->count()))));
    }
}

void RecoveryView::Display::drawOverlay(QPainter& p)
{
    if (state.work) {
        if (const auto cell = binFor(state.work->ticket)) {
            auto first = atBand(*cell);
            first.setY(band->mapTo(view, QPoint{}).y() + 68);
            auto* card = workTitle->parentWidget();
            const QPointF last(card->mapTo(view, QPoint{card->width() / 2, -2}));
            auto bend = std::max(first.y() + 6, last.y() - 13);
            const auto tone = mismatch(state.work) ? rust : state.phase == RecoveryPhase::Stopped ? amber : mint;
            p.setPen(QPen(motion::faded(tone, .63), 1.15));
            p.drawPolyline(QPolygonF{first, {first.x(), bend}, {last.x(), bend}, last});
        }
    }
    if (scopeChange && choosing.moving()) {
        const auto first = choices[int(scopeChange->first)];
        const auto last = choices[int(scopeChange->second)];
        const auto a = first->mapTo(view, QPoint{}), b = last->mapTo(view, QPoint{});
        const auto u = motion::soft(choosing.at());
        p.setPen(QPen(motion::faded(mint, .65 * motion::bump(u, 0, 1)), 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(motion::between(a.x(), b.x(), u) + 1, b.y() + 1,
                      motion::between(first->width(), last->width(), u) - 2, last->height() - 2), 7, 7);
    }
    const auto at = dashboard.at();
    if (at >= 1) return;
    for (std::size_t n = 0; n < changes.transfers.size(); ++n) {
        const auto& transfer = changes.transfers[n];
        const auto cell = binFor(transfer.ticket);
        const auto peer = peerPoint(transfer.peer);
        if (!cell || !peer) continue;
        auto from = *peer;
        auto to = atBand(*cell);
        const auto tone = transfer.outgoing ? mint : blue;
        if (transfer.outgoing) std::swap(from, to);
        QPainterPath trail(from);
        trail.quadTo({motion::between(from.x(), to.x(), .58), std::min(from.y(), to.y()) - 31}, to);
        const auto u = motion::part(at, .03 * (n % 5), 1);
        const auto head = motion::eased(motion::standard(), motion::part(u, .03, .86));
        const auto bright = 1 - motion::part(u, .84, 1);
        for (int i = 8; i >= 0; --i) {
            const auto t = head - i * .023;
            if (t <= 0) continue;
            const auto point = trail.pointAtPercent(t);
            const auto weight = 1 - i / 9.;
            if (i == 0) motion::drawGlow(p, point, 14, tone, .6 * bright);
            material::bead(p, point, 1.5 + 2. * weight, motion::faded(tone, weight * bright));
        }
        motion::drawGlow(p, from, 18, tone, .55 * motion::bump(u, 0, .55));
    }
}

void RecoveryView::Display::drawPreview(QPainter& p, const QRectF& rect) const
{
    const QRectF track(0, 10, rect.width(), 16);
    material::well(p, track, 4);
    const auto mix = motion::soft(choosing.at());
    const auto known = allCompared ? presentColor : QColor("#12303a");
    p.setPen(Qt::NoPen);
    p.setBrush(known);
    p.drawRoundedRect(track, 4, 4);
    const auto xAt = [&track](int bin) { return track.left() + (bin / Rows + .5) * track.width() / Columns; };
    const bool dense = plan.tickets && plan.tickets->size() > Columns;

    if (zone || (beforeZone && mix < 1)) {
        const auto old = beforeZone ? *beforeZone : *zone;
        const auto now = zone ? *zone : old;
        const auto x1 = xAt(now.first), x2 = xAt(now.second);
        const auto mid = (x1 + x2) / 2;
        const auto left = motion::between(beforeZone ? xAt(old.first) - 6 : mid, zone ? x1 - 6 : mid, mix);
        const auto right = motion::between(beforeZone ? xAt(old.second) + 6 : mid, zone ? x2 + 6 : mid, mix);
        const auto opacity = zone ? (beforeZone ? 1. : mix) : 1 - mix;
        p.setBrush(motion::faded(mint, .08 * opacity));
        p.setPen(QPen(motion::faded(mint, opacity), 1.3));
        p.drawRoundedRect(QRectF(left, 3, right - left, 30).intersected(rect), 5, 5);
    }
    for (int col = 0; col < Columns; ++col) {
        int holes = 0, before = 0, now = 0;
        for (int row = 0; row < Rows; ++row) {
            const auto id = col * Rows + row;
            holes += bins[id].missing;
            before += beforeSelection[id];
            now += bins[id].selected;
        }
        if (!holes) continue;
        const auto level = motion::between(before > 0 ? 1. : 0., now > 0 ? 1. : 0., mix);
        const auto x = xAt(col * Rows);
        if (level > 0 && !dense) motion::drawGlow(p, QPointF(x, 18), 11, amber, .49 * level);
        p.setBrush(background);
        p.setPen(QPen(motion::between(subduedHole, amber, level), 1.35));
        p.drawRoundedRect(QRectF(x - 2.25, 8, 4.5, 20), 1.3, 1.3);
    }
}

void RecoveryView::Display::drawEstimates(QPainter& p, const QRectF& rect) const
{
    const std::array titles{QStringLiteral("Lists"), QStringLiteral("Time on this %1").arg(cardName(selection.device)), QStringLiteral("Space for the lists")};
    const auto width = rect.width() / 3;
    const auto u = motion::part(choosing.at(), .12, .95);
    for (int i = 0; i < 3; ++i) {
        const auto x = width * i;
        if (i) {
            p.setPen(border);
            p.drawLine(QPointF(x - 14, 8), QPointF(x - 14, 43));
        }
        p.setFont(type(12));
        p.setPen(dim);
        p.drawText(QRectF(x, 1, width, 17), Qt::AlignVCenter, titles[i]);
        // The amount rolls; its unit stays small beside it.
        const auto split = [](const QString& figure) { return figure.lastIndexOf(u' ') < 0 ? figure.size() : figure.lastIndexOf(u' '); };
        const auto amount = figures[i].left(split(figures[i])), unit = figures[i].mid(split(figures[i])).trimmed();
        p.setFont(type(20, true, true));
        const auto end = x + p.fontMetrics().horizontalAdvance(amount);
        motion::rollText(p, QRectF(x, 20, width - 16, 26), beforeFigures[i].left(split(beforeFigures[i])), amount, u, ink);
        p.setFont(type(13));
        p.setPen(dim);
        p.drawText(QRectF(end + 6, 22, width, 24), Qt::AlignVCenter, unit);
    }
}

void RecoveryView::Display::drawComplete(QPainter& p, const QRectF& rect) const
{
    const QPointF at(rect.center().x(), rect.center().y() - 15);
    const auto u = changes.complete ? motion::part(dashboard.at(), .10, .78) : 1.;
    p.setPen(QPen(mint, 1.8));
    p.setBrush(motion::faded(mint, .12));
    p.drawEllipse(at, 25, 25);
    motion::drawCheck(p, at, 2.9, u, mint, 2.7);
    p.setFont(type(14));
    p.setPen(dim);
    p.drawText(QRectF(0, at.y() + 33, rect.width(), 25), Qt::AlignCenter, QStringLiteral("No hole left"));
}

RecoveryView::RecoveryView(Actions actions, QWidget* parent)
    : QWidget(parent), display_(std::make_unique<Display>(this, std::move(actions)))
{
}

RecoveryView::~RecoveryView() = default;

void RecoveryView::present(RecoveryState state)
{
    display_->setState(std::move(state));
}

bool RecoveryView::dashboardAnimating() const { return display_->dashboard.moving(); }
bool RecoveryView::selectionAnimating() const { return display_->choosing.moving(); }
void RecoveryView::holdDashboard(int milliseconds) { display_->dashboard.hold(milliseconds); }
void RecoveryView::holdSelection(int milliseconds) { display_->choosing.hold(milliseconds); }

void RecoveryView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (!display_) return;
    display_->overlay->setGeometry(rect());
    // The hundredths take the height a larger window gives, and never less than their size in a small one.
    const int side = std::clamp(180 + (height() - 730), 180, std::max(180, std::min(330, width() * 364 / 1084 - 200)));
    display_->grid->setFixedSize(side, side);
    display_->stages->setFixedHeight(side);
}

RecoverySetupView::RecoverySetupView(std::function<void()> chooseFolder, std::function<void()> turnOn, QWidget* parent)
    : QWidget(parent)
{
    setObjectName("pgn-recovery");
    setAccessibleName(QStringLiteral("Turn on the extra corpus"));
    setStyleSheet(recoveryStyle());
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 9, 20, 20);
    layout->setSpacing(0);
    layout->addLayout(pageHeader());
    layout->addStretch(2);
    layout->addWidget(label(QStringLiteral("Keep every large gap the network finds"), 27, true));
    layout->addSpacing(6);
    layout->addWidget(label(QStringLiteral("The chain keeps the results. The extra corpus also keeps where each large gap stands, so that anyone can study or check them later."), 14, false, dim));
    layout->addSpacing(22);

    const auto pen = [](const QColor& tone, double width) { return QPen(tone, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin); };
    const auto dot = [](QPainter& p, QPointF at, double radius, const QColor& tone) {
        p.setPen(QPen(tone, 1.8));
        p.setBrush(panel);
        p.drawEllipse(at, radius, radius);
    };
    // Two primes and the empty stretch between them.
    const auto gap = [=](QPainter& p, const QRectF& r) {
        const double y = r.center().y();
        for (int i = 0; i < 27; ++i) {
            const double x = r.left() + 6 + i * 9;
            const bool inside = i > 6 && i < 20, edge = i == 6 || i == 20;
            p.setPen(pen(edge ? mint : inside ? border : quiet, edge ? 2.4 : 1.4));
            const double tall = edge ? 21 : inside ? 5 : i % 3 == 1 ? 13 : 8;
            p.drawLine(QPointF(x, y - tall), QPointF(x, y + tall));
        }
        p.setPen(pen(mint, 1.4));
        const double left = r.left() + 6 + 6 * 9 + 7, right = r.left() + 6 + 20 * 9 - 7;
        p.drawLine(QPointF(left, y), QPointF(right, y));
        for (const auto& [x, way] : {std::pair{left, 1}, std::pair{right, -1}}) {
            p.drawLine(QPointF(x, y), QPointF(x + way * 5, y - 4));
            p.drawLine(QPointF(x, y), QPointF(x + way * 5, y + 4));
        }
    };
    // A list, and its fingerprint found the same in the chain.
    const auto checked = [=](QPainter& p, const QRectF& r) {
        const double y = r.center().y(), x = r.left() + 4;
        p.setBrush(Qt::NoBrush);
        p.setPen(pen(quiet, 1.4));
        p.drawRoundedRect(QRectF(x, y - 21, 58, 42), 5, 5);
        for (int i = 0; i < 4; ++i) p.drawLine(QPointF(x + 10, y - 12 + i * 8), QPointF(x + (i % 2 ? 36 : 47), y - 12 + i * 8));
        p.setPen(QPen(border, 1.6, Qt::DashLine));
        p.drawLine(QPointF(x + 66, y), QPointF(x + 96, y));
        p.drawLine(QPointF(x + 144, y), QPointF(x + 174, y));
        p.setPen(pen(mint, 1.8));
        p.drawEllipse(QPointF(x + 120, y), 17, 17);
        p.setPen(pen(mint, 2.4));
        p.drawPolyline(QPolygonF({{x + 112, y + 1}, {x + 118, y + 7}, {x + 129, y - 6}}));
        p.setPen(pen(blue, 1.6));
        for (int i = 0; i < 2; ++i) p.drawRoundedRect(QRectF(x + 182 + i * 27, y - 10, 20, 20), 4, 4);
        p.drawLine(QPointF(x + 202, y), QPointF(x + 209, y));
    };
    // Full nodes hand each other the lists they hold.
    const auto shared = [=](QPainter& p, const QRectF& r) {
        const double y = r.center().y(), x = r.left() + 16;
        const QPointF nodes[]{{x, y + 9}, {x + 66, y - 14}, {x + 132, y + 12}, {x + 200, y - 10}};
        p.setPen(QPen(border, 1.6));
        for (const auto& [a, b] : {std::pair{0, 1}, std::pair{1, 2}, std::pair{2, 3}, std::pair{1, 3}, std::pair{0, 2}}) p.drawLine(nodes[a], nodes[b]);
        for (int i = 0; i < 4; ++i) {
            dot(p, nodes[i], 11, i == 1 ? mint : blue);
            p.setPen(pen(i == 1 ? mint : blue, 1.6));
            for (int line = -1; line < 2; ++line) p.drawLine(nodes[i] + QPointF(-4, line * 4), nodes[i] + QPointF(4, line * 4));
        }
    };
    auto* steps = new QHBoxLayout;
    steps->setSpacing(16);
    const auto step = [&](Canvas::Draw draw, const QString& name, const QString& words) {
        auto* frame = card("recoveryStep");
        auto* inside = new QVBoxLayout(frame);
        inside->setContentsMargins(18, 14, 18, 16);
        inside->setSpacing(5);
        auto* picture = new Canvas(std::move(draw));
        picture->setFixedHeight(62);
        inside->addWidget(picture);
        inside->addSpacing(4);
        inside->addWidget(label(name, 16, true));
        auto* body = label(words, 13, false, dim);
        body->setWordWrap(true);
        body->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        inside->addWidget(body, 1);
        steps->addWidget(frame, 1);
    };
    step(gap, QStringLiteral("Every large gap"), QStringLiteral("The exact place and size of each gap of merit 21 or more, for every audited ticket."));
    step(checked, QStringLiteral("Checked against the chain"), QStringLiteral("A list is kept only if its fingerprint is the one the chain already holds for this ticket."));
    step(shared, QStringLiteral("Shared between full nodes"), QStringLiteral("Your node asks the others first. Your card computes a list again only when you start it, and only if nobody has it."));
    layout->addLayout(steps);
    layout->addSpacing(16);

    others_ = new QVBoxLayout;
    others_->setSpacing(10);
    layout->addLayout(others_);

    auto* own = card("recoverySetup");
    auto* row = new QHBoxLayout(own);
    row->setContentsMargins(18, 16, 18, 16);
    row->setSpacing(12);
    auto* where = new QVBoxLayout;
    where->setSpacing(4);
    where->addWidget(label(QStringLiteral("On this computer"), 12, false, dim));
    folder_ = label({}, 15, true);
    folder_->setObjectName("recoveryFolder");
    folder_->setMinimumWidth(1);
    folder_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    where->addWidget(folder_);
    space_ = label({}, 13, false, dim);
    space_->setObjectName("recoverySetupSpace");
    where->addWidget(space_);
    problem_ = label({}, 13, false, amber);
    problem_->setObjectName("recoverySetupProblem");
    problem_->setWordWrap(true);
    where->addWidget(problem_);
    row->addLayout(where, 1);
    auto* choose = button(QStringLiteral("Choose folder"), "recoveryChooseFolder");
    turnOn_ = button(QStringLiteral("Turn on"), "recoveryTurnOn");
    turnOn_->setProperty("primary", true);
    turnOn_->setMinimumWidth(116);
    row->addWidget(choose, 0, Qt::AlignVCenter);
    row->addWidget(turnOn_, 0, Qt::AlignVCenter);
    connect(choose, &QPushButton::clicked, this, [act = std::move(chooseFolder)] { act(); });
    connect(turnOn_, &QPushButton::clicked, this, [act = std::move(turnOn)] { act(); });
    layout->addWidget(own);
    setTabOrder(turnOn_, choose);
    layout->addStretch(3);
}

void RecoverySetupView::present(const QString& folder, std::optional<std::uint64_t> freeBytes, const QString& problem)
{
    folder_->setText(folder);
    space_->setText(freeBytes ? bytes(freeBytes) + QStringLiteral(" free · mining, audits and blocks always come first") : QStringLiteral("Mining, audits and blocks always come first"));
    problem_->setText(problem);
    problem_->setVisible(!problem.isEmpty());
    turnOn_->setEnabled(problem.isEmpty());
}

void RecoverySetupView::presentLinked(const std::vector<LinkedCorpus>& computers)
{
    if (computers == linked_) return;
    linked_ = computers;
    while (auto* item = others_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    for (const auto& computer : computers) {
        if (computer.state.isEmpty()) continue;
        const bool on = computer.said() == QStringLiteral("On");
        const auto tone = on ? mint : dim;
        auto* frame = card("recoveryLinked");
        auto* row = new QHBoxLayout(frame);
        row->setContentsMargins(18, 14, 18, 14);
        row->setSpacing(12);
        auto* what = new QVBoxLayout;
        what->setSpacing(4);
        what->addWidget(label(QStringLiteral("On your other computer"), 12, false, dim));
        what->addWidget(label(computer.name, 15, true));
        const auto counts = !computer.lists ? QStringLiteral("Counting its lists")
            : computer.audited && *computer.audited ? number(*computer.lists) + QStringLiteral(" of ") + number(*computer.audited) + QStringLiteral(" lists kept")
            : number(*computer.lists) + QStringLiteral(" lists kept");
        what->addWidget(label(computer.online ? counts : counts + QStringLiteral(" when last connected"), 13, false, dim));
        row->addLayout(what, 2);
        const double part = computer.lists && computer.audited && *computer.audited
            ? std::min(1., double(*computer.lists) / double(*computer.audited)) : 0;
        auto* bar = new Canvas([part, tone](QPainter& p, const QRectF& r) {
            const QRectF track(r.left(), r.center().y() - 3, r.width(), 6);
            p.setPen(Qt::NoPen);
            p.setBrush(border);
            p.drawRoundedRect(track, 3, 3);
            p.setBrush(tone);
            if (part > 0) p.drawRoundedRect(QRectF(track.left(), track.top(), std::max(6., track.width() * part), 6), 3, 3);
        });
        bar->setFixedHeight(24);
        row->addWidget(bar, 3, Qt::AlignVCenter);
        auto* state = label(computer.said(), 13, true, tone);
        state->setMinimumWidth(140);
        state->setAlignment(Qt::AlignCenter);
        row->addWidget(state, 0, Qt::AlignVCenter);
        others_->addWidget(frame);
    }
    others_->setContentsMargins(0, 0, 0, others_->count() ? 10 : 0);
}

} // namespace pgn::ui
