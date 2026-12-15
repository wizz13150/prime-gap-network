"""D26. Exercise the real asynchronous Number Lens reader on virtual Qt resources."""
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

import incident_native as native


PROBE = r"""
#include "science/own_reports.h"
#include <QCoreApplication>
#include <QEventLoop>
#include <QResource>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <cstdio>
using namespace pgn::science;

// Also compile against the pre-pagination reader, where the first page was the last.
template<class Policy, class Scan = OwnReportScan>
int inspect(Policy policy, QString chain, QString ticket) {
    int pages = 0, accepted = 0, found = 0, skipped = 0, pulses = 0;
    QSet<QString> rejected;
    for (;;) {
        QEventLoop loop;
        Scan scan;
        bool finished = false;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &loop, [&] { ++pulses; });
        timer.start(1);
        auto job = OwnReportRead::start(":/probe", chain, policy, {}, {},
            [&](OwnReportScan result, QString error) {
                finished = error.isEmpty();
                scan = std::move(result);
                loop.quit();
            });
        QTimer::singleShot(30000, &loop, &QEventLoop::quit);
        loop.exec();
        if (!finished || scan.hidden || scan.cancelled || ++pages > 33) return 3;
        for (const auto& report : scan.reports) {
            if (report.ticket != ticket) return 4;
            ++accepted;
            found = pages;
        }
        skipped += scan.skipped.size();
        for (const auto& reason : scan.skipped) rejected.insert(reason.left(64));
        if constexpr (requires { policy.resume = scan.next; }) {
            if (scan.page != quint64(pages) || scan.reports.size() + scan.skipped.size() > 512) return 5;
            if (policy.resume && !readOwnReports(":/probe", chain, policy).cancelled) return 6;
            if (!scan.next) break;
            policy.resume = scan.next;
            if (!readOwnReports(":/probe", "other-chain", policy).cancelled) return 7;
        } else break;
    }
    std::printf("%d %d %d %d %d %d\n", pages, accepted, found, skipped, int(rejected.size()), pulses);
    return 0;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QThreadPool::globalInstance()->setMaxThreadCount(1);
    if (argc != 4 || !QResource::registerResource(QString::fromLocal8Bit(argv[1]))) return 2;
    return inspect(OwnReportPolicy{}, QString::fromLatin1(argv[2]), QString::fromLatin1(argv[3]));
}
"""


def qt_resource_compiler(env):
    # Qt 6 tools live under libexec on e.g. Ubuntu, and share/qt6/bin on MSYS2.
    for folder in ('share/qt6/bin', 'lib/qt6/libexec', 'libexec', 'lib/qt6/bin', 'bin'):
        tool = shutil.which('rcc', path=str(native.qt_prefix()/folder))
        if tool:
            return tool
    for name in ('rcc6', 'rcc-qt6', 'rcc'):
        tool = shutil.which(name, path=env['PATH'])
        if tool:
            return tool
    raise FileNotFoundError('Number Lens D26 requires the Qt 6 resource compiler')


class OwnReportPages(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.folder = Path(temp.name)
        source = cls.folder/'reader.cpp'
        source.write_text(PROBE, encoding='utf-8')
        cls.exe, cls.env = native.build(source, cls.folder, extra=('-lQt6Concurrent',))
        cls.rcc = qt_resource_compiler(cls.env)
        cls.ticket = '12a08ec7c02d637efd9d368a5161d9b0b5182414278575c682ce221d36da9216'
        fixture = native.ROOT/'tests/data/own-reports'/cls.ticket/'network-report.json'
        shutil.copyfile(fixture, cls.folder/'valid.json')
        cls.chain = json.loads(fixture.read_bytes())['body']['genesis']
        (cls.folder/'invalid.json').write_text('{}', encoding='ascii')

    def check_tail(self, leaf, pages, rejected):
        # One tiny resource aliased 16,384 times. These names sort before the
        # fixture in both QDir and Qt's resource iterator. Verify its exact page.
        with (self.folder/'probe.qrc').open('w', encoding='ascii') as xml:
            print('<RCC><qresource prefix="/probe/tickets">', file=xml)
            for i in range(16384):
                print(f'<file alias="{2048:060x}{i:04x}/{leaf}">invalid.json</file>', file=xml)
            print(f'<file alias="{self.ticket}/network-report.json">valid.json</file>', file=xml)
            print('</qresource></RCC>', file=xml)
        subprocess.run([self.rcc, '--binary', '-o', 'probe.rcc', 'probe.qrc'],
                       cwd=self.folder, env=self.env, check=True, timeout=90)
        output = subprocess.check_output([self.exe, 'probe.rcc', self.chain, self.ticket],
                                         cwd=self.folder, env=self.env, text=True, timeout=90)
        *stats, pulses = map(int, output.split())
        # Pages, accepted reports, page of discovery, rejections, distinct rejected folders.
        self.assertEqual(stats, [pages, 1, pages, rejected, rejected])
        self.assertGreater(pulses, 0, 'Qt could not process a timer while reading the reports')

    def test_empty_ticket_folders(self):
        self.check_tail('other', 2, 0)

    def test_invalid_report_files(self):
        self.check_tail('network-report.json', 33, 16384)

    def test_report_path_is_a_directory(self):
        self.check_tail('network-report.json/child', 33, 16384)
