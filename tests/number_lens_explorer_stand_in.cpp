// Takes the place of the file explorer beside a test, so that no window opens: it writes down what it was asked to show.
#include <windows.h>

#include <fstream>
#include <string>

int main()
{
    wchar_t own[MAX_PATH]{};
    GetModuleFileNameW(nullptr, own, MAX_PATH);
    const std::wstring asked = GetCommandLineW();
    std::string text(asked.size() * 3 + 1, '\0');
    text.resize(WideCharToMultiByte(CP_UTF8, 0, asked.c_str(), int(asked.size()), text.data(), int(text.size()), nullptr, nullptr));
    std::ofstream((std::wstring(own) + L".asked.txt").c_str(), std::ios::app | std::ios::binary) << text << '\n';
    return 0;
}
