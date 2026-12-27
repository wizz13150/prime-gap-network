#include "app/windows_session_end.h"
#include "ui/screenless.h"

#include <QGuiApplication>
#include <cwchar>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

BOOL CALLBACK findSessionWindow(HWND window, LPARAM output)
{
    wchar_t name[64]{};
    if (GetClassNameW(window, name, 64) && std::wcscmp(name, L"PGNHorizonSessionEnd") == 0) {
        *reinterpret_cast<HWND*>(output) = window;
        return FALSE;
    }
    return TRUE;
}

bool hasShutdownReason(HWND window)
{
    wchar_t text[256]{};
    DWORD size = 256;
    return ShutdownBlockReasonQuery(window, text, &size) && text[0] != L'\0';
}
}

int main(int argc, char** argv) try
{
    qputenv("PGN_HORIZON_HEADLESS", "1");
    qunsetenv("QT_QPA_PLATFORM");
    pgn::ui::prepareScreenless(argc, argv);
    require(qgetenv("QT_QPA_PLATFORM") == "offscreen", "the headless mode restores offscreen before Qt starts");
    QGuiApplication application(argc, argv);
    require(pgn::ui::screenless(), "Qt is running offscreen after an updater restart");
    int starts = 0;
    bool nodeStopped = false;
    bool reasonHeldDuringStop = false;
    HWND listener{};
    {
        pgn::app::WindowsSessionEnd session([] { return quintptr{0}; }, pgn::app::SessionEnd([&] {
            ++starts;
            QTimer::singleShot(25, [&] {
                reasonHeldDuringStop = hasShutdownReason(listener);
                nodeStopped = true;
            });
        }, [&] { return nodeStopped; }, 1000, 0), true);
        require(session.ready(), "the offscreen session listener is available");
        DWORD level{}, flags{};
        require(GetProcessShutdownParameters(&level, &flags) && level == 0x3FF && flags == 0,
                "the listener's process is in the first application shutdown range");
        EnumThreadWindows(GetCurrentThreadId(), &findSessionWindow, reinterpret_cast<LPARAM>(&listener));
        require(listener && GetParent(listener) == nullptr && !IsWindowVisible(listener), "the session listener is a hidden top-level window");

        require(SendMessageW(listener, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF) == TRUE, "the listener accepts the session query");
        require(hasShutdownReason(listener), "the listener registers its shutdown reason with Windows");
        SendMessageW(listener, WM_ENDSESSION, FALSE, ENDSESSION_LOGOFF);
        require(starts == 0 && !nodeStopped, "a cancelled session does not close the node");
        require(!hasShutdownReason(listener), "the listener clears the shutdown reason when shutdown is cancelled");

        require(SendMessageW(listener, WM_QUERYENDSESSION, 0, ENDSESSION_CLOSEAPP) == TRUE, "the listener accepts the restart query");
        SendMessageW(listener, WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP);
        require(starts == 1 && nodeStopped, "the confirmed session waits for the node to stop");
        require(reasonHeldDuringStop && !hasShutdownReason(listener), "the shutdown reason remains until the node has stopped");
        SendMessageW(listener, WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP);
        require(starts == 1, "duplicate session messages do not start a second close");
    }
    require(!IsWindow(listener), "the native listener is destroyed with its owner");
    std::cout << "PASS Windows session listener: hidden, cancellation, confirmed close, duplicate messages\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL " << error.what() << '\n';
    return 1;
}
