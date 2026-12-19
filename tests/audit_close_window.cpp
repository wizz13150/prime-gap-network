#include "ui/mining_audit_close.h"
#include <QApplication>
#include <QMainWindow>
#include <cassert>

using pgn::ui::MiningAuditClose;
using pgn::ui::MiningWorkerCloseGuard;
using Answer = std::function<void(int)>;

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    assert(!MiningAuditClose::timedOut(30*60000-1, 3*60000-1));
    assert(MiningAuditClose::timedOut(30*60000, 0));
    assert(MiningAuditClose::timedOut(3*60000, 3*60000));
    // A node behind the head (gateway answered not ready, no opening reported) closes after 20 s; no answer keeps 3 min.
    assert(MiningAuditClose::timedOut(30000, 20000, true));
    assert(!MiningAuditClose::timedOut(30000, 20000, false));
    assert(!MiningAuditClose::timedOut(30000, 20000));

    // A real Qt close event. The worker must stay available while the
    // gateway cannot report its count or is waiting for the beacon.
    {
        QMainWindow w;
        w.show();
        int stops=0, reads=0;
        QStringList notices;
        new MiningWorkerCloseGuard(&w, [&]{ ++stops; return true; });
        new MiningAuditClose(&w, []{ return true; }, [&](Answer give){
            assert(stops == 0);
            ++reads;
            give(reads == 1 ? -1 : reads == 2 ? 2 : 0);
        }, [&](auto text){ notices << text; }, [&]{ w.close(); app.quit(); });
        assert(!w.close());
        assert(!w.close() && w.isVisible() && stops == 0 && reads == 1);
        QTimer::singleShot(15000, &w, [&]{ app.exit(1); });
        assert(app.exec() == 0);
        assert(stops == 1 && reads == 3 && !w.isVisible());
        assert(notices.join(' ').contains("2 waiting"));
    }

    // Late replies cannot authorize another close after an aborted drain.
    // A second profile has its own lifetime and status source.
    {
        QMainWindow first, second;
        first.show(); second.show();
        Answer before, after;
        int stops=0;
        new MiningWorkerCloseGuard(&first, [&]{ ++stops; return true; });
        new MiningAuditClose(&first, []{return true;}, [&](Answer give){
            (before ? after : before) = std::move(give);
        }, [](auto){}, [&]{ first.close(); });
        new MiningAuditClose(&second, []{return true;}, [](Answer give){ give(0); },
                             [](auto){}, [&]{ second.close(); });
        assert(!first.close() && !second.close());
        first.setProperty("pgn_worker_close_epoch", 1);
        assert(!first.close());
        before(0);
        app.processEvents();
        assert(first.isVisible() && !second.isVisible() && !stops);
        after(0);
        app.processEvents();
        assert(!first.isVisible() && stops == 1);
    }
    // A pre-existing update handoff must keep its own bounded drain.
    // An idle observer has no local mining work to wait for.
    for (bool update : {true,false}) {
        QMainWindow w;
        w.show();
        w.setProperty("pgn_update_shutdown",update);
        int stops=0;
        new MiningWorkerCloseGuard(&w, [&]{ ++stops; return true; });
        new MiningAuditClose(&w, [=]{return update;}, [](Answer){assert(false);},
                             [](auto){assert(false);}, []{assert(false);});
        assert(w.close() && stops == 1);
    }
    Answer stale;
    {
        QMainWindow w;
        w.show();
        new MiningAuditClose(&w, []{return true;}, [&](Answer give){stale=std::move(give);},
                             [](auto){}, []{assert(false);});
        assert(!w.close());
    }
    stale(0);
    app.processEvents();
}
