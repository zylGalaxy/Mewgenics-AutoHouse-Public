#include "autohouse/saved_house.h"
#include "autohouse/diagnostics.h"
#include "autohouse/catalog.h"
#include "autohouse/snapshot.h"
#include <iostream>
#include <string_view>

int wmain(int argc, wchar_t** argv) {
    try {
        std::filesystem::path save, output, catalog, inspect;
        for (int i = 1; i < argc; ++i) {
            const std::wstring_view option(argv[i]);
            if (option == L"--help") { std::cout << "AutoHouseSnapshot --save-file <closed backup.sav> --output <snapshot.json> [--catalog <catalog.json>]\nAutoHouseSnapshot --inspect <snapshot.json>\n"; return 0; }
            if ((option != L"--save-file" && option != L"--output" && option != L"--catalog" && option != L"--inspect") || i + 1 >= argc) throw std::runtime_error("Invalid arguments; use --help");
            if (option == L"--save-file") save = argv[++i];
            else if (option == L"--catalog") catalog = argv[++i];
            else if (option == L"--inspect") inspect = argv[++i];
            else output = argv[++i];
        }
        if (!inspect.empty()) {
            if (!save.empty() || !output.empty() || !catalog.empty()) throw std::runtime_error("--inspect cannot be combined with export options");
            std::cout << autohouse::summarize_house_snapshot(autohouse::load_house_snapshot(inspect)).dump(2) << '\n';
            return 0;
        }
        if (save.empty() || output.empty()) throw std::runtime_error("--save-file and --output are required");
        if (std::filesystem::weakly_canonical(save) == std::filesystem::weakly_canonical(output) ||
            (std::filesystem::exists(output) && std::filesystem::equivalent(save, output))) throw std::runtime_error("Output must not overwrite the source save");
        if (!catalog.empty() && (std::filesystem::weakly_canonical(catalog) == std::filesystem::weakly_canonical(output) ||
            (std::filesystem::exists(output) && std::filesystem::equivalent(catalog, output))))
            throw std::runtime_error("Output must not overwrite the source catalog");
        auto report = autohouse::export_saved_house(save);
        if (!catalog.empty()) autohouse::annotate_saved_house(report, autohouse::Catalog::load(catalog));
        autohouse::write_json(output, report);
        std::cout << "Saved house exported: " << report["resident_cat_count"] << " resident cats, "
            << report["rooms"].size() << " rooms, " << report["furniture"].size() << " furniture records.\n"
            << "Partial saved state; not ready for automatic planning.\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "AutoHouseSnapshot: " << error.what() << '\n'; return 1; }
}
