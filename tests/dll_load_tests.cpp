#include <windows.h>
#include <iostream>
#include <string>
#include <string_view>

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 1;
    const auto module = LoadLibraryW(argv[1]);
    if (!module) { std::cerr << "DLL load failed: " << GetLastError() << '\n'; return 1; }
    const auto status = reinterpret_cast<const char* (__cdecl*)()>(GetProcAddress(module, "AutoHouse_GetStartupStatus"));
    if (!status) return 1;
    const auto deadline = GetTickCount64() + 5000;
    while (std::string_view(status()) == "starting" && GetTickCount64() < deadline) Sleep(10);
    const std::string result(status());
    std::cout << "DLL status: " << result << '\n';
    FreeLibrary(module);
    return result == "unsupported_host" ? 0 : 1;
}
