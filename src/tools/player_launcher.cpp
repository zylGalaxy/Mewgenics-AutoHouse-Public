#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <filesystem>
#include <string>

// The packaged interpreter uses an isolated ._pth. Never consult PATH or a shell.
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    wchar_t path[32768]{};
    if(!GetModuleFileNameW(nullptr,path,32768))return 1;
    const auto root=std::filesystem::path(path).parent_path();
    const auto python=root/L"runtime"/L"pythonw.exe";
    const auto script=root/L"tools"/L"Launcher.py";
    auto command=L"\""+python.wstring()+L"\" -B -X utf8 \""+script.wstring()+L"\"";
    STARTUPINFOW si{};
    si.cb=sizeof(si);
    PROCESS_INFORMATION pi{};
    if(!std::filesystem::is_regular_file(script)||
       !CreateProcessW(python.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
            nullptr,root.c_str(),&si,&pi)){
        MessageBoxW(nullptr,L"请完整解压 AutoHouse 用户包后再启动。\nPlease extract the entire ZIP first.",
                    L"AutoHouse",MB_ICONERROR);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

