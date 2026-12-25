// The launch: the mark rises with the steps and never without one, the words stay inside, the window leaves at the end.
#include "ui/startup_window.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QThread>
#include <iostream>

using pgn::ui::StartupPicture;

static int failures = 0;
static void check(bool ok, const char* what) { if (!ok) { ++failures; std::cerr << "FAIL " << what << "\n"; } }

static QImage drawn(const StartupPicture& picture, qreal height, qreal breath, qreal ratio)
{
    QImage image(QSize(int(StartupPicture::Width * ratio), int(StartupPicture::Height * ratio)), QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(ratio);
    image.fill(Qt::transparent);
    QPainter p(&image);
    picture.paint(p, height, breath);
    return image;
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    const QString out = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString{};
    if (!out.isEmpty()) QDir().mkpath(out);
    const char* steps[] = {"Reading configuration", "Verifying the selected application components", "Building the interface",
        "Opening the wallet connection and device controls", "Opening the main window", "Interface ready"};
    StartupPicture picture;
    for (const qreal ratio : {1., 1.5}) {
        picture.mark = StartupPicture::roundMark(QImage(QStringLiteral(":/frontier/app-icon.png")), ratio);
        check(picture.mark.width() == std::lround(66 * ratio), "the mark is made for the screen");
        qint64 lit = -1;
        for (int step = 1; step <= 6; ++step) {
            picture.write(QString::fromLatin1(steps[step - 1]), QStringLiteral("Beta 149"), ratio);
            const auto image = drawn(picture, step, .5, ratio);
            if (!out.isEmpty()) image.save(QStringLiteral("%1/startup-%2-%3.png").arg(out).arg(int(ratio * 100)).arg(step));
            check(image.pixelColor(0, 0).alpha() < 40, "the corners are round");
            qint64 now = 0; // Light above the water, around the middle.
            for (int y = int(8 * ratio); y < int(80 * ratio); ++y)
                for (int x = int(190 * ratio); x < int(262 * ratio); ++x) now += qGray(image.pixel(x, y));
            check(now > lit, "each step raises the mark");
            lit = now;
        }
    }
    QElapsedTimer cost;
    cost.start();
    for (int k = 0; k < 100; ++k) drawn(picture, 3 + k / 100., k / 100., 1.5);
    std::cout << "one image: " << cost.elapsed() / 100. << " ms\n";

    pgn::ui::StartupWindow window(false);
    window.version = QStringLiteral("Beta 149");
    int ended = 0;
    window.finished = [&ended] { ++ended; };
    for (int step = 1; step <= 6; ++step) { window.step(step, QString::fromLatin1(steps[step - 1])); QThread::msleep(60); }
    QElapsedTimer leaving;
    leaving.start();
    window.finish();
    check(leaving.elapsed() < 50, "leaving never holds the interface");
    window.finish();
    check(ended == 1, "the end is told once");
    QString told;
    pgn::ui::StartupWindow assisted(false);
    assisted.mirror = [&told](const QString& step) { told = step; };
    assisted.step(2, QStringLiteral("Opening"));
    check(told == QStringLiteral("Opening"), "the first-start card shows the steps itself");
    std::cout << (failures ? "FAILED" : "PASS startup window") << "\n";
    return failures ? 1 : 0;
}
