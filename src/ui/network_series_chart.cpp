#include "ui/network_series_chart.h"
#include "ui/motion_material.h"
#include "ui/network_power.h"
#include "ui/rational_formats.h"
#include "ui/render/chart_bubble.h"
#include "ui/render/graph_border_ticks.h"
#include "ui/time_axis_ticks.h"
#include <QDateTime>
#include <QTimeZone>
#include <QEvent>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScopeGuard>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <QTimer>

namespace pgn::ui {
namespace {
const double Absent = std::numeric_limits<double>::quiet_NaN();
QColor surface() { return QColor("#061b22"); }
QColor gridColor() { return QColor("#12343d"); }
QColor frameColor() { return QColor("#256573"); }
QColor textColor() { return QColor("#9fc4c4"); }
QColor quietColor() { return QColor("#6f9296"); }

QDateTime chartDate(double timeMs, bool utc)
{
    return utc ? QDateTime::fromMSecsSinceEpoch(qRound64(timeMs), QTimeZone::utc()) : QDateTime::fromMSecsSinceEpoch(qRound64(timeMs));
}

QString dateText(bool utc, double timeMs, const char* format = "d MMM yyyy HH:mm:ss")
{
    const auto text = QLocale::c().toString(chartDate(timeMs, utc), QString::fromLatin1(format));
    return utc ? text + " UTC" : text;
}

QString exactMerit(qint64 q16, double value)
{
    // A merit target is a whole number of 65536ths: six decimals never round two targets together.
    return q16 >= 0 ? QString::number(double(q16) / 65536., 'f', 6) : QString::number(value, 'g', 12);
}

QJsonObject rectJson(const QRectF& r)
{
    return {{"x", r.x()}, {"y", r.y()}, {"width", r.width()}, {"height", r.height()}};
}
}

QString NetworkRateText(double value)
{
    static const char* suffixes[]{"", "k", "M", "G", "T", "P", "E"};
    unsigned unit = 0;
    while (value >= 1000 && unit < 6) {
        value /= 1000;
        ++unit;
    }
    return (value != 0 ? QString("≈ ") : QString{}) + QString::number(value, 'g', 3)
           + " " + suffixes[unit] + "pos/s";
}

NetworkSeriesChart::NetworkSeriesChart(QWidget* parent) : QWidget(parent)
{
    setObjectName("pgn-wallet-network-chart");
    setMinimumHeight(190);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setAccessibleName("Difficulty and network power over time");
    arrival_.onStep = [this] {
        if (pace_.skip(arrival_)) return;
        if (arrival_.moving() && !whole_.isNull()) update(arrivalPart(arrival_.at() * ArrivalMs));
        else update();
    };
}

void NetworkSeriesChart::setAutomaticArrivals(bool value)
{
    automaticArrivals_ = value;
    if (!value) arrival_.finish();
}

void NetworkSeriesChart::setCompactSeries(std::vector<CompactPoint> points, CompactStyle style, QColor colour, bool zeroBaseline)
{
    if (!compact_) {
        arrival_.finish();
        resetZoom();
        setFocusPolicy(Qt::StrongFocus);
    }
    if (!compact_ || compact_->style != style) {
        setMinimumHeight(style == CompactStyle::Bars ? 76 : 64);
        setAccessibleName(style == CompactStyle::Bars ? QStringLiteral("Series by time interval") : QStringLiteral("Series over time"));
    }
    if (!std::is_sorted(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.timeMs < b.timeMs; }))
        std::stable_sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.timeMs < b.timeMs; });

    CompactSeries series{std::move(points), style, colour.isValid() ? colour : rateColor(), {}, {}, {}};
    double low = std::numeric_limits<double>::infinity(), high = -low;
    for (std::size_t i = 0; i < series.points.size(); ++i) {
        auto& value = series.points[i].value;
        if (value && !std::isfinite(*value)) value.reset();
        if (!value) continue;
        low = std::min(low, *value);
        high = std::max(high, *value);
        series.latest = i;
    }
    if (!series.points.empty()) {
        const double first = series.points.front().timeMs, last = series.points.back().timeMs;
        const double spacing = last > first ? (last - first) / (series.points.size() - 1) : 1800000.;
        const double room = style == CompactStyle::Bars ? spacing / 2. : first == last ? spacing : 0.;
        series.bounds.minTimeMs = first - room;
        series.bounds.maxTimeMs = last + room;
    }
    if (series.latest) {
        if (zeroBaseline) {
            low = std::min(low, 0.);
            high = std::max(high, 0.);
        }
        const double spread = high - low;
        const double room = spread > 0. ? spread * .08 : std::max(std::abs(low) * .02, 1.);
        series.bounds.minMerit = zeroBaseline && low == 0. ? 0. : low - room;
        series.bounds.maxMerit = high + room;
    }
    compact_ = std::move(series);
    update();
}

NetworkSeriesChart::Shown NetworkSeriesChart::shown() const
{
    Shown out{visibleView(), fullView().maxTimeMs, -1, 0., hasData() && !view_};
    if (!blocks_.empty()) {
        out.height = blocks_.back().height;
        out.heightMs = blocks_.back().timeMs;
    }
    return out;
}

void NetworkSeriesChart::arrives(const Shown& before)
{
    if (!automaticArrivals_ || compact_) return;
    // Another period, another chain or a view the user chose: nothing slides.
    const bool same = before.height < 0 || (std::size_t(before.height) <= blocks_.size()
                                           && std::abs(blocks_[std::size_t(before.height) - 1].timeMs - before.heightMs) < 1.);
    whole_ = {};
    if (!before.known || view_ || !same) return;
    // A power is read every few seconds: a step that cannot be seen is no event. A block always is one.
    const auto full = fullView();
    const bool block = before.height > 0 && blocks_.back().height > before.height;
    if (!block && (full.maxTimeMs - before.last) * layout().bands().width() < 3. * (full.maxTimeMs - full.minTimeMs)) return;
    // The block and its reading come one after the other: one movement.
    if (arrival_.moving() && arrival_.at() * ArrivalMs < SlideMs) return;
    before_ = before;
    arrival_.play(ArrivalMs, QEasingCurve::Linear);
}

void NetworkSeriesChart::setSnapshot(const QJsonObject& snapshot)
{
    const auto values = snapshot.value("points").toArray();
    const auto span = snapshot.value("span_seconds").toInteger();
    auto before = shown();
    if (span != displayedSpan_) {
        before.known = false;
        arrival_.finish();
        displayedSpan_ = span;
        view_.reset();
        drag_ = Drag::None;
        unsetCursor();
    }
    samples_.clear();
    samples_.reserve(std::size_t(values.size()));
    for (const auto& value : values) {
        const auto source = value.toObject();
        // The genesis record is a placeholder, not an observation of mining.
        if (source.value("height").toInteger(-1) == 0) continue;
        Sample sample;
        sample.source = source;
        sample.timeMs = source.value("time").toDouble() * 1000.;
        sample.chainTimeMs = sample.timeMs;
        sample.height = source.value("height").toInteger(-1);
        sample.target = source.value("merit_target_q16").toDouble() / 65536.;
        samples_.push_back(std::move(sample));
    }
    readings_.clear();
    constexpr double hour = 3600.;
    for (const auto& value : snapshot.value("power").toArray()) {
        const auto source = value.toObject();
        const double seconds = source.value("seconds").toDouble();
        Reading reading;
        reading.timeMs = source.value("time").toDouble() * 1000.;
        if (seconds > 0. && source.value("rate").isDouble()) {
            reading.rate = source.value("rate").toDouble();
            // Overlapping readings only contribute their new interval. Never
            // interpolate across missing time.
            reading.weightedSeconds = std::min(hour, seconds);
            if (!readings_.empty() && readings_.back().rate) {
                const double elapsed = (reading.timeMs - readings_.back().timeMs) / 1000.;
                reading.rateContinues = elapsed > 0. && elapsed <= seconds;
                if (reading.rateContinues) reading.weightedSeconds = std::min(hour, elapsed);
            }
            double weighted = *reading.rate * reading.weightedSeconds;
            reading.averageSeconds = reading.weightedSeconds;
            // Clip the oldest interval at the hour boundary before any pan or zoom.
            if (reading.rateContinues) {
                for (auto it = readings_.rbegin(); it != readings_.rend() && reading.averageSeconds < hour; ++it) {
                    const double used = std::min(it->weightedSeconds, hour - reading.averageSeconds);
                    weighted += *it->rate * used;
                    reading.averageSeconds += used;
                    if (!it->rateContinues) break;
                }
            }
            reading.smoothed = weighted / reading.averageSeconds;
        }
        readings_.push_back(std::move(reading));
    }
    retime();
    if (view_ && hasData()) view_ = clampView(*view_);
    hoverAgain();
    arrives(before);
    update();
    notifyZoom();
}

void NetworkSeriesChart::setBlockDifficulty(std::shared_ptr<const pgn::wallet::DifficultySeries> series)
{
    if (series == series_) return;
    const auto before = shown();
    series_ = std::move(series);
    blocks_.clear();
    if (series_ && series_->complete) {
        blocks_.reserve(series_->points.size());
        double previous = -std::numeric_limits<double>::infinity();
        // Height 0 is the genesis placeholder, as in the Core's samples.
        for (std::size_t height = 1; height < series_->points.size(); ++height) {
            const auto& point = series_->points[height];
            // Alex, 10 Dec 2026: the axis said 17:46 where the bubble said 18:46. The median time past lags about
            // six blocks behind; a block is placed at its own time, the one the bubble shows.
            const qint64 seconds = point.time >= 0 ? point.time : point.medianTime;
            if (seconds < 0) {
                // A block without any time cannot be placed: fall back to the Core's samples.
                blocks_.clear();
                break;
            }
            // Median time past never decreases; a raw header time may, so it is held.
            previous = std::max(previous, double(seconds) * 1000.);
            blocks_.push_back({previous, point.present() ? point.value : Absent, qint64(height), point.meritQ16, point.time,
                               point.medianTime >= 0 ? double(point.medianTime) * 1000. : -1.});
        }
    }
    retime();
    if (view_ && hasData()) view_ = clampView(*view_);
    clearHover();
    arrives(before);
    update();
    notifyZoom();
}

// Report the duration actually observed, including a partial first hour.
static QString averageSpanText(double seconds)
{
    const auto duration = qRound64(seconds);
    if (duration < 60) return QString("%1 s").arg(duration);
    if (duration % 60) return QString("%1 min %2 s").arg(duration / 60).arg(duration % 60);
    return QString("%1 min").arg(duration / 60);
}

void NetworkSeriesChart::setSmoothed(bool value)
{
    smooth_ = value;
    clearHover();
    update();
}

void NetworkSeriesChart::setHidden(const QSet<QString>& hidden)
{
    power_ = !hidden.contains("power");
    difficulty_ = !hidden.contains("difficulty");
    rail_ = !hidden.contains("blocks");
    arrival_.finish();
    setSmoothed(!hidden.contains("smooth"));
}

// A sample of the search rate ends at a block: it is placed at that block's time, like the block itself.
void NetworkSeriesChart::retime()
{
    for (auto& sample : samples_) {
        sample.timeMs = sample.chainTimeMs;
        // Only the very block the sample ended on: same height and the same median time past (another branch or
        // a stale archive keeps the Core's time).
        if (sample.height < 1 || std::size_t(sample.height) > blocks_.size()) continue;
        const auto& block = blocks_[std::size_t(sample.height) - 1];
        if (block.height == sample.height && block.medianMs >= 0. && std::abs(block.medianMs - sample.chainTimeMs) < 1.)
            sample.timeMs = block.timeMs;
    }
    for (std::size_t i = 1; i < samples_.size(); ++i) {
        if (samples_[i].timeMs > samples_[i - 1].timeMs) continue;
        if (samples_[i].timeMs == samples_[i].chainTimeMs) {
            // An unmatched reading keeps its own time. Revert only the conflicting
            // earlier placements to the strictly ordered times of the snapshot.
            for (auto j = i; j > 0 && samples_[j - 1].timeMs >= samples_[j].timeMs; --j)
                samples_[j - 1].timeMs = samples_[j - 1].chainTimeMs;
        } else {
            // Preserve the existing separation of coincident header times.
            samples_[i].timeMs = samples_[i - 1].timeMs + 1.;
        }
    }
}

void NetworkSeriesChart::setUtc(bool value)
{
    if (utc_ == value) return;
    utc_ = value;
    publishHover();
    update();
}

void NetworkSeriesChart::setWholeChain(bool value)
{
    if (wholeChain_ == value) return;
    wholeChain_ = value;
    resetZoom();
}

void NetworkSeriesChart::resetZoom()
{
    zoomTarget_.reset();
    if (zoomTimer_) zoomTimer_->stop();
    view_.reset();
    drag_ = Drag::None;
    unsetCursor();
    clearHover();
    update();
    notifyZoom();
}

NetworkSeriesChart::Layout NetworkSeriesChart::layout() const
{
    Layout out;
    out.card = QRectF(rect()).adjusted(1, 1, -1, -1);
    // Mockup v5 validated by Alex (13 Dec 2026): the info line on top, the search rate in the upper tier, the difficulty
    // in its own lower tier right under it (no lost space), the block rail, then the time axis. No overview strip: it
    // repeated the difficulty; the wheel zooms and a drag moves the view.
    const double left = std::round(out.card.left() + 62.), right = std::round(out.card.right() - 46.);
    const double top = std::round(out.card.top() + InfoRowPx + 10.);
    const double bottom = std::round(out.card.bottom() - RailPx - AxisPx);
    // A tier whose curves are all hidden leaves its height to the other one (Alex, 26 Dec 2026).
    const double wide = std::max(1., right - left);
    if (!difficulty_) {
        out.rate = QRectF(left, top, wide, std::max(1., bottom - top));
        out.merit = QRectF(left, out.rate.bottom(), wide, 0.);
        return out;
    }
    if (!upper()) {
        out.merit = QRectF(left, top, wide, std::max(1., bottom - top));
        out.rate = QRectF(left, top, wide, 0.);
        return out;
    }
    const double free = std::max(2., bottom - top - TierGapPx);
    // Robert, 27 Dec 2026: at a quarter of the height its moves could not be read.
    const double lower = std::max(1., std::round(free * .45));
    out.rate = QRectF(left, top, std::max(1., right - left), std::max(1., free - lower));
    out.merit = QRectF(left, out.rate.bottom() + TierGapPx, std::max(1., right - left), lower);
    return out;
}

FrontierGraphView NetworkSeriesChart::fullView() const
{
    double first = 0., last = 1.;
    if (!samples_.empty()) {
        first = samples_.front().timeMs;
        last = samples_.back().timeMs;
        if (!blocks_.empty()) {
            last = std::max(last, blocks_.back().timeMs);
            if (wholeChain_) first = std::min(first, blocks_.front().timeMs);
        }
        // The cards go on while no block comes.
        if (!readings_.empty()) last = std::max(last, readings_.back().timeMs);
    } else if (!blocks_.empty()) {
        first = blocks_.front().timeMs;
        last = blocks_.back().timeMs;
    }
    if (!(last > first)) return {first - 30000., first + 30000., 0., 1.};
    return {first, last, 0., 1.};
}

FrontierGraphView NetworkSeriesChart::clampView(FrontierGraphView view) const
{
    const auto full = fullView();
    const double span = std::min(view.maxTimeMs - view.minTimeMs, full.maxTimeMs - full.minTimeMs);
    view.minTimeMs = std::clamp(view.minTimeMs, full.minTimeMs, full.maxTimeMs - span);
    view.maxTimeMs = view.minTimeMs + span;
    return view;
}

void NetworkSeriesChart::setView(const FrontierGraphView& requested)
{
    const auto full = fullView();
    const auto next = clampView(requested);
    if (next.maxTimeMs - next.minTimeMs >= full.maxTimeMs - full.minTimeMs) view_.reset();
    else view_ = next;
    update();
    notifyZoom();
}

std::size_t NetworkSeriesChart::meritSize() const { return blockDifficulty() ? blocks_.size() : samples_.size(); }
double NetworkSeriesChart::meritTime(std::size_t index) const { return blockDifficulty() ? blocks_[index].timeMs : samples_[index].timeMs; }
double NetworkSeriesChart::meritValue(std::size_t index) const { return blockDifficulty() ? blocks_[index].value : samples_[index].target; }

namespace {
// The nearest valued element just outside each side of the view joins the
// columns, so the line enters and leaves the frame instead of stopping short.
template <class XAt, class YAt>
void addNeighbours(std::vector<SeriesColumn>& columns, std::size_t size, const XAt& xAt, const YAt& yAt,
                   double minX, double maxX, int pixels)
{
    const std::size_t begin = SeriesLowerBound(size, xAt, minX);
    for (std::size_t index = begin; index-- > 0;) {
        const double y = yAt(index);
        if (y == y) {
            columns.insert(columns.begin(), SeriesColumn{-1, y, y, y, y, 1, index, index, index, index, false});
            break;
        }
    }
    std::size_t after = columns.empty() || columns.back().column < 0 ? begin : columns.back().lastIndex + 1;
    // Whatever is left inside the view has no value: it separates the neighbour from the last column.
    bool gap = after < size && xAt(after) <= maxX;
    while (after < size && xAt(after) <= maxX) ++after;
    for (; after < size; ++after) {
        const double y = yAt(after);
        if (y == y) {
            columns.push_back(SeriesColumn{pixels, y, y, y, y, 1, after, after, after, after, gap});
            break;
        }
        gap = true;
    }
}

std::uint64_t valuesInView(const std::vector<SeriesColumn>& columns, int pixels)
{
    std::uint64_t total = 0;
    for (const auto& column : columns)
        if (column.column >= 0 && column.column < pixels) total += column.count;
    return total;
}
}

std::vector<SeriesColumn> NetworkSeriesChart::meritColumns(const FrontierGraphView& view, int pixels, bool neighbours) const
{
    const auto xAt = [this](std::size_t index) { return meritTime(index); };
    const auto yAt = [this](std::size_t index) { return meritValue(index); };
    auto columns = SeriesColumns(meritSize(), xAt, yAt, view.minTimeMs, view.maxTimeMs, pixels);
    if (neighbours) addNeighbours(columns, meritSize(), xAt, yAt, view.minTimeMs, view.maxTimeMs, pixels);
    return columns;
}

std::vector<SeriesColumn> NetworkSeriesChart::rateColumns(const FrontierGraphView& view, int pixels, bool neighbours) const
{
    const auto xAt = [this](std::size_t index) { return readings_[index].timeMs; };
    const auto yAt = [this](std::size_t index) { return readings_[index].rate ? *readings_[index].rate : Absent; };
    auto columns = SeriesColumns(readings_.size(), xAt, yAt, view.minTimeMs, view.maxTimeMs, pixels);
    if (neighbours) addNeighbours(columns, readings_.size(), xAt, yAt, view.minTimeMs, view.maxTimeMs, pixels);
    // A long silence between two readings is a hole too, not a slope.
    for (auto& column : columns) column.gapBefore = column.gapBefore || !readings_[column.firstIndex].rateContinues;
    return columns;
}

NetworkSeriesChart::Axis NetworkSeriesChart::meritAxis(const FrontierGraphView& view, double pixels) const
{
    double low = std::numeric_limits<double>::infinity(), high = -low;
    const auto take = [&](double value) {
        if (value == value) {
            low = std::min(low, value);
            high = std::max(high, value);
        }
    };
    if (blockDifficulty()) {
        // Every block has its own exact target: the axis follows what is on screen.
        for (const auto& column : meritColumns(view, std::max(1, int(pixels)), true)) {
            take(column.low);
            take(column.high);
        }
    }
    if (!(low <= high)) {
        // The Core's samples keep one steady scale for the whole period.
        for (std::size_t index = 0; index < meritSize(); ++index) take(meritValue(index));
    }
    if (!(low <= high)) low = high = 0.;
    // Round half merits around the values on screen, a hair of room so a line is never drawn on the frame.
    const double floorHalf = std::floor(low * 2. + 1.e-9) / 2., ceilHalf = std::max(floorHalf + .5, std::ceil(high * 2. - 1.e-9) / 2.);
    const int intervals = std::clamp(int(pixels / 22.), 1, 6);
    const double step = ceilHalf - floorHalf <= .5 * intervals ? .5 : FrontierReadableNumericStep((ceilHalf - floorHalf) / intervals);
    const double room = (ceilHalf - floorHalf) * .12;
    return {std::max(0., floorHalf - room), ceilHalf + room, step};
}

NetworkSeriesChart::Axis NetworkSeriesChart::rateAxis(double pixels) const
{
    // From zero, over the whole period: the scale stays put while panning.
    double rate = 0.;
    for (const auto& reading : readings_)
        if (reading.rate) rate = std::max(rate, power_ ? *reading.rate : reading.smoothed.value_or(0.));
    const int intervals = std::clamp(int(pixels / 26.), 2, 8);
    const double top = rate > 0. ? rate * 1.08 : 1.;
    const double step = FrontierNiceNumericStep(top / intervals);
    return {0., std::ceil(top / step) * step, step};
}

void NetworkSeriesChart::paintBand(QPainter& painter, const QRectF& band, const FrontierGraphView& view, const Axis& axis,
                                   const std::vector<SeriesColumn>& columns, const QColor& colour, bool stepped,
                                   const std::function<double(std::size_t)>& timeAt, bool rateLabels) const
{
    const auto mapY = [&](double value) { return band.bottom() - (value - axis.low) * band.height() / (axis.high - axis.low); };
    const auto columnX = [&](const SeriesColumn& column) {
        // A column holding one value is drawn at that value's own time.
        return column.count == 1
            ? band.left() + (timeAt(column.firstIndex) - view.minTimeMs) * band.width() / (view.maxTimeMs - view.minTimeMs)
            : band.left() + column.column + .5;
    };

    painter.setFont(ChartTextFont(TextPx));
    const int precision = std::clamp(int(std::ceil(-std::log10(axis.step))), 0, 6);
    const auto count = qRound((axis.high - axis.low) / axis.step);
    const double first = std::ceil(axis.low / axis.step - 1.e-8);
    double lastY = band.bottom() + 18.;
    for (int tick = 0; tick <= count; ++tick) {
        const double value = (first + tick) * axis.step;
        const double y = mapY(value);
        if (y < band.top() - .1) continue;
        // Both series share the plot: the rate (left axis) draws the grid, the difficulty (right axis) only its ticks.
        painter.setPen(gridColor());
        if (rateLabels || compact_) painter.drawLine(QPointF(band.left(), y), QPointF(band.right(), y));
        else painter.drawLine(QPointF(band.right(), y), QPointF(band.right() + 4., y));
        if (lastY - y < 17.9) continue; // labels never touch; grid lines stay
        painter.setPen(colour);
        const auto label = compact_ ? QLocale(QLocale::English, QLocale::UnitedStates).toString(value, 'f', precision)
            : !rateLabels ? QString::number(value, 'f', precision)
            : value == 0. ? QString("0") : NetworkRateText(value).remove("pos/s").remove("≈ ").simplified();
        if (rateLabels || compact_) painter.drawText(QRectF(band.left() - 72., y - 9., 66., 18.), Qt::AlignRight | Qt::AlignVCenter, label);
        else painter.drawText(QRectF(band.right() + 8., y - 9., 64., 18.), Qt::AlignLeft | Qt::AlignVCenter, label);
        lastY = y;
    }

    painter.save();
    const double clipRight = compact_ ? width() : curvesEnd_;
    painter.setClipRect(band.adjusted(-3, -3, 3, 3) & QRectF(0, 0, clipRight, height()), Qt::IntersectClip);
    if (compact_ && compact_->style == CompactStyle::Bars) {
        const auto selected = compact_->selected ? compact_->selected : compact_->latest;
        const double barWidth = std::max(1., band.width() * .68 / std::max<std::size_t>(1, compact_->points.size()));
        for (const auto& column : columns) {
            const auto x = columnX(column);
            const double top = mapY(std::max(column.high, std::clamp(0., axis.low, axis.high)));
            const double bottom = mapY(std::min(column.low, std::clamp(0., axis.low, axis.high)));
            const bool hot = selected && column.firstIndex <= *selected && *selected <= column.lastIndex;
            auto fill = colour;
            fill.setAlphaF(hot ? .90 : .43);
            painter.setBrush(fill);
            fill.setAlphaF(hot ? 1. : .7);
            painter.setPen(QPen(fill, .8));
            const auto shape = QRectF(x - barWidth / 2., std::min(top, band.bottom() - 1.), barWidth, std::max(1., bottom - top));
            painter.drawRoundedRect(shape, std::min(2., barWidth / 3.), 2.);
        }
        painter.restore();
        return;
    }
    QPainterPath line, strokes, area;
    bool open = false;
    double previousX = 0., previousY = 0.;
    int visible = 0, singles = 0;
    for (const auto& column : columns) {
        const double x = columnX(column), firstY = mapY(column.first);
        if (open && !column.gapBefore) {
            if (stepped) line.lineTo(x, previousY);
            line.lineTo(x, firstY);
        } else {
            if (compact_) {
                if (open) {
                    area.lineTo(previousX, band.bottom());
                    area.closeSubpath();
                }
                area.moveTo(x, band.bottom());
            }
            line.moveTo(x, firstY);
        }
        if (compact_) area.lineTo(x, firstY);
        if (column.count > 1) {
            strokes.moveTo(x, mapY(column.low));
            strokes.lineTo(x, mapY(column.high));
            line.moveTo(x, mapY(column.last));
            if (compact_) area.lineTo(x, mapY(column.last));
        }
        previousX = x;
        previousY = mapY(column.last);
        open = true;
        if (column.column >= 0 && column.column < int(band.width())) {
            ++visible;
            singles += column.count == 1;
        }
    }
    auto faint = colour;
    faint.setAlphaF(.8);
    if (compact_ && open) {
        area.lineTo(previousX, band.bottom());
        area.closeSubpath();
        QLinearGradient tint(band.topLeft(), band.bottomLeft());
        auto top = colour, bottom = colour;
        top.setAlphaF(.30);
        bottom.setAlphaF(.035);
        tint.setColorAt(0., top);
        tint.setColorAt(1., bottom);
        painter.fillPath(area, tint);
    }
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(faint, 1.5));
    painter.drawPath(line);
    painter.setPen(QPen(colour, 1.6, Qt::SolidLine, Qt::RoundCap));
    painter.drawPath(strokes);
    if (!compact_ && singles > 0 && visible <= int(band.width() / 3.)) {
        // Room to tell values apart: each one is a dot of its own.
        const double radius = std::clamp(band.width() / std::max(1, visible) * .38, 1.4, 2.8);
        painter.setPen(Qt::NoPen);
        painter.setBrush(colour);
        for (const auto& column : columns)
            if (column.count == 1) painter.drawEllipse(QPointF(columnX(column), mapY(column.first)), radius, radius);
    }
    painter.restore();
}

QRectF NetworkSeriesChart::compactPlot() const
{
    return QRectF(rect()).adjusted(53., 22., -7., -18.);
}

void NetworkSeriesChart::paintCompact(QPainter& painter)
{
    const auto& series = *compact_;
    const auto plot = compactPlot();
    const auto font = ChartTextFont(TextPx - 1);
    painter.setFont(font);
    if (!series.latest || plot.width() < 3. || plot.height() < 3.) {
        painter.setPen(textColor());
        painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("—"));
        setProperty("pgn_compact_chart_point", QStringLiteral("—"));
        return;
    }

    const auto begin = series.bounds.minTimeMs, end = series.bounds.maxTimeMs;
    const auto xAt = [&series](std::size_t i) { return double(series.points[i].timeMs); };
    const auto yAt = [&series](std::size_t i) { return series.points[i].value.value_or(Absent); };
    const auto mapX = [&](double value) { return plot.left() + (value - begin) * plot.width() / (end - begin); };
    const auto date = [this](double value) { return chartDate(value, utc_); };
    const QFontMetricsF metrics(font);
    const auto ticks = fitTimeAxisTicks(begin, end, plot.left(), plot.width(), 2., width() - 2., metrics, date);
    for (const auto& tick : ticks) {
        const double x = mapX(tick.stamp);
        painter.setPen(gridColor());
        painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        painter.setPen(textColor());
        painter.drawText(QRectF(tick.left, plot.bottom() + 1., tick.width, 16.), Qt::AlignCenter, tick.label);
    }

    const auto low = series.bounds.minMerit, high = series.bounds.maxMerit;
    const double step = FrontierNiceNumericStep((high - low) / std::clamp(int(plot.height() / 20.), 2, 4));
    const auto columns = SeriesColumns(series.points.size(), xAt, yAt, begin, end, std::max(1, int(plot.width())));
    paintBand(painter, plot, series.bounds, {low, high, step}, columns, series.colour, false, xAt, false);

    const auto selected = series.selected.value_or(*series.latest);
    const auto value = series.points[selected].value;
    if (value && series.style == CompactStyle::Line) {
        const double x = mapX(xAt(selected));
        const double y = plot.bottom() - (*value - low) * plot.height() / (high - low);
        painter.setPen(QPen(series.colour, .8, Qt::DotLine));
        painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        painter.setPen(Qt::NoPen);
        painter.setBrush(series.colour);
        painter.drawEllipse(QPointF(x, y), 3., 3.);
    }
    const auto number = value ? QLocale(QLocale::English, QLocale::UnitedStates).toString(*value, 'g', 12) : QStringLiteral("—");
    const double span = end - begin;
    const char* timeFormat = span < 60000. ? "HH:mm:ss" : span < 86400000. ? "HH:mm" : "d MMM HH:mm";
    const QString readout = dateText(utc_, xAt(selected), timeFormat)
                           + QStringLiteral(" · ") + number;
    setProperty("pgn_compact_chart_point", readout);
    painter.setPen(series.colour);
    painter.setFont(ChartTextFont(TextPx, true));
    painter.drawText(QRectF(3, 0, width() - 8., 17.), Qt::AlignRight | Qt::AlignVCenter,
                     QFontMetricsF(painter.font()).elidedText(readout, Qt::ElideLeft, width() - 8.));
}

void NetworkSeriesChart::inspectCompact(double x)
{
    auto& series = *compact_;
    const auto plot = compactPlot();
    if (series.points.empty() || plot.width() <= 0.) return;
    const double t = motion::between(series.bounds.minTimeMs, series.bounds.maxTimeMs,
                                    std::clamp((x - plot.left()) / plot.width(), 0., 1.));
    const auto after = std::lower_bound(series.points.begin(), series.points.end(), t,
                                       [](const auto& point, double time) { return point.timeMs < time; });
    auto closest = after;
    if (after != series.points.begin()
        && (after == series.points.end() || t - (after - 1)->timeMs <= after->timeMs - t)) --closest;
    const auto i = std::size_t(closest - series.points.begin());
    if (series.selected != i) {
        series.selected = i;
        update();
    }
}

void NetworkSeriesChart::paintEvent(QPaintEvent* event)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (compact_) return paintCompact(painter);
    if (arrival_.moving() && !view_ && !hover_ && hasData() && layout().bands().height() >= 8.) return paintArrival(painter, event->region());
    whole_ = withoutNew_ = asBefore_ = {};
    paintChart(painter, Layer::Whole);
}

// The part of the graph that a movement paints: all the curves while they slide, then their right end.
QRect NetworkSeriesChart::arrivalPart(double since) const
{
    const auto area = layout();
    const auto bands = area.bands();
    const auto time = visibleView();
    const double left = since < SlideMs + 60 ? bands.left()
                                             : bands.left() + (before_.last - time.minTimeMs) * bands.width() / (time.maxTimeMs - time.minTimeMs);
    return QRectF(QPointF(left - 24., area.rate.top() - 4.), QPointF(bands.right() + 20., area.merit.bottom() + RailPx + AxisPx - 2.))
        .toAlignedRect().intersected(rect().adjusted(3, 0, -3, 0));
}

void NetworkSeriesChart::paintArrival(QPainter& painter, const QRegion& region)
{
    const auto area = layout();
    const auto bands = area.bands();
    const auto time = visibleView();
    const double since = arrival_.at() * ArrivalMs, ratio = devicePixelRatioF(), span = time.maxTimeMs - time.minTimeMs;
    const auto mapX = [&](double value) { return bands.left() + (value - time.minTimeMs) * bands.width() / span; };
    const auto part = arrivalPart(0.);
    if (whole_.isNull() || whole_.size() != (QSizeF(size()) * ratio).toSize()) {
        const auto picture = [&](Layer layer) {
            QPixmap out((QSizeF(size()) * ratio).toSize());
            out.setDevicePixelRatio(ratio);
            out.fill(surface());
            QPainter p(&out);
            p.setRenderHint(QPainter::Antialiasing);
            // Of the graph as it was, only what leaves at the left is still needed.
            if (layer == Layer::Before) p.setClipRect(QRectF(bands.left() - 2., 0., std::max(0., bands.right() - mapX(before_.view.maxTimeMs)) + 6., height()));
            paintChart(p, layer);
            return out;
        };
        asBefore_ = picture(Layer::Before);
        withoutNew_ = picture(Layer::WithoutNew);
        whole_ = picture(Layer::Whole);
    }
    if (!region.subtracted(part).isEmpty()) paintChart(painter, Layer::Whole);
    painter.save();
    painter.setClipRect(part);
    painter.drawPixmap(0, 0, withoutNew_);
    // Where a picture of the curves stands while the time slides.
    const QRectF curves(bands.left(), area.rate.top(), bands.width(), area.merit.bottom() + RailPx - area.rate.top());
    const QRectF source(curves.topLeft() * ratio, curves.size() * ratio);
    const double slid = motion::soft(since / SlideMs);
    const double first = motion::between(before_.view.minTimeMs, time.minTimeMs, slid), last = motion::between(before_.view.maxTimeMs, time.maxTimeMs, slid);
    const auto place = [&](const FrontierGraphView& view) {
        const double left = bands.left() + (view.minTimeMs - first) * bands.width() / (last - first);
        const double right = bands.left() + (view.maxTimeMs - first) * bands.width() / (last - first);
        return QRectF(left, curves.top(), right - left, curves.height());
    };
    const auto now = place(time);
    if (since < SlideMs) {
        painter.save();
        painter.setClipRect(curves, Qt::IntersectClip);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, std::abs(now.width() - curves.width()) > .5);
        painter.drawPixmap(place(before_.view), asBefore_, source);
        painter.drawPixmap(now, withoutNew_, source);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(frameColor());
        painter.setBrush(Qt::NoBrush);
        if (difficulty_) painter.drawRect(area.merit);
        if (upper()) painter.drawRect(area.rate);
        painter.restore();
    }
    // The new piece of the curves is uncovered.
    if (const double drawn = motion::soft(motion::part(since, SlideMs / 2, OpensMs)); drawn > 0.) {
        const double reach = motion::between(mapX(before_.last) + 2., bands.right() + 20., drawn);
        const double seen = now.left() + (reach - bands.left()) * now.width() / bands.width();
        painter.save();
        painter.setClipRect(QRectF(QPointF(part.left(), part.top()), QPointF(seen, area.merit.bottom() + 2.)), Qt::IntersectClip);
        if (since < SlideMs) painter.drawPixmap(now, whole_, source);
        else painter.drawPixmap(0, 0, whole_);
        painter.restore();
    }
    // Each curve lights up where its new value lands: the thread that is drawn carries a light, which opens in one ring.
    if (since >= SlideMs / 2) {
        const auto newest = newestInView();
        const auto lands = [&](const QRectF& band, const Axis& axis, double timeMs, double value, const QColor& color) {
            const QPointF at(mapX(timeMs), band.bottom() - (value - axis.low) * band.height() / (axis.high - axis.low));
            if (!std::isfinite(at.y())) return;
            motion::drawGlow(painter, at, 22., color, .95 * motion::bump(since, SlideMs * .9, ArrivalMs));
            material::ripple(painter, at, 4., 18., color, motion::part(since, OpensMs - 60., ArrivalMs - 80.), 1.8);
            motion::drawGlow(painter, at, 5., QColor("#ffffff"), .9 * motion::bump(since, SlideMs, OpensMs + 420.));
        };
        if (difficulty_ && newest.block && !std::isnan(blocks_[*newest.block].value))
            lands(area.merit, meritAxis(time, area.merit.height()), blocks_[*newest.block].timeMs, blocks_[*newest.block].value, meritColor());
        if (power_ && newest.reading && readings_[*newest.reading].rate && readings_[*newest.reading].timeMs > before_.last)
            lands(area.rate, rateAxis(area.rate.height()), readings_[*newest.reading].timeMs, *readings_[*newest.reading].rate, rateColor());
    }
    // The dot of the block opens where it falls, with one ring.
    if (rail_ && since >= OpensMs && before_.height > 0) {
        const double opens = motion::soft(motion::part(since, OpensMs, OpensMs + 350)), ring = motion::part(since, OpensMs, ArrivalMs);
        for (auto block = blocks_.rbegin(); block != blocks_.rend() && block->height > before_.height; ++block) {
            const QPointF at(mapX(block->timeMs), area.merit.bottom() + RailPx / 2. + 1.);
            QPainterPath open;
            open.addEllipse(at, 5.5 * opens, 5.5 * opens);
            painter.save();
            painter.setClipPath(open, Qt::IntersectClip);
            painter.drawPixmap(0, 0, whole_);
            painter.restore();
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(motion::faded(railColor(), .7 * (1. - ring)), 1.4));
            painter.drawEllipse(at, 4. + ring * 12., 4. + ring * 12.);
        }
    }
    painter.restore();
}

void NetworkSeriesChart::paintChart(QPainter& painter, Layer layer)
{
    const auto area = layout();
    painter.setPen(frameColor());
    painter.setBrush(surface());
    painter.drawRoundedRect(area.card, 8, 8);
    const auto bands = area.bands();
    setProperty("pgn_network_chart_info", QString{});
    if (bands.width() < 8. || bands.height() < 8.) return;
    // What this frame shows: the values under the pointer, or the newest ones. The pointer itself is left as it is.
    const bool atRest = !hover_ && drag_ == Drag::None;
    if (atRest) {
        const auto newest = newestInView();
        if (newest.sample || newest.block || newest.reading) hover_ = newest;
    }
    const auto restore = qScopeGuard([this, atRest] { if (atRest) hover_.reset(); });
    if (!hasData()) {
        setProperty("pgn_rate_plot_bounds", QVariantList{});
        setProperty("pgn_merit_plot_bounds", QVariantList{});
        setProperty("pgn_network_chart_geometry", QJsonArray{});
        painter.setPen(textColor());
        painter.setFont(ChartTextFont(TextPx + 2));
        painter.drawText(bands.adjusted(8, 0, -8, 0), Qt::AlignCenter | Qt::TextWordWrap,
                         "No blocks to draw yet.\nThe graph fills in as soon as the node has read the first blocks.");
        return;
    }

    const auto time = layer == Layer::Before ? before_.view : visibleView();
    const double span = time.maxTimeMs - time.minTimeMs;
    const int pixels = std::max(1, int(bands.width()));
    const auto merit = meritAxis(time, area.merit.height());
    const auto rate = rateAxis(area.rate.height());
    const auto mapX = [&](double value) { return bands.left() + (value - time.minTimeMs) * bands.width() / span; };
    curvesEnd_ = layer == Layer::WithoutNew ? mapX(before_.last) + 2. : 1.e9;
    const auto meritData = meritColumns(time, pixels, true);
    const auto rateData = rateColumns(time, pixels, true);
    const auto meritShown = valuesInView(meritData, pixels), rateShown = valuesInView(rateData, pixels);

    // The title says what each axis shows and how many real values it is showing.
    const QFont text = ChartTextFont(TextPx), strong = ChartTextFont(TextPx, true);
    const QFontMetricsF metrics(text);
    // The info line (Alex, 13 Dec 2026: "je préfère ça aux infobulles", and it must stand out): the values under the
    // pointer, each in the colour of its curve; without a pointer, what each mark is and how many real values are shown.
    {
        const QRectF line(area.card.left() + 8., area.card.top() + 5., area.card.width() - 16., InfoRowPx);
        painter.setPen(QPen(QColor("#2c6b66"), 1.));
        painter.setBrush(QColor("#0c2a2c"));
        painter.drawRoundedRect(line, 6., 6.);
        struct Part { QString text; QColor colour; bool strong; };
        std::vector<Part> parts;
        QString title;
        const auto rows = hover_ ? hoverRows(title) : std::vector<ChartBubbleRow>{};
        if (!title.isEmpty()) {
            parts.push_back({title, QColor("#e8f4f2"), true});
            for (const auto& row : rows) {
                if (row.label == "Exact target" || row.label == "In this pixel") continue;
                parts.push_back({"  ·  " + row.label + " ", quietColor(), false});
                parts.push_back({row.value, row.color, true});
            }
        } else {
            if (power_) {
                parts.push_back({"●", rateColor(), true});
                parts.push_back({QString(" Network power · %1 readings   ").arg(QLocale::c().toString(qulonglong(rateShown))), quietColor(), false});
            }
            if (smooth_) {
                parts.push_back({"━", smoothColor(), true});
                parts.push_back({" 1 h rolling average   ", quietColor(), false});
            }
            if (difficulty_) {
                parts.push_back({"━", meritColor(), true});
                parts.push_back({QString(" Difficulty · %1 blocks in view   ").arg(QLocale::c().toString(qulonglong(meritShown))), quietColor(), false});
            }
            if (rail_) {
                parts.push_back({"●", railColor(), true});
                parts.push_back({" Blocks · point at one to read it", quietColor(), false});
            }
        }
        QString said;
        for (const auto& part : parts) said += part.text;
        setProperty("pgn_network_chart_info", said);
        const QFont info = ChartTextFont(TextPx + 1), infoStrong = ChartTextFont(TextPx + 1, true);
        double x = line.left() + 10.;
        const double end = line.right() - 10.;
        for (const auto& part : parts) {
            painter.setFont(part.strong ? infoStrong : info);
            const QFontMetricsF partMetrics(painter.font());
            const QString shown = partMetrics.elidedText(part.text, Qt::ElideRight, std::max(0., end - x));
            if (shown.isEmpty()) break;
            painter.setPen(part.colour);
            painter.drawText(QRectF(x, line.top(), end - x, line.height()), Qt::AlignLeft | Qt::AlignVCenter, shown);
            x += partMetrics.horizontalAdvance(shown);
            if (shown != part.text) break;
        }
    }

    // One time axis for both bands. Alex, 18 Dec 2026 (« Les graduations de la difficulté sont superposées »):
    // every label is measured and the step is the first round one that keeps 8 px between labels
    // (src/ui/time_axis_ticks.h, the c5725755 "shown only when they fit, measured" rule).
    const auto date = [this](double value) { return chartDate(value, utc_); };
    const double labelBoundLeft = area.card.left() + 2., labelBoundRight = area.card.right() - 2.;
    auto axisTicks = fitTimeAxisTicks(time.minTimeMs, time.maxTimeMs, bands.left(), bands.width(),
                                      labelBoundLeft, labelBoundRight, metrics, date);
    if (axisTicks.size() < 2) {
        // A view shorter than its first round step: the former border marks, labels measured the same way.
        const bool crossesDay = date(time.minTimeMs).date() != date(time.maxTimeMs).date();
        const QString format = span >= 2. * 86400000. ? "dd MMM" : crossesDay ? "dd MMM HH:mm" : span < 3600000. ? "HH:mm:ss" : "HH:mm";
        const double labelWidth = metrics.horizontalAdvance(date(time.maxTimeMs).toString(format)) + 8.;
        const double stepMs = FrontierNiceTimeStepMs(span / std::max(2., std::floor(bands.width() / (labelWidth + 8.))));
        std::vector<double> roundedTimes;
        const double first = std::ceil(time.minTimeMs / stepMs - 1.e-9) * stepMs;
        for (double stamp = first; stamp <= time.maxTimeMs; stamp += stepMs) roundedTimes.push_back(stamp);
        axisTicks.clear();
        QString previous;
        for (const double stamp : FrontierBorderTicks(time.minTimeMs, time.maxTimeMs, std::move(roundedTimes), bands.width(), labelWidth)) {
            const auto label = date(stamp).toString(format);
            if (label == previous) continue;
            previous = label;
            axisTicks.push_back({stamp, label, 0., 0.});
        }
        placeTimeAxisLabels(axisTicks, time.minTimeMs, time.maxTimeMs, bands.left(), bands.width(), labelBoundLeft, labelBoundRight, metrics);
    }
    QVariantList displayedTicks;
    QJsonArray labelBoxes;
    painter.setFont(text);
    for (const auto& tick : axisTicks) {
        const double x = mapX(tick.stamp);
        painter.setPen(gridColor());
        painter.drawLine(QPointF(x, area.rate.top()), QPointF(x, area.merit.bottom() + RailPx - 4.));
        painter.setPen(textColor());
        painter.drawText(QRectF(tick.left, area.merit.bottom() + RailPx + 2., tick.width, 18.), Qt::AlignHCenter | Qt::AlignVCenter, tick.label);
        displayedTicks.append(tick.stamp);
        labelBoxes.append(QJsonObject{{"label", tick.label}, {"left", tick.left}, {"width", tick.width}});
    }
    setProperty("pgn_network_chart_time_labels", labelBoxes);

    if (difficulty_) paintBand(painter, area.merit, time, merit, meritData, meritColor(), true,
              [this](std::size_t index) { return meritTime(index); }, false);
    if (upper()) paintBand(painter, area.rate, time, rate, power_ ? rateData : std::vector<SeriesColumn>{}, rateColor(), false,
              [this](std::size_t index) { return readings_[index].timeMs; }, true);

    qint64 measured = 0, estimated = 0;
    QPainterPath smoothed;
    bool open = false;
    for (const auto& reading : readings_) {
        if (!reading.rate) {
            open = false;
            continue;
        }
        ++measured;
        if (!smooth_ || !reading.smoothed) continue;
        ++estimated;
        const QPointF point(mapX(reading.timeMs),
                            area.rate.bottom() - (*reading.smoothed - rate.low) * area.rate.height() / (rate.high - rate.low));
        if (open && reading.rateContinues) smoothed.lineTo(point);
        else smoothed.moveTo(point);
        open = true;
    }
    if (smooth_) {
        painter.save();
        painter.setClipRect(area.rate & QRectF(0, 0, curvesEnd_, height()), Qt::IntersectClip);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(smoothColor(), 1.4, Qt::DashLine));
        painter.drawPath(smoothed);
        painter.restore();
    }
    const auto firstRead = std::find_if(readings_.cbegin(), readings_.cend(), [](const Reading& reading) { return reading.rate.has_value(); });
    if (!upper()) {
    } else if (firstRead == readings_.cend()) {
        painter.setPen(quietColor());
        painter.drawText(area.rate.adjusted(8, 0, -8, 0), Qt::AlignCenter | Qt::TextWordWrap,
                         "Network power: no reading.\nIt comes with the list of tickets.");
    } else if (time.minTimeMs < firstRead->timeMs) {
        // Older than the tickets read so far: difficulty is known block by block, the power is not.
        const double edge = std::min(area.rate.right(), mapX(firstRead->timeMs));
        const QRectF empty(area.rate.left(), area.rate.top(), edge - area.rate.left(), area.rate.height());
        if (empty.width() > 150.) {
            painter.setPen(quietColor());
            painter.drawText(empty.adjusted(8, 0, -8, 0), Qt::AlignCenter | Qt::TextWordWrap,
                             QString("No reading before %1.\nTickets are read for the last 7 days.").arg(dateText(utc_, firstRead->timeMs, "d MMM HH:mm")));
        }
    }

    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(frameColor());
    painter.setBrush(Qt::NoBrush);
    if (difficulty_) painter.drawRect(area.merit);
    if (upper()) painter.drawRect(area.rate);
    painter.setRenderHint(QPainter::Antialiasing);

    // The block rail (mockup v5): every block found in view, under the difficulty; point at one to read it.
    if (rail_) {
        const double y = area.merit.bottom() + RailPx / 2. + 1.;
        painter.setPen(Qt::NoPen);
        auto dot = railColor();
        dot.setAlphaF(.8);
        painter.setBrush(dot);
        double lastX = -1.e9;
        for (const auto& block : blocks_) {
            if (block.timeMs < time.minTimeMs || block.timeMs > time.maxTimeMs) continue;
            const double x = mapX(block.timeMs);
            if (layer != Layer::Whole && before_.height > 0 && block.height > before_.height) break;
            if (x - lastX < 3.) continue;
            painter.drawEllipse(QPointF(x, y), 2.6, 2.6);
            lastX = x;
        }
        if (hover_ && hover_->block && layer == Layer::Whole) {
            painter.setBrush(QColor("#ffffff"));
            painter.drawEllipse(QPointF(mapX(blocks_[*hover_->block].timeMs), y), 4.5, 4.5);
        }
    }

    if (!area.overview.isEmpty()) {
        // The whole period in small, with the part on screen framed; drag the frame to move.
        const auto full = fullView();
        const int stripPixels = std::max(1, int(area.overview.width()));
        const auto strip = meritColumns(full, stripPixels, false);
        double low = std::numeric_limits<double>::infinity(), high = -low;
        for (const auto& column : strip) {
            low = std::min(low, column.low);
            high = std::max(high, column.high);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#041118"));
        painter.drawRect(area.overview);
        if (low <= high) {
            const double range = std::max(high - low, 1.e-9);
            const auto y = [&](double value) { return area.overview.bottom() - 3. - (value - low) / range * (area.overview.height() - 6.); };
            auto faint = meritColor();
            faint.setAlphaF(.75);
            painter.setPen(QPen(faint, 1.));
            QPainterPath outline;
            bool begun = false;
            for (const auto& column : strip) {
                const double x = area.overview.left() + column.column + .5;
                if (begun) outline.lineTo(x, y(column.first));
                else outline.moveTo(x, y(column.first));
                if (column.count > 1) {
                    outline.moveTo(x, y(column.low));
                    outline.lineTo(x, y(column.high));
                    outline.moveTo(x, y(column.last));
                }
                begun = true;
            }
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(outline);
        }
        const double fullSpan = full.maxTimeMs - full.minTimeMs;
        const QRectF window(area.overview.left() + (time.minTimeMs - full.minTimeMs) / fullSpan * area.overview.width(), area.overview.top(),
                            std::max(3., span / fullSpan * area.overview.width()), area.overview.height());
        auto veil = rateColor();
        veil.setAlphaF(view_ ? .14 : 0.);
        painter.setBrush(veil);
        painter.setPen(QPen(view_ ? rateColor() : frameColor(), 1.));
        painter.drawRect(window.intersected(area.overview));
        // Unexplained, this strip read as "an orange box under the graph" (Alex, 9 Dec): say what it is.
        auto caption = font();
        caption.setPixelSize(10);
        painter.setFont(caption);
        auto ink = frameColor();
        ink.setAlphaF(.95);
        painter.setPen(ink);
        painter.drawText(area.overview.adjusted(6., 0., -6., 0.), Qt::AlignRight | Qt::AlignVCenter,
                         view_ ? QStringLiteral("Whole period (difficulty) · drag the frame to move the view")
                               : QStringLiteral("Whole period (difficulty) · zoom the graph with the wheel to move a frame here"));
    }

    setProperty("pgn_rate_plot_bounds", QVariantList{time.minTimeMs, time.maxTimeMs, rate.low, rate.high});
    setProperty("pgn_merit_plot_bounds", QVariantList{time.minTimeMs, time.maxTimeMs, merit.low, merit.high});
    setProperty("pgn_network_chart_time_ticks", displayedTicks);
    QJsonObject geometry = rectJson(bands);
    geometry.insert("merit_band", rectJson(area.merit));
    geometry.insert("rate_band", rectJson(area.rate));
    if (!area.overview.isEmpty()) geometry.insert("overview", rectJson(area.overview));
    geometry.insert("horizontal_ticks", qint64(displayedTicks.size()));
    geometry.insert("samples", qint64(samples_.size()));
    geometry.insert("raw_points", measured);
    geometry.insert("smoothed_points", estimated);
    geometry.insert("blocks", qint64(blocks_.size()));
    geometry.insert("merit_source", blockDifficulty() ? "blocks" : "samples");
    geometry.insert("merit_values_in_view", qint64(meritShown));
    geometry.insert("rate_values_in_view", qint64(rateShown));
    geometry.insert("axis_font_px", TextPx);
    geometry.insert("upper_axis", "Target difficulty (merit)");
    geometry.insert("lower_axis", "Network power (positions/s)");
    geometry.insert("left_axis", "Network power (positions/s)");
    geometry.insert("right_axis", "Target difficulty (merit)");
    setProperty("pgn_network_chart_geometry", QJsonArray{geometry});

    if (layer == Layer::Whole) paintHover(painter, area, time, merit, rate);
}

NetworkSeriesChart::Hover NetworkSeriesChart::hoverAt(const Layout& area, const QPointF& position) const
{
    Hover found;
    const auto bands = area.bands();
    const bool onRail = rail_ && position.y() > area.merit.bottom() && position.y() <= area.merit.bottom() + RailPx
                        && position.x() >= bands.left() && position.x() <= bands.right();
    if (!hasData() || (!bands.contains(position) && !onRail)) return found;
    const auto visible = visibleView();
    const double at = visible.minTimeMs + (position.x() - bands.left()) / bands.width() * (visible.maxTimeMs - visible.minTimeMs);
    found.timeMs = at;
    const auto inside = [&](double timeMs) { return timeMs >= visible.minTimeMs && timeMs <= visible.maxTimeMs; };
    if (!samples_.empty()) {
        auto next = std::lower_bound(samples_.begin(), samples_.end(), at, [](const Sample& point, double time) { return point.timeMs < time; });
        if (next == samples_.end() || (next != samples_.begin() && at - (next - 1)->timeMs < next->timeMs - at)) --next;
        if (inside(next->timeMs)) found.sample = std::size_t(next - samples_.begin());
    }
    if (!readings_.empty()) {
        auto next = std::lower_bound(readings_.begin(), readings_.end(), at, [](const Reading& point, double time) { return point.timeMs < time; });
        if (next == readings_.end() || (next != readings_.begin() && at - (next - 1)->timeMs < next->timeMs - at)) --next;
        if (inside(next->timeMs)) found.reading = std::size_t(next - readings_.begin());
    }
    if (!blocks_.empty()) {
        std::size_t index = SeriesLowerBound(blocks_.size(), [this](std::size_t i) { return blocks_[i].timeMs; }, at);
        if (index == blocks_.size() || (index > 0 && at - blocks_[index - 1].timeMs < blocks_[index].timeMs - at)) --index;
        // The nearest block that has a difficulty: an absent one is never read as zero.
        for (std::size_t offset = 0; offset < blocks_.size(); ++offset) {
            const bool below = index >= offset, above = index + offset < blocks_.size();
            if (!below && !above) break;
            if (below && blocks_[index - offset].value == blocks_[index - offset].value) {
                if (inside(blocks_[index - offset].timeMs)) found.block = index - offset;
                break;
            }
            if (above && blocks_[index + offset].value == blocks_[index + offset].value) {
                if (inside(blocks_[index + offset].timeMs)) found.block = index + offset;
                break;
            }
        }
    }
    if (onRail) {
        found.sample.reset();
        found.reading.reset();
    }
    return found;
}

NetworkSeriesChart::Hover NetworkSeriesChart::newestInView() const
{
    Hover found;
    if (!hasData()) return found;
    const auto visible = visibleView();
    // The last value placed at or before the right edge, if it is in view.
    double edge = visible.maxTimeMs;
    const auto last = [&](std::size_t count, const auto& timeAt, const auto& usable) -> std::optional<std::size_t> {
        std::size_t index = SeriesLowerBound(count, timeAt, std::nextafter(edge, std::numeric_limits<double>::max()));
        while (index > 0 && timeAt(index - 1) >= visible.minTimeMs)
            if (usable(--index)) return index;
        return std::nullopt;
    };
    const auto any = [](std::size_t) { return true; };
    found.sample = last(samples_.size(), [this](std::size_t i) { return samples_[i].timeMs; }, any);
    found.block = last(blocks_.size(), [this](std::size_t i) { return blocks_[i].timeMs; },
                       [this](std::size_t i) { return blocks_[i].value == blocks_[i].value; });
    // The banner bears the hour of the block: the power it shows is the one of that hour, not a later one.
    if (found.block) edge = blocks_[*found.block].timeMs;
    found.reading = last(readings_.size(), [this](std::size_t i) { return readings_[i].timeMs; },
                         [this](std::size_t i) { return bool(readings_[i].rate); });
    found.timeMs = found.block ? blocks_[*found.block].timeMs : found.sample ? samples_[*found.sample].timeMs
                 : found.reading ? readings_[*found.reading].timeMs : visible.maxTimeMs;
    return found;
}

void NetworkSeriesChart::publishHover()
{
    if (!hover_ || (!hover_->sample && !hover_->block && !hover_->reading)) {
        setProperty("pgn_network_chart_hover", QJsonObject{});
        setProperty("pgn_network_chart_hover_text", QString{});
        return;
    }
    QJsonObject observation;
    if (hover_->sample) {
        const auto& sample = samples_[*hover_->sample];
        observation = sample.source;
        observation.insert("sample_index", qint64(*hover_->sample));
    }
    if (hover_->reading) {
        // visible_rate is always the reading; its average is published beside it.
        const auto& reading = readings_[*hover_->reading];
        if (reading.rate) observation.insert("visible_rate", *reading.rate);
        if (smooth_ && reading.smoothed) {
            observation.insert("smoothed_rate", *reading.smoothed);
            observation.insert("average_seconds", reading.averageSeconds);
        }
    }
    if (hover_->block) {
        const auto& block = blocks_[*hover_->block];
        observation.insert("block_height", block.height);
        observation.insert("block_difficulty", exactMerit(block.meritQ16, block.value));
        if (block.meritQ16 >= 0) observation.insert("block_merit_target_q16", block.meritQ16);
        if (block.blockTime >= 0) observation.insert("block_time", block.blockTime);
    }
    setProperty("pgn_network_chart_hover", observation);
    QString text;
    for (const auto& row : hoverRows(text)) text += "\n" + row.label + ": " + row.value;
    setProperty("pgn_network_chart_hover_text", text);
}

std::vector<ChartBubbleRow> NetworkSeriesChart::hoverRows(QString& title) const
{
    std::vector<ChartBubbleRow> rows;
    if (!hover_) return rows;
    const Sample* sample = hover_->sample ? &samples_[*hover_->sample] : nullptr;
    if (hover_->block) {
        const auto& block = blocks_[*hover_->block];
        title = QString("Block %1 · %2").arg(QLocale::c().toString(block.height),
                    dateText(utc_, block.blockTime >= 0 ? double(block.blockTime) * 1000. : block.timeMs));
        if (difficulty_) rows.push_back({"Difficulty", block.meritQ16 > 0 ? meritTargetText(block.meritQ16) : exactMerit(block.meritQ16, block.value), meritColor()});
        if (difficulty_ && block.meritQ16 >= 0) rows.push_back({"Exact target", QString("%1 / 65536").arg(block.meritQ16)});
        // What else shares this pixel column, so nothing hides behind the block named above.
        for (const auto& column : meritColumns(visibleView(), std::max(1, int(layout().bands().width())), false)) {
            if (!difficulty_ || column.firstIndex > *hover_->block || column.lastIndex < *hover_->block || column.count < 2) continue;
            rows.push_back({"In this pixel", QString("%1 blocks · %2 to %3").arg(column.count)
                                .arg(column.low, 0, 'f', 6).arg(column.high, 0, 'f', 6)});
            break;
        }
    } else if (sample) {
        title = QString("%1 · ledger %2").arg(dateText(utc_, sample->timeMs)).arg(sample->source.value("height").toInteger());
        if (difficulty_) rows.push_back({"Difficulty", meritTargetText(sample->source.value("merit_target_q16").toInteger()), meritColor()});
        if (difficulty_) rows.push_back({"Exact target", QString("%1 / 65536").arg(sample->source.value("merit_target_q16").toInteger())});
    }
    if (hover_->reading) {
        const auto& reading = readings_[*hover_->reading];
        if (title.isEmpty()) title = dateText(utc_, reading.timeMs);
        if (power_) rows.push_back({"Network power", networkPowerText(reading.rate), reading.rate ? rateColor() : quietColor()});
        if (smooth_ && reading.smoothed)
            rows.push_back({"Average", QString("%1 over %2").arg(networkPowerText(reading.smoothed), averageSpanText(reading.averageSeconds)), smoothColor()});
    }
    if (sample && power_) {
        // Audits are paid by blocks: their count over the last blocks is not a power.
        const auto window = sample->source.value("window_seconds").toInteger();
        if (sample->source.value("audited_positions").isString() && window > 0)
            rows.push_back({"Audited", QString("%1 over %2 to %3").arg(reportedRateText(sample->source.value("audited_positions").toString(), window), averageSpanText(double(window)), dateText(utc_, sample->timeMs, "HH:mm:ss"))});
    }
    return rows;
}

void NetworkSeriesChart::paintHover(QPainter& painter, const Layout& area, const FrontierGraphView& time, const Axis& merit, const Axis& rate)
{
    if (!hover_ || (!hover_->sample && !hover_->block && !hover_->reading)) return;
    const auto bands = area.bands();
    const auto mapX = [&](double value) { return bands.left() + (value - time.minTimeMs) * bands.width() / (time.maxTimeMs - time.minTimeMs); };
    const auto mapY = [](const QRectF& band, const Axis& axis, double value) {
        return band.bottom() - (value - axis.low) * band.height() / (axis.high - axis.low);
    };
    const auto marker = [&](const QRectF& band, const QPointF& at, const QColor& colour) {
        painter.save();
        painter.setClipRect(band.adjusted(-5, -5, 5, 5));
        painter.setPen(QPen(textColor(), 1, Qt::DashLine));
        painter.drawLine(QPointF(at.x(), band.top()), QPointF(at.x(), band.bottom()));
        painter.setBrush(surface());
        painter.setPen(QPen(colour, 2));
        painter.drawEllipse(at, 4., 4.);
        painter.restore();
    };

    // Each band marks its own nearest real value; the bubble names them exactly.
    QPointF anchor(mapX(hover_->timeMs), bands.center().y());
    const Sample* sample = hover_->sample ? &samples_[*hover_->sample] : nullptr;
    if (hover_->block) {
        const auto& block = blocks_[*hover_->block];
        anchor = QPointF(mapX(block.timeMs), mapY(area.merit, merit, block.value));
        if (difficulty_) marker(area.merit, anchor, meritColor());
    } else if (sample) {
        anchor = QPointF(mapX(sample->timeMs), mapY(area.merit, merit, sample->target));
        if (difficulty_) marker(area.merit, anchor, meritColor());
    }
    if (const Reading* reading = hover_->reading ? &readings_[*hover_->reading] : nullptr; reading && reading->rate) {
        const auto value = power_ ? reading->rate : smooth_ ? reading->smoothed : std::nullopt;
        const QPointF at(mapX(reading->timeMs), mapY(area.rate, rate, value.value_or(0.)));
        if (value) marker(area.rate, at, power_ ? rateColor() : smoothColor());
        if (!hover_->block) anchor.setY((anchor.y() + at.y()) / 2.);
    }
    // The values themselves are written in the info line above the chart (no bubble over the curves).
}

void NetworkSeriesChart::hoverAgain()
{
    if (!hover_) return;
    hover_ = hoverAt(layout(), hoverAt_);
    if (!hover_->sample && !hover_->block && !hover_->reading) hover_.reset();
    publishHover();
}

void NetworkSeriesChart::clearHover()
{
    if (!hover_) return;
    hover_.reset();
    publishHover();
    update();
}

void NetworkSeriesChart::notifyZoom()
{
    if (zoomChanged) zoomChanged(view_.has_value());
}

void NetworkSeriesChart::moveOverview(const Layout& area, double x)
{
    if (!view_) return;
    const auto full = fullView();
    const double centre = full.minTimeMs + std::clamp((x - area.overview.left()) / area.overview.width(), 0., 1.) * (full.maxTimeMs - full.minTimeMs);
    const double half = (view_->maxTimeMs - view_->minTimeMs) / 2.;
    auto next = *view_;
    next.minTimeMs = centre - half;
    next.maxTimeMs = centre + half;
    view_ = clampView(next);
    update();
}

void NetworkSeriesChart::mousePressEvent(QMouseEvent* event)
{
    if (compact_) return QWidget::mousePressEvent(event);
    const auto area = layout();
    if (event->button() == Qt::LeftButton && view_ && !area.overview.isEmpty() && area.overview.contains(event->position())) {
        drag_ = Drag::Overview;
        dragButton_ = event->button();
        setCursor(Qt::ClosedHandCursor);
        clearHover();
        moveOverview(area, event->position().x());
        event->accept();
        return;
    }
    if ((event->button() == Qt::RightButton || event->button() == Qt::LeftButton) && view_ && area.bands().contains(event->position())) {
        dragOrigin_ = event->position();
        dragView_ = visibleView();
        dragButton_ = event->button();
        drag_ = Drag::Pan;
        setCursor(Qt::ClosedHandCursor);
        clearHover();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void NetworkSeriesChart::mouseMoveEvent(QMouseEvent* event)
{
    if (compact_) return inspectCompact(event->position().x());
    const auto area = layout();
    if (drag_ == Drag::Overview) {
        moveOverview(area, event->position().x());
        event->accept();
        return;
    }
    if (drag_ == Drag::Pan) {
        const double ratio = (event->position().x() - dragOrigin_.x()) / std::max(1., area.bands().width());
        view_ = clampView(FrontierPanSingleGraphAxis(dragView_, true, ratio));
        update();
        event->accept();
        return;
    }
    const auto next = hoverAt(area, event->position());
    if (!next.sample && !next.block && !next.reading) {
        clearHover();
        return;
    }
    hoverAt_ = event->position();
    if (hover_ && hover_->sample == next.sample && hover_->block == next.block && hover_->reading == next.reading) return;
    hover_ = next;
    publishHover();
    update();
}

void NetworkSeriesChart::mouseReleaseEvent(QMouseEvent* event)
{
    if (compact_) return QWidget::mouseReleaseEvent(event);
    if (drag_ != Drag::None && event->button() == dragButton_) {
        drag_ = Drag::None;
        unsetCursor();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void NetworkSeriesChart::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (compact_) return QWidget::mouseDoubleClickEvent(event);
    if (view_ && layout().bands().contains(event->position())) {
        resetZoom();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void NetworkSeriesChart::keyPressEvent(QKeyEvent* event)
{
    if (!compact_ || compact_->points.empty()) return QWidget::keyPressEvent(event);
    auto& series = *compact_;
    auto index = series.selected.value_or(series.latest.value_or(0));
    switch (event->key()) {
    case Qt::Key_Home: index = 0; break;
    case Qt::Key_End: index = series.points.size() - 1; break;
    case Qt::Key_Left: if (index > 0) --index; break;
    case Qt::Key_Right: if (index + 1 < series.points.size()) ++index; break;
    default: return QWidget::keyPressEvent(event);
    }
    series.selected = index;
    update();
    event->accept();
}

void NetworkSeriesChart::wheelEvent(QWheelEvent* event)
{
    if (compact_) return event->ignore();
    const auto bands = layout().bands();
    if (meritSize() + samples_.size() < 2 || !bands.contains(event->position())) {
        event->ignore();
        return;
    }
    const double steps = event->pixelDelta().isNull() ? event->angleDelta().y() / 120. : event->pixelDelta().y() / 50.;
    if (steps != 0.) {
        clearHover();
        // Fluid zoom (Alex, 13 Dec 2026: "très fluides et pas par à-coups"): each notch moves a target, the view glides
        // to it in a few frames; notches given during the glide add up on the target.
        const auto from = zoomTarget_ ? *zoomTarget_ : visibleView();
        zoomTarget_ = clampView(FrontierZoomGraphView(from, (event->position().x() - bands.left()) / bands.width(), .5, steps, 1000.));
        // Tests read the landed view at once; a glide would let unrelated timers of the page run.
        if (property("pgn_network_chart_instant_zoom").toBool()) { setView(*zoomTarget_); zoomTarget_.reset(); event->accept(); return; }
        if (!zoomTimer_) {
            zoomTimer_ = new QTimer(this);
            zoomTimer_->setInterval(15);
            connect(zoomTimer_, &QTimer::timeout, this, [this] {
                if (!zoomTarget_) { zoomTimer_->stop(); return; }
                const auto now = visibleView();
                auto next = *zoomTarget_;
                const double span = next.maxTimeMs - next.minTimeMs;
                const bool close = std::abs(now.minTimeMs - next.minTimeMs) < span * .002
                                   && std::abs(now.maxTimeMs - next.maxTimeMs) < span * .002;
                if (!close) {
                    next.minTimeMs = now.minTimeMs + (next.minTimeMs - now.minTimeMs) * .35;
                    next.maxTimeMs = now.maxTimeMs + (next.maxTimeMs - now.maxTimeMs) * .35;
                }
                setView(next);
                if (close) { zoomTarget_.reset(); zoomTimer_->stop(); }
            });
        }
        zoomTimer_->start();
    }
    event->accept();
}

void NetworkSeriesChart::leaveEvent(QEvent* event)
{
    if (compact_) {
        compact_->selected.reset();
        update();
        return QWidget::leaveEvent(event);
    }
    clearHover();
    QWidget::leaveEvent(event);
}

bool NetworkSeriesChart::event(QEvent* event)
{
    if (event->type() == QEvent::UngrabMouse || event->type() == QEvent::Hide) {
        drag_ = Drag::None;
        unsetCursor();
    }
    return QWidget::event(event);
}
}
