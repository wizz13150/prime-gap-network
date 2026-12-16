"""S71 point 7. Qt properties and the production control decision. No application, process controller or GPU."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from incident_native import build


def part(text, start, end):
    begin = text.index(start)
    return text[begin:text.index(end, begin)]


class CpuControl(unittest.TestCase):
    def test_gold_gpu_handler_does_not_claim_cpu(self):
        src = HERE.parent / "src"
        app = (src / "app/main.cpp").read_text(encoding="utf-8")
        canvas = (src / "ui/mining_canvas.cpp").read_text(encoding="utf-8")
        controls = (src / "ui/mining_control_binding.h").read_text(encoding="utf-8")
        # Same QObject property probe as incident_gpu_compatibility, no QWidget or event loop.
        controls = controls[controls.index("namespace pgn::ui"):].replace("QWidget*", "QObject*")
        setup = part(app, 'canvas->setProperty("pgn_source_only_control",true);', 'const auto resumeWindow=').split('if(lightWorker->configured())', 1)[0]
        decision = part(canvas, 'const bool managedDevice = pgn::ui::miningSourceManaged(',
                        'const bool controlConnected =') + 'const bool controlConnected ='
        decision += part(canvas, ' static_cast<bool>(m_deviceControlHandler) && managedDevice;', '\n')
        self.assertEqual(canvas.count(decision), 2)
        code = """
#include <QObject>
#include <QStringList>
#include <QJsonObject>
#include <cstdio>
""" + controls + """
static bool active(QObject* canvas, const QString& stableDeviceId, bool connectedCpu){
    struct { QJsonObject raw; } lane;
    lane.raw.insert("pgn_cpu_control", connectedCpu);
    const bool m_deviceControlHandler=true;
    """ + decision.replace("(this,", "(canvas,") + """
    return controlConnected;
}
int main(){
    QObject gold, legacy;
    auto* canvas=&gold;
    """ + setup + """
    pgn::ui::registerMiningSourceDevice(canvas, "GPU-A");
    pgn::ui::registerMiningSourceDevice(&legacy, "GPU-A");
    const auto cpu=QStringLiteral("CPU/LOCAL/0");
    std::printf("Gold CPU %d, Gold GPU %d, unknown GPU %d, legacy CPU %d, disconnected CPU %d",
        active(canvas,cpu,true), active(canvas,"GPU-A",false), active(canvas,"GPU-B",false),
        active(&legacy,cpu,true), active(canvas,cpu,false));
    return active(canvas,cpu,true) || !active(canvas,"GPU-A",false) || active(canvas,"GPU-B",false)
        || !active(&legacy,cpu,true) || active(canvas,cpu,false);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            probe = Path(tmp) / "cpu_control.cpp"
            probe.write_text(code, encoding="utf-8")
            exe, env = build(probe, Path(tmp))
            result = subprocess.run([exe], cwd=tmp, env=env, capture_output=True, text=True, timeout=30)
        print(result.stdout)
        self.assertEqual(result.returncode, 0, result.stderr or result.stdout)


if __name__ == "__main__":
    unittest.main()
