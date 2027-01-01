#include "autohouse/diagnostics.h"
#include <iostream>
#include <stdexcept>
#include <string_view>

int wmain(int argc, wchar_t** argv) {
    try {
        std::filesystem::path executable;
        std::filesystem::path output;
        for (int i = 1; i < argc; ++i) {
            const std::wstring_view option(argv[i]);
            if (option == L"--help") {
                std::cout << "AutoHouseProbe --game-exe <Mewgenics.exe> [--output <report.json>]\n";
                return 0;
            }
            if ((option != L"--game-exe" && option != L"--output") || i + 1 >= argc) {
                throw std::runtime_error("Invalid arguments; use --help");
            }
            (option == L"--game-exe" ? executable : output) = argv[++i];
        }
        if (executable.empty()) throw std::runtime_error("--game-exe is required");
        const auto report = autohouse::probe_executable(executable);
        if (!output.empty()) autohouse::write_json(output, report);
        std::cout << report.dump(2) << '\n';
        return report["executable"]["matches_recorded_baseline"].get<bool>() ? 0 : 2;
    } catch (const std::exception& error) {
        std::cerr << "AutoHouseProbe: " << error.what() << '\n';
        return 1;
    }
}
