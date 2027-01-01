#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>

namespace autohouse {
struct DailyPlanConfig;
enum class Edition { user,developer };
nlohmann::json capabilities(Edition edition);
bool permits(Edition edition,std::string_view name,std::string_view build,
    std::string_view save,std::string_view scene,bool write);
nlohmann::json edition_defaults(Edition edition,const std::string& save,const nlohmann::json& previous);

// A lease covers both editions of one installation. Replays use a private
// ledger. The official ledger deliberately has no request or consent fields.
class EditionSession {
public:
    EditionSession(const std::filesystem::path& root,Edition edition,const std::string& save,
        const std::string& identity,bool replay=false);
    ~EditionSession();
    EditionSession(const EditionSession&)=delete;
    EditionSession& operator=(const EditionSession&)=delete;
    const std::filesystem::path& directory()const{return directory_;}
    const nlohmann::json& record()const{return record_;}
    bool writable()const{return writable_;}
    void initialize(const nlohmann::json& verified);
    void publish(const nlohmann::json& record);
    nlohmann::json review(const nlohmann::json& snapshot,const DailyPlanConfig& cfg,
        const nlohmann::json& choices=nlohmann::json::object())const;
    // Offline harness only. No native callbacks or paths are accepted.
    nlohmann::json claim(const nlohmann::json& snapshot,const DailyPlanConfig& cfg,
        const nlohmann::json& preview,const nlohmann::json& approval);
    void finish(const nlohmann::json& result);
    bool accepts(const nlohmann::json& request)const;
private:
    friend class RuntimeBook;
    static nlohmann::json prepare_population(const nlohmann::json& snapshot,const DailyPlanConfig& config,
        const nlohmann::json& ledger,const nlohmann::json& request,const nlohmann::json& previous);
    void reserve(const nlohmann::json& request);
    void* lock_=nullptr;
    Edition edition_;
    std::filesystem::path directory_,file_;
    std::string save_,identity_;
    nlohmann::json record_,claimed_;
    bool writable_=false,replay_=false;
};
}
