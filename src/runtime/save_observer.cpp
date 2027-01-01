#include "autohouse/save_observer.h"
#include "autohouse/live_house.h"
#include "autohouse/diagnostics.h"
#include <atomic>
#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace autohouse {
namespace {
using Native = void (__fastcall*)(std::uintptr_t);
Native next_quit{}, next_save{};
MewjectorAPI api{};
std::filesystem::path logs;
std::string observation_session;
std::uintptr_t game_base{};
std::atomic<unsigned> sequence{};
std::atomic<bool> ready{};
void trace(const char* phase) noexcept {
    if (!ready.load()) return;
    try {
        auto report = read_save_on_quit_observation(game_base);
        const auto number = ++sequence;
        report["phase"] = phase;report["process_id"] = GetCurrentProcessId();
        report["thread_id"] = GetCurrentThreadId();report["sequence"] = number;
        report["session_id"] = observation_session;
        auto filename = "save-trace-" + observation_session + "-" + std::to_string(number) + ".json";
        std::replace(filename.begin(), filename.end(), ':', '-');
        write_json(logs / filename, report);
        api.Log("AutoHouse", "Native save trace %u: %s", number, phase);
    } catch (const std::exception& error) { api.Log("AutoHouse", "Save trace unavailable: %s", error.what()); }
    catch (...) { api.Log("AutoHouse", "Save trace unavailable"); }
}
void __fastcall quit_save(std::uintptr_t receiver) {
    trace("quit_save_enter");next_quit(receiver);trace("quit_save_return");
}
void __fastcall save(std::uintptr_t receiver) {
    trace("native_save_enter");next_save(receiver);trace("native_save_return");
}
}
bool start_save_observer(const MewjectorAPI& loader, const std::filesystem::path& directory,
    const std::filesystem::path& log_directory, const std::string& session_id) {
    const auto path = directory / L"save-observation.json";
    if (!std::filesystem::exists(path)) return false;
    std::ifstream stream(path);const auto config = nlohmann::json::parse(stream);
    if (config.at("schema_version") != 1 || !config.at("enabled").is_boolean())
        throw std::runtime_error("Invalid save observation configuration");
    if (!config.at("enabled").get<bool>()) return false;
    const auto base = loader.GetGameBase();
    for (const auto& [rva, bytes] : target::native_save_checks)
        for (std::size_t i = 0; i < bytes.size(); ++i)
            if (reinterpret_cast<const unsigned char*>(base + rva)[i] != bytes[i])
                throw std::runtime_error("Save observation instruction mismatch");
    if (loader.QueryHook(target::rva::request_guarded_save) || loader.QueryHook(target::rva::save_director) ||
        !loader.RegisterName("runtime_observer", "AutoHouseNativeSaveTrace", "AutoHouse"))
        throw std::runtime_error("Duplicate/conflicting native save observer");
    api = loader;game_base = base;logs = log_directory;observation_session = session_id;
    // Quit prefix includes one RIP-relative load; Mewjector relocates it.
    if (!loader.InstallHook(target::rva::request_guarded_save, 17, reinterpret_cast<void*>(quit_save), reinterpret_cast<void**>(&next_quit), 100, "AutoHouseSaveObserver") ||
        !loader.InstallHook(target::rva::save_director, 14, reinterpret_cast<void*>(save), reinterpret_cast<void**>(&next_save), 100, "AutoHouseSaveObserver"))
        throw std::runtime_error("Cannot install native save observation hooks");
    ready.store(true);return true;
}
}
