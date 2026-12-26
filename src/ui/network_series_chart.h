#pragma once
#include <QPixmap>
#include <QTimer>
#include "ui/motion_marks.h"
#include "ui/render/graph_view.h"
#include "ui/render/series_columns.h"
#include "wallet/difficulty_history.h"
#include <QJsonObject>
#include <QWidget>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace pgn::ui {
struct ChartBubbleRow;
// "≈ 1.23M pos/s": a rate rounded for reading; exact figures come from reportedRateText.
QString NetworkRateText(double positionsPerSecond);

// Difficulty and network search rate, one band each, on one shared time axis.
//
// Nothing is averaged to fit the screen. Each column of pixels shows the first,
// last, lowest and highest value that falls in it (series_columns.h), so a
// one-block spike keeps its height at any zoom, and a column holding a single
// value shows it as a dot. The pointer reads the exact value back.
//
// Difficulty comes from every block when the node's header archive is given
// (setBlockDifficulty); otherwise from the Core's samples. The network power is
// what the cards at work compute (network_power.h), read at regular times: it
// never waits for a block. The snapshot carries it as "power", a list of
// {time, seconds since the reading before, rate or null}.
class NetworkSeriesChart final : public QWidget {
public:
    explicit NetworkSeriesChart(QWidget* parent = nullptr);

    struct CompactPoint {
        qint64 timeMs{};
        std::optional<double> value;
    };
    enum class CompactStyle { Line, Bars };
    // The single-band Home form uses the same columns, axes and point inspection.
    // An absent point keeps its place on the time axis and leaves a gap.
    void setCompactSeries(std::vector<CompactPoint> points, CompactStyle style, QColor colour = {}, bool zeroBaseline = false);
    // A caller with numbered events can own the animation instead of inferring it from a new snapshot.
    void setAutomaticArrivals(bool value);

    void setSnapshot(const QJsonObject& snapshot);
    void setBlockDifficulty(std::shared_ptr<const pgn::wallet::DifficultySeries> series);
    // An optional average drawn as a dashed line over the measured points; never instead of them.
    void setSmoothed(bool value);
    // The colours of the curves, and of their legend.
    static QColor rateColor() { return QColor("#69efc5"); }
    static QColor meritColor() { return QColor("#ffd166"); }
    static QColor smoothColor() { return QColor("#e8fffb"); }
    static QColor railColor() { return QColor("#9fb3b6"); }
    // What the legend's switches hide: power, smooth, difficulty, blocks. Each tier takes the room the other one leaves.
    void setHidden(const QSet<QString>& hidden);
    // Show the chain from its first block instead of the selected period.
    void setWholeChain(bool value);
    // Times written on the axis and in the bubble: this computer's time (default) or UTC.
    void setUtc(bool value);
    bool utc() const { return utc_; }
    // The time of the newest point, as placed on the axis (its block's own time when the blocks are known).
    double tipTimeMs() const { return samples_.empty() ? -1. : samples_.back().timeMs; }
    void resetZoom();

    std::function<void(bool)> zoomChanged;

    static constexpr int TextPx = 12;
    // Mockup v5 (Alex, 13 Dec 2026): info line, gap between the two tiers, block rail, time axis.
    static constexpr double InfoRowPx = 26., TierGapPx = 8., RailPx = 16., AxisPx = 24.;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void leaveEvent(QEvent*) override;
    bool event(QEvent*) override;

private:
    struct Sample {
        QJsonObject source;
        double timeMs{}, target{};
        double chainTimeMs{}; // the Core's median time past for this sample, kept when no block time is known
        qint64 height{-1};
    };
    struct Reading {
        double timeMs{};
        std::optional<double> rate, smoothed;
        double weightedSeconds{}, averageSeconds{};
        bool rateContinues{};
    };
    struct Block {
        double timeMs{}, value{}; // value is NaN when the block has no difficulty
        qint64 height{}, meritQ16{-1}, blockTime{-1};
        double medianMs{-1.}; // the chain's median time past at this block: a sample ending here carries it
    };
    struct Axis { double low{}, high{1.}, step{1.}; };
    struct Layout {
        QRectF card, merit, rate, overview;
        QRectF bands() const { return merit.united(rate); }
    };
    struct Hover {
        std::optional<std::size_t> sample, block, reading;
        double timeMs{};
    };
    enum class Drag { None, Pan, Overview };

    Layout layout() const;
    bool hasData() const { return !samples_.empty() || !blocks_.empty(); }
    bool blockDifficulty() const { return !blocks_.empty(); }
    FrontierGraphView fullView() const;
    FrontierGraphView visibleView() const { return view_ ? *view_ : fullView(); }
    FrontierGraphView clampView(FrontierGraphView view) const;
    void setView(const FrontierGraphView& view);
    Axis meritAxis(const FrontierGraphView& view, double pixels) const;
    Axis rateAxis(double pixels) const;
    std::vector<SeriesColumn> meritColumns(const FrontierGraphView& view, int pixels, bool neighbours) const;
    std::vector<SeriesColumn> rateColumns(const FrontierGraphView& view, int pixels, bool neighbours) const;
    double meritTime(std::size_t index) const;
    double meritValue(std::size_t index) const;
    std::size_t meritSize() const;
    void paintBand(QPainter&, const QRectF& band, const FrontierGraphView& view, const Axis& axis,
                   const std::vector<SeriesColumn>& columns, const QColor& colour, bool stepped,
                   const std::function<double(std::size_t)>& timeAt, bool rateLabels) const;
    void paintHover(QPainter&, const Layout&, const FrontierGraphView&, const Axis& merit, const Axis& rate);
    Hover hoverAt(const Layout&, const QPointF& position) const;
    // Without a pointer the newest point in view stays selected (Alex, 24 Dec 2026: « que par défaut, il y ait le dernier
    // point qui soit sélectionné », as in tab 02).
    Hover newestInView() const;
    // The exact values under the pointer, as shown in the bubble.
    std::vector<ChartBubbleRow> hoverRows(QString& title) const;
    void publishHover();
    void clearHover();
    void hoverAgain();
    void moveOverview(const Layout&, double x);
    void notifyZoom();
    void retime();
    QRectF compactPlot() const;
    void paintCompact(QPainter& painter);
    void inspectCompact(double x);

    std::vector<Sample> samples_;
    std::vector<Reading> readings_;
    std::vector<Block> blocks_;
    std::shared_ptr<const pgn::wallet::DifficultySeries> series_;
    std::optional<Hover> hover_;
    // A new block or a new reading (Alex, 24 Dec 2026, choice 25A): time slides one step to the left, the new piece of the
    // curves is drawn at the right edge, then the dot of the block opens. The info line has the new values at once.
    static constexpr int SlideMs = 600, OpensMs = 800, ArrivalMs = 1600;
    struct Shown { FrontierGraphView view; double last{}; qint64 height{-1}; double heightMs{}; bool known{}; };
    Shown shown() const;
    void arrives(const Shown& before);
    Shown before_;
    motion::Motion arrival_{this};
    motion::Pace pace_;
    // Drawing the graph is too long for thirty times a second. A movement draws it three times in all, on pictures, and
    // then only moves and uncovers them: as it was, without what is new, and as it is.
    enum class Layer { Whole, WithoutNew, Before };
    void paintChart(QPainter& painter, Layer layer);
    void paintArrival(QPainter& painter, const QRegion& region);
    QRect arrivalPart(double since) const;
    QPixmap whole_, withoutNew_, asBefore_;
    double curvesEnd_{1.e9};  // where the curves stop in the picture without what is new
    QPointF hoverAt_; // where the pointer is: the values under it stay on screen when a new reading arrives
    std::optional<FrontierGraphView> view_;
    std::optional<FrontierGraphView> zoomTarget_; // where a wheel zoom is gliding to
    QTimer* zoomTimer_{};
    FrontierGraphView dragView_;
    QPointF dragOrigin_;
    Qt::MouseButton dragButton_{Qt::NoButton};
    Drag drag_{Drag::None};
    qint64 displayedSpan_{};
    struct CompactSeries {
        std::vector<CompactPoint> points;
        CompactStyle style;
        QColor colour;
        FrontierGraphView bounds;
        std::optional<std::size_t> latest, selected;
    };
    std::optional<CompactSeries> compact_;
    bool automaticArrivals_{true};
    bool smooth_{}, wholeChain_{}, utc_{};
    bool power_{true}, difficulty_{true}, rail_{true};
    bool upper() const { return power_ || smooth_; }
};
}
