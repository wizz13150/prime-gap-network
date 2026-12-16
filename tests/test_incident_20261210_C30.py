"""C30. Exercise the session tables, their headers and the bar painter without opening databases."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import ROOT, build


PROBE = r"""
#include "science/mining_results.h"
#include "ui/merit_palette.h"
#include <QApplication>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>
#include <iostream>

namespace pgn::ui {
@delegate@
struct Fixture : public QWidget {
    QTableWidget *gapStatistics_ = new QTableWidget(0, 2), *meritStatistics_ = new QTableWidget(0, 2);
    QString end_;
    quint32 minimum_ = 0;
    @fit@
    @present@
    Fixture() {
        @headers@
        (new QVBoxLayout(this))->addWidget(statistics);
        for (auto *table : {gapStatistics_, meritStatistics_})
            table->setItemDelegateForColumn(1, new StatisticBarDelegate(table));
    }
};

// Count the pixels painted on the centre line of a transparent, text-free cell.
int widthFor(double share)
{
    QStandardItemModel model(1, 1);
    auto index = model.index(0, 0);
    model.setData(index, share, StatisticBarRole);
    QImage image(500, 24, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QStyleOptionViewItem option;
    option.rect = image.rect();
    QPainter painter(&image);
    StatisticBarDelegate().paint(&painter, option, index);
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
        const auto expected = maximum ? std::log1p(double(count)) / std::log1p(double(maximum)) : 0.;
        return share.isValid() && cell->text() == QString::number(count)
            && cell->data(StatisticCountRole).toLongLong() == count
            && std::abs(share.toDouble() - expected) < 1e-12
            && std::abs(widthFor(share.toDouble()) - 500 * expected) <= 1.;
    };
    REQUIRE(correct(merit, 0, 500, 500) && correct(merit, 1, 0, 500) && correct(merit, 2, 1, 500));
    REQUIRE(correct(gaps, 0, 501, 501) && correct(gaps, 1, 500, 501));
    REQUIRE(correct(gaps, 2, 1, 501) && correct(gaps, 3, 0, 501));
    view.presentStatistics({}, {}, false, 28., true);
    REQUIRE(merit->rowCount() == 1 && gaps->rowCount() == 1);
    REQUIRE(correct(merit, 0, 0, 0) && correct(gaps, 0, 0, 0));
    QStringList labels;
    for (auto *label : view.findChildren<QLabel*>()) labels << label->text();
    REQUIRE(labels.contains("GAP SIZE · cumulative · bars on a log scale"));
    REQUIRE(labels.contains("MERIT · separate bands · bars on a log scale"));
    return 0;
}
"""


class SessionBarsTest(unittest.TestCase):
    def test_exact_values_and_logarithmic_widths(self):
        source = (ROOT / 'src/ui/mining_results_view.cpp').read_text(encoding='utf-8')

        def between(start, end):
            i = source.index(start)
            return source[i:source.index(end, i)]

        # Compile these production blocks verbatim. Omit the history readers and the dashboard.
        code = PROBE.replace('@delegate@', between('constexpr int StatisticCountRole', 'class MiningResultsView'))
        code = code.replace('@fit@', between('void fitStatistics(', 'QColor color('))
        code = code.replace('@present@', between('void presentStatistics(', 'void presentStatisticsScope('))
        code = code.replace('@headers@', between('auto* statistics=new QGroupBox', 'auto* divider='))
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            cpp = folder / 'c30.cpp'
            cpp.write_text(code, encoding='utf-8')
            exe, env = build(cpp, folder)
            subprocess.run([exe], cwd=d, env=env, check=True, timeout=30)
