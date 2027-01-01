#include "autohouse/diagnostics.h"
#include <fstream>
#include <iostream>
#include <stdexcept>

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 3, "Expected probe path and test directory");
        const std::filesystem::path folder(argv[2]);
        std::filesystem::create_directories(folder);
        const auto fixture = folder / L"UTF8_中文_hash.txt";
        { std::ofstream file(fixture, std::ios::binary); file << "abc"; }
        require(autohouse::file_sha256(fixture) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            "SHA256 does not match the standard abc vector");
        bool rejected = false;
        try { (void)autohouse::probe_executable(fixture); }
        catch (const std::exception&) { rejected = true; }
        require(rejected, "Malformed executable was accepted");
        require(!autohouse::matches_baseline(std::string(64, '0')), "Unknown hash was accepted");
        const auto report = autohouse::probe_executable(argv[1]);
        require(report["executable"]["machine"] == 0x8664, "Not an x64 executable");
        require(!report["executable"]["matches_recorded_baseline"].get<bool>(), "Test executable matched the game");
        require(report["executable"]["recorded_steam_build_id"].is_null(), "Unknown build received a game build ID");
        require(!report["capabilities"]["house_snapshot"].get<bool>(), "A house snapshot was claimed");
        const auto output = folder / L"中文_诊断.json";
        autohouse::write_json(output, report);
        std::ifstream input(output, std::ios::binary);
        require(nlohmann::json::parse(input) == report, "UTF-8 report round trip failed");
        std::cout << "SHA256, malformed PE, unknown build, UTF-8 paths and JSON: OK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
