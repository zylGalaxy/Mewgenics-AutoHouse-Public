#include "autohouse/diagnostics.h"
#include "autohouse/version.h"

#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace autohouse {
namespace {
void check_crypto(NTSTATUS status) {
    if (status < 0) throw std::runtime_error("Windows SHA256 operation failed");
}

std::uint16_t pe_machine(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    input.read(reinterpret_cast<char*>(&dos), sizeof(dos));
    if (!input || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < static_cast<LONG>(sizeof(dos))) {
        throw std::runtime_error("Not a valid Windows executable (DOS header)");
    }
    input.seekg(dos.e_lfanew);
    DWORD signature = 0;
    IMAGE_FILE_HEADER header{};
    input.read(reinterpret_cast<char*>(&signature), sizeof(signature));
    input.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!input || signature != IMAGE_NT_SIGNATURE) {
        throw std::runtime_error("Not a valid Windows executable (PE header)");
    }
    return header.Machine;
}
}

std::string path_utf8(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

std::filesystem::path current_executable() {
    std::vector<wchar_t> buffer(32768);
    const auto length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!length || length >= buffer.size()) throw std::runtime_error("Cannot resolve executable path");
    return std::filesystem::path(std::wstring(buffer.data(), length));
}

std::string file_sha256(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open file for hashing");
    struct CryptoHandles {
        BCRYPT_ALG_HANDLE algorithm{};
        BCRYPT_HASH_HANDLE hash{};
        ~CryptoHandles() {
            if (hash) BCryptDestroyHash(hash);
            if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
        }
    } handles;
    check_crypto(BCryptOpenAlgorithmProvider(&handles.algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
    check_crypto(BCryptCreateHash(handles.algorithm, &handles.hash, nullptr, 0, nullptr, 0, 0));
    std::array<unsigned char, 65536> buffer{};
    while (input.read(reinterpret_cast<char*>(buffer.data()), buffer.size()) || input.gcount()) {
        check_crypto(BCryptHashData(handles.hash, buffer.data(), static_cast<ULONG>(input.gcount()), 0));
    }
    if (!input.eof()) throw std::runtime_error("File read failed while hashing");
    std::array<unsigned char, 32> digest{};
    check_crypto(BCryptFinishHash(handles.hash, digest.data(), static_cast<ULONG>(digest.size()), 0));
    std::ostringstream result;
    result << std::hex << std::setfill('0');
    for (const auto byte : digest) result << std::setw(2) << static_cast<unsigned int>(byte);
    return result.str();
}

bool matches_baseline(std::string_view sha256) { return sha256 == baseline_sha256; }

nlohmann::json probe_executable(const std::filesystem::path& executable) {
    const auto machine = pe_machine(executable);
    const auto hash = file_sha256(executable);
    const bool matches = machine == IMAGE_FILE_MACHINE_AMD64 && matches_baseline(hash);
    return {
        {"schema_version", 1},
        {"product", "AutoHouse"}, {"version", AUTOHOUSE_VERSION}, {"revision", AUTOHOUSE_REVISION},
        {"executable", {
            {"path", path_utf8(std::filesystem::absolute(executable))},
            {"sha256", hash}, {"machine", machine},
            {"size_bytes", std::filesystem::file_size(executable)},
            {"matches_recorded_baseline", matches},
            {"recorded_steam_build_id", matches ? nlohmann::json(baseline_steam_build) : nlohmann::json(nullptr)}
        }},
        {"capabilities", {
            {"executable_identity", true}, {"house_snapshot", false},
            {"game_field_layouts_verified", false}, {"game_writes", false}, {"game_hooks", false}
        }}
    };
}

void write_json(const std::filesystem::path& output, const nlohmann::json& report) {
    if (output.has_parent_path()) std::filesystem::create_directories(output.parent_path());
    auto temporary = output;
    temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetCurrentThreadId());
    try {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) throw std::runtime_error("Cannot create diagnostics report");
        stream << report.dump(2) << '\n';
        stream.close();
        if (!stream) throw std::runtime_error("Cannot finish writing diagnostics report");
        if (!MoveFileExW(temporary.c_str(), output.c_str(), MOVEFILE_REPLACE_EXISTING))
            throw std::runtime_error("Cannot publish diagnostics report atomically");
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw;
    }
}
}
