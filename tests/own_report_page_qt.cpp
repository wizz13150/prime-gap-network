// Run on a read-only resource tree prepared by verifier_07b.py.
// A reader without a continuation offers only the first result.
#include "science/own_reports.h"
#include <QCoreApplication>
#include <QResource>
#include <cstdio>

using namespace pgn::science;

template<class Policy>
int inspect(Policy policy, const QString& chain)
{
    int pages = 0, accepted = 0, skipped = 0;
    for (;;) {
        auto scan = readOwnReports(QStringLiteral(":/probe"), chain, policy);
        if (scan.cancelled || scan.hidden || ++pages > 100) return 3;
        accepted += int(scan.reports.size());
        skipped += int(scan.skipped.size());
        if constexpr (requires { policy.resume = scan.next; }) {
            if (!scan.next) break;
            policy.resume = scan.next;
        } else {
            break;
        }
    }
    std::printf("pages=%d accepted=%d skipped=%d\n", pages, accepted, skipped);
    return 0;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc != 3 || !QResource::registerResource(QString::fromLocal8Bit(argv[1]))) return 2;
    return inspect(OwnReportPolicy{}, QString::fromLatin1(argv[2]));
}
