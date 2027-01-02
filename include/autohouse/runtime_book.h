#pragma once
#include "autohouse/edition.h"
#include "autohouse/daily_plan.h"
#include <memory>
#include <future>

namespace autohouse {
// Persistent continuity evidence is separate from ephemeral batch consent.
class RuntimeBook {
public:
    void check(const std::filesystem::path& root,Edition edition,nlohmann::json& snapshot);
    void observe(nlohmann::json& snapshot,const DailyPlanConfig* config,bool planned);
    void mark_planned(long long day);
    bool ready()const;
    bool planned()const{return ready()&&session_->record().value("planned",false);}
    const nlohmann::json& record()const{return session_->record();}
    bool pending()const;
    nlohmann::json preview(const nlohmann::json& snapshot,const DailyPlanConfig& cfg,
                            const nlohmann::json& request);
    nlohmann::json claim(const nlohmann::json& snapshot,const DailyPlanConfig& cfg,
                          const nlohmann::json& request);
    void start(nlohmann::json snapshot,const DailyPlanConfig& cfg,const nlohmann::json& request);
    bool computing()const{return job_.valid();}
    bool finished()const{return computing()&&job_.wait_for(std::chrono::seconds(0))==std::future_status::ready;}
    nlohmann::json collect(const nlohmann::json& current);
    void finish(const nlohmann::json& result);
    void cancel(){preview_=nullptr;}
private:
    std::unique_ptr<EditionSession> session_;
    std::future<nlohmann::json> job_;
    std::string save_;
    bool squad_seen_=false;
    nlohmann::json preview_,claim_;
};
}
