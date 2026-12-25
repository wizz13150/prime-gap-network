// 25A on the wallet's graph: a new block slides the time one step, its piece of curve is drawn, its dot opens.
#include "motion_bench.h"
#include "gallery/chain_chart_fixture.h"
#include <QJsonArray>
#include <QJsonObject>

using namespace bench;
int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new Quiet);
    using namespace pgn::ui;
    gallery::ChartReadings readings;
    auto& blocks = readings.blocks;
    auto& later = readings.later;
    const auto read = [&](NetworkSeriesChart& chart) { readings.read(chart); };
    NetworkSeriesChart chart;
    chart.setUtc(true);
    chart.resize(1200, 340);
    read(chart);
    chart.show();
    pass(80);
    read(chart);
    Paints paints(&chart);
    pass(400);
    check(paints.count + paints.whole <= 1, "the first reading, or the same one again, moved the graph");
    shot(&chart, true);

    ++blocks;
    read(chart);
    pass(40);
    check(chart.property("pgn_network_chart_info").toString().contains("61"), "the info line waits: " + chart.property("pgn_network_chart_info").toString());
    pass(300); shot(&chart, true);
    pass(260); shot(&chart, true);
    pass(330); shot(&chart, true);
    pass(1000);
    const auto last = shot(&chart, true);
    sheet("25A-wallet");
    NetworkSeriesChart plain;
    plain.setUtc(true);
    plain.resize(1200, 340);
    read(plain);
    check(shot(&plain) == last, "the last image is not the plain one");

    ++blocks;
    read(chart);
    paints.reset();
    pass(1700);
    std::cout << "25A one image " << paints.mean() << " ms (" << paints.count << "), worst " << paints.worst / 1e6 << ", whole " << paints.wholeMean() << " ms (" << paints.whole << ")" << std::endl;
    check(paints.whole <= 3 && paints.count > 10, "a movement paints the whole graph again and again");
    paints.reset();
    pass(1000);
    check(paints.count + paints.whole == 0, "the graph is painted at rest");
    // The power is read every five seconds: one painting each time, no movement.
    for (int n = 1; n <= 3; ++n) { later += 5; read(chart); pass(300); }
    check(paints.count + paints.whole <= 3, QString("a reading alone moved the graph: %1 paintings").arg(paints.count + paints.whole));
    ++blocks; later = 0; read(chart); paints.reset(); pass(1700);
    check(paints.count > 5, "a block no later than the last reading is not shown");
    Quiet::on = true;
    paints.reset();
    ++blocks; read(chart); pass(300);
    check(paints.count + paints.whole <= 1, "the graph moved although animations are off");
    Quiet::on = false;
    chart.hide(); ++blocks; read(chart); chart.show(); paints.reset(); pass(300);
    check(paints.whole <= 2, "the graph moved for what came while it was hidden");
    std::cout << (failed ? "FAILED" : "PASS") << " network chart motion" << std::endl;
    return failed ? 1 : 0;
}
