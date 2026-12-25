"""D34. Keep yesterday's ZIP until the actual UI handler can commit a complete export."""
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
import zipfile

import incident_native as native


def observe(previous=None):
    with tempfile.TemporaryDirectory() as tmp:
        dst = Path(tmp)
        if previous is not None:
            header = dst / "ui/result_export.h"
            header.parent.mkdir()
            header.write_bytes(previous)
        probe = dst / "result_export.cpp"
        probe.write_text(SOURCE, encoding="utf-8")
        exe, env = native.build(probe, dst, includes=(dst,))
        env.update(HOME=tmp, USERPROFILE=tmp, APPDATA=tmp, LOCALAPPDATA=tmp, XDG_CONFIG_HOME=tmp)
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("gaps.csv", "start,end\n101,103\n")
            z.writestr("manifest.json", json.dumps({"tables": ["gaps.csv"]}))
        fixture = data.getvalue()
        (dst / "source.zip").write_bytes(fixture)
        target = dst / "user.zip"
        target.write_bytes(b"previous")
        rows = json.loads(subprocess.check_output([exe], cwd=dst, env=env, timeout=40))
        assert target.read_bytes() == fixture, "retry did not publish the real archive"
        with zipfile.ZipFile(target) as z:
            assert z.testzip() is None
        return rows


class Export(unittest.TestCase):
    def test_interrupted_short_and_missing_end_before_successful_retry(self):
        events = observe()
        for mode in ("interrupted", "cut", "no_end", "error_after_write"):
            with self.subTest(mode=mode):
                self.assertEqual(events[mode], {"saved": False, "preserved": True})
        self.assertEqual(events["success"], {"saved": True, "preserved": False})


SOURCE = r"""
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QThread>
#include <cstdio>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

// Only the interactive destination chooser is replaced. The process, pipes,
// save file and the success/failure callbacks are Horizon's normal ones.
struct Picker {
    static QString getSaveFileName(QWidget*,const QString&,const QString&,const QString&){
        return QDir::current().filePath("user.zip");
    }
};
#define QFileDialog Picker
#include "ui/result_export.h"
#undef QFileDialog

QByteArray readFile(const QString& path) {
    QFile f(path);
    if(!f.open(QIODevice::ReadOnly)) std::exit(5);
    return f.readAll();
}

int main(int argc, char **argv){
    if(argc>1 && QByteArray(argv[1])=="--export-results"){
        if(argc!=6 || QByteArray(argv[2])!="--state-root" ||
           QString::fromLocal8Bit(argv[3])!=QDir::current().filePath("retained-results") ||
           QByteArray(argv[4])!="--genesis" || QByteArray(argv[5])!=QByteArray(64,'a'))return 8;
#ifdef Q_OS_WIN
        _setmode(_fileno(stdout),_O_BINARY);
#endif
        auto bytes=readFile("source.zip");
        const auto mode=qgetenv("PGN_FIXTURE_RESULT");
        if(mode=="interrupted"||mode=="cut") bytes.truncate(bytes.size()/2);
        if(mode=="no_end") bytes.chop(1);
        std::fwrite(bytes.constData(),1,3,stdout); std::fflush(stdout);
        QThread::msleep(25);
        std::fwrite(bytes.constData()+3,1,bytes.size()-3,stdout);
        return (mode=="interrupted"||mode=="error_after_write") ? 1 : 0;
    }
    QApplication app(argc,argv);
    const auto root=QDir::currentPath();
    const auto runtime=root+"/data/testnet/ui-runtime";
    const auto state=QDir::current().filePath("retained-results");
    const auto exporter=pgn::app::localEngineHost(QCoreApplication::applicationDirPath());
    if(!QDir().mkpath(runtime)||!QDir().mkpath(state)||!QDir().mkpath(QFileInfo(exporter).absolutePath())||
       !QFile::copy(QCoreApplication::applicationFilePath(),exporter))return 3;
    QFile cfg(runtime+"/worker-stream.json");
    const auto bytes=QJsonDocument(QJsonObject{
        {"local",true},
        {"program",root+"/retired-image/"+QFileInfo(exporter).fileName()},
        {"network_arguments",QJsonArray{"--network","gold","--state-root",state,"--genesis",QString(64,'a')}}
    }).toJson();
    if(!cfg.open(QIODevice::WriteOnly)||cfg.write(bytes)!=bytes.size())return 4;
    cfg.close();
    QLabel label;
    QPushButton button;
    pgn::ui::bindResultExport(&button,&label,root);
    QJsonObject results;
    for(const char* mode:{"interrupted","cut","no_end","error_after_write","success"}){
        qputenv("PGN_FIXTURE_RESULT",mode);
        button.click();
        if(button.isEnabled())return 6;
        QElapsedTimer t; t.start();
        while(!button.isEnabled()){
            if(t.elapsed()>6000)return 7;
            app.processEvents(); QThread::msleep(2);
        }
        results[mode]=QJsonObject{{"saved",label.text().startsWith("Results exported")},
                                  {"preserved",readFile("user.zip")=="previous"}};
    }
    auto encoded=QJsonDocument(results).toJson();
    std::fwrite(encoded.constData(),1,encoded.size(),stdout);
    return 0;
}
"""
