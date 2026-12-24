#include "app/windows_restart.h"
#include <QTextStream>
#include <array>
using namespace pgn::app;
namespace {
int failures{};
void check(bool held, const char* what)
{
    if (held) return;
    ++failures;
    QTextStream(stderr) << "FAILED: " << what << '\n';
}
QString options(QStringList arguments) { return windowsRestartOptions(QStringList{QStringLiteral("C:/x/PGN-Horizon.exe")} + arguments); }
}
int main()
{
    check(options({}) == "--start-minimized", "an ordinary launch comes back minimized");
    check(options({"--start-minimized"}) == "--start-minimized", "never the same option twice");
    check(options({"--update-healthcheck", "--resume-mining"}) == "--start-minimized",
          "the options an update used once do not come back");
    check(options({"--home=C:/My folder"}) == "\"--home=C:/My folder\" --start-minimized", "a name with a space is kept whole");
    check(options({"--start-hidden"}).isEmpty(), "a test opened hidden never comes back");
    check(options({"C:/bench"}).isEmpty(), "a launch on a developer's folder never comes back");
    check(options({"--a=\"b"}).isEmpty() && options({"--a=b\\"}).isEmpty(), "nothing Windows could read otherwise");
    check(options({"--a=" + QString(1100, 'x')}).isEmpty(), "nothing longer than Windows takes");
    check(!windowsSessionEnding(), "an ordinary close is not the end of the Windows session");
#ifdef _WIN32
    check(openAgainAfterWindowsRestart({"x", "--home=C:/My folder"}), "Windows takes the request");
    std::array<wchar_t, WindowsRestartLimit> kept{};
    DWORD size = kept.size(), flags{};
    check(SUCCEEDED(GetApplicationRestartSettings(GetCurrentProcess(), kept.data(), &size, &flags)) &&
              QString::fromWCharArray(kept.data()) == "\"--home=C:/My folder\" --start-minimized" &&
              flags == (RESTART_NO_CRASH | RESTART_NO_HANG),
          "Windows keeps it as written, after a crash excepted");
#endif
    if (!failures) QTextStream(stdout) << "windows-restart: ok\n";
    return failures;
}
