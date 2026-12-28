"""C30. Exercise the session tables, their headers and the bar painter without opening databases."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import ROOT, build


PROBE = r"""
#include "science/mining_results.h"
#include "ui/merit_palette.h"
#include "ui/counter_motion.h"
#include <QApplication>
#include <QGroupBox>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>
#include <iostream>
#include <memory>
#include <optional>

namespace pgn::ui {
@delegate@
struct Fixture : public QWidget {
    QTableWidget *gapStatistics_ = new QTableWidget(0, 2), *meritStatistics_ = new QTableWidget(0, 2);
    QLabel *gapTitle_ = nullptr, *meritTitle_ = nullptr;
    struct Scope { QString selectedScope() const { return "ticket"; } } scope_;
    Scope* sessionSummary_ = &scope_;
    QHash<QTableWidget*, std::shared_ptr<CounterMotion>> counts_;
    QJsonObject directPacket_;
    QString countedScope_;
    QString end_;
    quint32 minimum_ = 0;
    std::optional<double> target_, networkTarget_;
    @fit@
    @present@
    Fixture() {
        @headers@
        (new QVBoxLayout(this))->addWidget(statistics);
        for (auto *table : {gapStatistics_, meritStatistics_}) {
            auto counts = std::make_shared<CounterMotion>(table->viewport());
            table->setItemDelegateForColumn(1, new StatisticBarDelegate(table, counts.get()));
            counts_.insert(table, std::move(counts));
        }
    }
};

// Count the pixels painted on the centre line of a transparent, text-free cell: the bar is behind the label, the count in its own column.
int widthFor(double share)
{
    QTableWidget table;
    CounterMotion counts(table.viewport());
    QStandardItemModel model(1, 2);
    auto index = model.index(0, 0);
    model.setData(model.index(0, 1), share, StatisticBarRole);
    QImage image(500, 24, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QStyleOptionViewItem option;
    option.rect = image.rect();
    QPainter painter(&image);
    StatisticBarDelegate(&table, &counts).paint(&painter, option, index);
    painter.end();
    int width = 0;
    for (int x = 0; x < image.width(); ++x) width += qAlpha(image.pixel(x, 12)) > 0;
    return width;
}
}

#define REQUIRE(x) do { if (!(x)) { std::cerr << __LINE__ << " failed: " << #x << '\n'; return 1; } } while (0)
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    using namespace pgn::ui;
    Fixture view;
    pgn::science::MiningResults data;
    data.points = 501;
    data.atOrAboveTarget = 1;
    data.meritBands = {{26, 500}, {27, 0}};
    view.presentStatistics(data, {{100, 500}, {200, 1}, {300, 0}}, false, 28., true);
    auto *merit = view.meritStatistics_;
    auto *gaps = view.gapStatistics_;
    REQUIRE(merit->rowCount() == 3 && gaps->rowCount() == 4);
    REQUIRE(merit->item(2, 0)->text() == "≥ target");
    REQUIRE(merit->item(2, 1)->foreground().color() == QColor("#ffd700"));
    auto correct = [](QTableWidget *table, int row, qint64 count, qint64 maximum) {
        auto *cell = table->item(row, 1);
        const auto share = cell->data(StatisticBarRole);
        // The scale steps when the largest count doubles, not at every count.
        const auto scale = maximum ? std::exp2(std::ceil(std::log2(double(maximum) + 1))) - 1 : 0.;
        const auto expected = maximum ? std::log1p(double(count)) / std::log1p(scale) : 0.;
        return share.isValid() && cell->text() == QString::number(count)
            && cell->data(StatisticCountRole).toLongLong() == count
            && std::abs(share.toDouble() - expected) < 1e-12
            && std::abs(widthFor(share.toDouble()) - 500 * expected) <= 1.;
    };
    REQUIRE(correct(merit, 0, 500, 500) && correct(merit, 1, 0, 500) && correct(merit, 2, 1, 500));
    REQUIRE(correct(gaps, 0, 501, 501) && correct(gaps, 1, 500, 501));
    REQUIRE(correct(gaps, 2, 1, 501) && correct(gaps, 3, 0, 501));
    // One minimum gap for all: its line already tells the total, which has none of its own.
    view.presentStatistics(data, {{100, 501}, {200, 1}, {300, 0}}, false, 28., true);
    REQUIRE(gaps->rowCount() == 3 && gaps->item(0, 0)->text() == "≥ 100" && correct(gaps, 0, 501, 501));
    view.presentStatistics({}, {}, false, 28., true);
    REQUIRE(merit->rowCount() == 1 && gaps->rowCount() == 1);
    REQUIRE(correct(merit, 0, 0, 0) && correct(gaps, 0, 0, 0));
    QStringList labels;
    for (auto *label : view.findChildren<QLabel*>()) labels << label->text();
    REQUIRE(labels.contains("GAP SIZE · cumulative · log bars"));
    REQUIRE(labels.contains("MERIT · separate bands · log bars"));
    REQUIRE(view.gapTitle_->toolTip() == "GAP SIZE · cumulative · bars on a log scale");
    REQUIRE(view.meritTitle_->toolTip() == "MERIT · separate bands · bars on a log scale");
    return 0;
}
"""


def probe_source():
    source = (ROOT / 'src/ui/mining_results_view.cpp').read_text(encoding='utf-8')

    def between(start, end):
        i = source.index(start)
        return source[i:source.index(end, i)]

    # Compile the production statistics without the history readers or dashboard.
    code = PROBE.replace('@delegate@', between('constexpr int StatisticCountRole', 'class MiningResultsView'))
    code = code.replace('@fit@', between('void fitStatistics(', 'QColor color('))
    code = code.replace('@present@', between('void presentStatistics(', 'void presentStatisticsScope('))
    return code.replace('@headers@', between('auto* statistics=new QGroupBox', 'auto* divider='))


class SessionBarsTest(unittest.TestCase):
    def test_exact_values_and_logarithmic_widths(self):
        code = probe_source()
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            cpp = folder / 'c30.cpp'
            cpp.write_text(code, encoding='utf-8')
            exe, env = build(cpp, folder)
            subprocess.run([exe], cwd=d, env=env, check=True, timeout=30)
