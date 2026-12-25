#include <cstring>
// R27. Windows ABI, inert title-bar surface. The Qt lifecycle runs off screen.
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QWidget>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QSettings>
#include <iostream>
#include <windows.h>

namespace scene {
HWND handle=reinterpret_cast<HWND>(quintptr(101));
QJsonArray calls;
bool fallback=false;
HRESULT WINAPI attribute(HWND hwnd,DWORD which,LPCVOID value,DWORD size){
    if(hwnd!=handle||size!=sizeof(DWORD))std::abort();
    DWORD color;
    std::memcpy(&color,value,sizeof(color));
    calls.append(QJsonArray{int(which),int(color)});
    return fallback&&which==20?E_INVALIDARG:S_OK;
}
BOOL position(HWND hwnd,HWND insert,int x,int y,int width,int height,UINT flags){
    const bool flagsOnly=flags==(SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOOWNERZORDER|SWP_FRAMECHANGED);
    calls.append(QJsonArray{"frame",flagsOnly&&hwnd==handle&&!insert&&!x&&!y&&!width&&!height});
    return TRUE;
}
BOOL repaint(HWND hwnd,const RECT* rect,HRGN region,UINT flags){
    calls.append(QJsonArray{"redraw",hwnd==handle&&!rect&&!region&&flags==(RDW_FRAME|RDW_INVALIDATE)});
    return TRUE;
}
}
/* THEME */
int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    app.setApplicationName("Frame");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    if(argc!=2||app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    scene::fallback=QString::fromLatin1(argv[1])=="fallback";
    QWidget window;
    window.resize(980,540);
    /* INSTALL */
    QJsonObject result;
    auto record=[&](QString label){
        app.processEvents();
        app.processEvents();
        result.insert(label,scene::calls);
        scene::calls={};
    };
    window.show();
    record("show");
    window.showMinimized();
    record("minimize");
    window.showNormal();
    record("restore");
    QEvent activate(QEvent::WindowActivate);
    QApplication::sendEvent(&window,&activate);
    QApplication::sendEvent(&window,&activate);
    record("activate");
    scene::handle=reinterpret_cast<HWND>(quintptr(102));
    QEvent changed(QEvent::WinIdChange);
    QApplication::sendEvent(&window,&changed);
    record("newWindow");
    // Any window opened later wears the same frame; a frameless tool or a menu has none.
    QDialog dialog(&window);
    dialog.show();
    record("dialog");
    QWidget tool(&window,Qt::Tool|Qt::FramelessWindowHint),menu(&window,Qt::Popup);
    tool.show();
    menu.show();
    record("frameless");
    std::cout<<QJsonDocument(result).toJson(QJsonDocument::Compact).constData()<<'\n';
}
