#include "autohouse/saved_house.h"
#include "autohouse/diagnostics.h"
#include "autohouse/version.h"
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#include <array>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace autohouse {
namespace {
using nlohmann::json;
struct SqliteApi {
    HMODULE module = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template<class T> T resolve(const char* name) {
        const auto address = module ? GetProcAddress(module, name) : nullptr;
        if (!address) throw std::runtime_error(std::string("Windows SQLite API unavailable: ") + name);
        return reinterpret_cast<T>(address);
    }
    decltype(&sqlite3_open_v2) open = resolve<decltype(open)>("sqlite3_open_v2");
    decltype(&sqlite3_close_v2) close = resolve<decltype(close)>("sqlite3_close_v2");
    decltype(&sqlite3_prepare_v2) prepare = resolve<decltype(prepare)>("sqlite3_prepare_v2");
    decltype(&sqlite3_step) step = resolve<decltype(step)>("sqlite3_step");
    decltype(&sqlite3_finalize) finalize = resolve<decltype(finalize)>("sqlite3_finalize");
    decltype(&sqlite3_column_int64) integer = resolve<decltype(integer)>("sqlite3_column_int64");
    decltype(&sqlite3_column_text) text = resolve<decltype(text)>("sqlite3_column_text");
    decltype(&sqlite3_column_blob) blob = resolve<decltype(blob)>("sqlite3_column_blob");
    decltype(&sqlite3_column_bytes) bytes = resolve<decltype(bytes)>("sqlite3_column_bytes");
    decltype(&sqlite3_column_type) type = resolve<decltype(type)>("sqlite3_column_type");
    decltype(&sqlite3_db_readonly) readonly = resolve<decltype(readonly)>("sqlite3_db_readonly");
    ~SqliteApi() { if (module) FreeLibrary(module); }
};

std::string immutable_uri(const std::filesystem::path& path) {
    const auto data = std::filesystem::absolute(path).generic_u8string();
    std::string uri = "file:";
    constexpr char hex[] = "0123456789ABCDEF";
    for (const unsigned char c : data) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '/' || c == ':' || c == '-' || c == '_' || c == '.') uri += static_cast<char>(c);
        else { uri += '%'; uri += hex[c >> 4]; uri += hex[c & 15]; }
    }
    return uri + "?mode=ro&immutable=1";
}

struct Database {
    SqliteApi api;
    sqlite3* handle{};
    explicit Database(const std::filesystem::path& path) {
        if (api.open(immutable_uri(path).c_str(), &handle, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
            if (handle) api.close(handle);
            handle = nullptr;
            throw std::runtime_error("Cannot open saved SQLite database read-only");
        }
        if (api.readonly(handle, "main") != 1) { api.close(handle); handle = nullptr; throw std::runtime_error("SQLite read-only mode was not established"); }
    }
    ~Database() { if (handle) api.close(handle); }
};

struct Query {
    Database& db;
    sqlite3_stmt* statement{};
    Query(Database& database, const char* sql) : db(database) {
        if (db.api.prepare(db.handle, sql, -1, &statement, nullptr) != SQLITE_OK) throw std::runtime_error("Unexpected save database schema");
    }
    ~Query() { if (statement) db.api.finalize(statement); }
    bool next() {
        const auto result = db.api.step(statement);
        if (result != SQLITE_ROW && result != SQLITE_DONE) throw std::runtime_error("Save database query failed");
        return result == SQLITE_ROW;
    }
    std::string text(int column) {
        const auto data = db.api.text(statement, column);
        const auto size = db.api.bytes(statement, column);
        return data ? std::string(reinterpret_cast<const char*>(data), static_cast<std::size_t>(size)) : std::string{};
    }
    std::int64_t integer(int column) { return db.api.integer(statement, column); }
    std::span<const std::uint8_t> blob(int column) {
        const auto size = db.api.bytes(statement, column);
        const auto data = db.api.blob(statement, column);
        if (size < 0 || (size && !data)) throw std::runtime_error("Invalid database blob");
        return {static_cast<const std::uint8_t*>(data), static_cast<std::size_t>(size)};
    }
};
}

nlohmann::json export_saved_house(const std::filesystem::path& save_file) {
    for (const auto suffix : {L"-wal", L"-shm", L"-journal"}) {
        if (std::filesystem::exists(std::filesystem::path(save_file.wstring() + suffix))) {
            throw std::runtime_error("Save has SQLite sidecars; export a verified closed-game backup instead");
        }
    }
    const auto hash = file_sha256(save_file);
    Database db(save_file);
    { Query check(db, "PRAGMA quick_check"); if (!check.next() || check.text(0) != "ok") throw std::runtime_error("Save integrity check failed"); }
    json properties = json::object();
    const std::set<std::string> allowed{"current_day", "house_food", "house_gold", "house_night", "version_string"};
    { Query query(db, "SELECT key,data FROM properties");
      while (query.next()) {
          const auto name = query.text(0);
          if (!allowed.contains(name)) continue;
          if (db.api.type(query.statement, 1) == SQLITE_INTEGER) properties[name] = query.integer(1);
          else if (db.api.type(query.statement, 1) == SQLITE_TEXT) properties[name] = query.text(1);
          else throw std::runtime_error("Unsupported saved property type");
      }
    }
    if (!properties.contains("current_day") || !properties["current_day"].is_number_integer() ||
        !properties.contains("version_string") ||
        (properties["version_string"] != "1.1" && properties["version_string"] != "1.2beta"))
        throw std::runtime_error("Unsupported saved version/day");
    const auto day = properties["current_day"].get<std::int64_t>();
    json positions;
    { Query query(db, "SELECT data FROM files WHERE key='house_state'");
      if (!query.next()) throw std::runtime_error("Saved house_state is missing");
      positions = decode_house_positions(query.blob(0));
    }
    json pedigree = nullptr;
    { Query query(db, "SELECT data FROM files WHERE key='pedigree'");
      if (query.next()) pedigree = decode_saved_pedigree(query.blob(0));
    }
    std::map<std::string, const json*> parent_records;
    if (!pedigree.is_null())
        for (const auto& node : pedigree.at("nodes")) parent_records.emplace(node.at("id").get<std::string>(), &node);
    std::map<std::string, json> residency;
    for (const auto& position : positions) residency.emplace(position["cat_id"].get<std::string>(), position);
    json cats = json::array(), furniture = json::array();
    std::map<std::string, json> rooms;
    auto ensure_room = [&](const std::string& id) {
        if (!id.empty() && !rooms.contains(id)) rooms[id] = {{"id", id}, {"resident_count", 0},
            {"base_attributes", nullptr}, {"effective_attributes", nullptr}, {"geometry", nullptr}};
    };
    std::size_t database_cat_count = 0;
    { Query query(db, "SELECT key,data FROM cats ORDER BY key");
      while (query.next()) {
          ++database_cat_count;
          const auto key = query.integer(0);
          const auto found = residency.find(std::to_string(key));
          if (found == residency.end()) continue;
          auto cat = decode_saved_cat(key, query.blob(1), day);
          const auto room_id = found->second["room_id"].get<std::string>();
          cat["room_id"] = room_id;
          cat["saved_position"] = found->second["saved_position"];
          ensure_room(room_id);
          if (!room_id.empty()) rooms[room_id]["resident_count"] = rooms[room_id]["resident_count"].get<std::size_t>() + 1;
          cats.push_back(std::move(cat));
      }
    }
    if (cats.size() != residency.size()) throw std::runtime_error("Some house resident IDs have no cat record");
    std::size_t parentage_matches = 0;
    for (auto& cat : cats) {
        const auto record = parent_records.find(cat.at("id").get<std::string>());
        if (record == parent_records.end()) continue;
        ++parentage_matches;
        const auto& node = *record->second;
        cat["parents"] = {{"parent_a", node.at("parent_a")}, {"parent_b", node.at("parent_b")},
            {"source", "files.pedigree"}};
    }
    { Query query(db, "SELECT key,data FROM furniture ORDER BY key");
      while (query.next()) {
          auto item = decode_furniture(query.integer(0), query.blob(1));
          ensure_room(item["room_id"].get<std::string>());
          furniture.push_back(std::move(item));
      }
    }
    json room_list = json::array();
    for (const auto& [id, room] : rooms) room_list.push_back(room);
    json missing = {"personality_semantics", "breeding_eligibility", "relationship_semantics", "room_attributes",
        "furniture_effects_and_geometry", "stray_identification", "live_state_overlay"};
    json pedigree_metadata = {{"available", false}, {"source", "files.pedigree"}, {"kind", "saved_records_only"}};
    if (pedigree.is_null()) missing.push_back("pedigree");
    else {
        pedigree_metadata = pedigree.at("metadata");
        missing.push_back("pedigree_founder_status");
        missing.push_back("pedigree_coefficient_semantics");
        if (parentage_matches != cats.size()) missing.push_back("resident_parentage");
    }
    pedigree_metadata["resident_records_matched"] = parentage_matches;
    pedigree_metadata["resident_records_missing"] = cats.size() - parentage_matches;
    if (file_sha256(save_file) != hash) throw std::runtime_error("Save changed during export; output discarded");
    return {{"schema_version", 1}, {"snapshot_kind", "saved_house_partial"},
        {"source", {{"kind", "closed_save_file"}, {"path", path_utf8(std::filesystem::absolute(save_file))},
            {"sha256", hash}, {"sqlite_read_only", true}, {"live_memory", false}}},
        {"producer", {{"version", AUTOHOUSE_VERSION}, {"revision", AUTOHOUSE_REVISION}}},
        {"day", day}, {"properties", properties}, {"database_cat_count", database_cat_count},
        {"resident_cat_count", cats.size()}, {"cats", cats}, {"rooms", room_list}, {"furniture", furniture},
        {"pedigree", pedigree.is_null() ? json(nullptr) : pedigree.at("nodes")},
        {"pedigree_pair_coefficients_raw", pedigree.is_null() ? json(nullptr) : pedigree.at("pair_coefficients_raw")},
        {"pedigree_membership_ids_raw", pedigree.is_null() ? json(nullptr) : pedigree.at("membership_ids_raw")},
        {"pedigree_metadata", pedigree_metadata},
        {"complete", false}, {"planning_ready", false},
        {"missing_fields", missing}};
}
}
