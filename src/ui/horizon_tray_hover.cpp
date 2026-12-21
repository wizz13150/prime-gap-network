#include "ui/horizon_tray_hover.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <cwchar>
#include <utility>

#ifndef NIN_POPUPOPEN
#define NIN_POPUPOPEN (WM_USER + 6)
#endif

namespace pgn::ui {
namespace {

HWND listened{};
WNDPROC qtProcedure{};
std::function<void()> whenHovered;

LRESULT CALLBACK trayProcedure(HWND window,UINT message,WPARAM w,LPARAM l){
    const auto next=qtProcedure;
    if(message==WM_NCDESTROY){SetWindowLongPtrW(window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(next));listened=nullptr;qtProcedure=nullptr;}
    // The icon's callback is an application message whose low word is the pointer event.
    else if(message>=WM_APP&&message<0xC000&&(LOWORD(l)==WM_MOUSEMOVE||LOWORD(l)==NIN_POPUPOPEN)&&whenHovered)whenHovered();
    return CallWindowProcW(next,window,message,w,l);
}

BOOL CALLBACK findTrayWindow(HWND window,LPARAM found){
    wchar_t name[128]{};GetClassNameW(window,name,127);
    if(!std::wcsstr(name,L"TrayIconMessageWindow"))return TRUE;  // Qt puts its version before this name
    *reinterpret_cast<HWND*>(found)=window;return FALSE;
}

}

bool listenToTrayHover(std::function<void()> hovered){
    whenHovered=std::move(hovered);
    if(listened&&IsWindow(listened))return true;
    HWND window{};EnumThreadWindows(GetCurrentThreadId(),findTrayWindow,reinterpret_cast<LPARAM>(&window));
    if(!window)return false;
    qtProcedure=reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window,GWLP_WNDPROC));
    if(!qtProcedure)return false;
    listened=window;SetWindowLongPtrW(window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&trayProcedure));
    return true;
}

void stopTrayHover(){
    whenHovered=nullptr;
    if(listened&&IsWindow(listened)&&qtProcedure)SetWindowLongPtrW(listened,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(qtProcedure));
    listened=nullptr;qtProcedure=nullptr;
}

}
#else
namespace pgn::ui {
bool listenToTrayHover(std::function<void()>){return false;}
void stopTrayHover(){}
}
#endif
