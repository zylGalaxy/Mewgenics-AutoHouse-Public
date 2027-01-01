#include "autohouse/edition.h"
#include "autohouse/husbandry.h"
#include "autohouse/genetics.h"
#include "autohouse/beta_target.h"
#include "autohouse/daily_cleanup.h"
#include "autohouse/evolution.h"
#include <fstream>
#include <iostream>

// Read an archive and emit a report on stdout. No dispatch or deployment path.
int wmain(int argc,wchar_t** argv)try{
#ifdef AUTOHOUSE_USER_EDITION
    constexpr auto edition=autohouse::Edition::user;
#else
    constexpr auto edition=autohouse::Edition::developer;
#endif
    using nlohmann::json;
    if(argc==1){std::cout<<autohouse::capabilities(edition).dump(2)<<'\n';return 0;}
    if(argc!=3&&argc!=4)throw std::runtime_error("Usage: AutoHouseReview snapshot.json daily.json [choices.json]");
    auto load=[](const wchar_t* path){
        std::ifstream in(std::filesystem::path(path),std::ios::binary);
        if(!in)throw std::runtime_error("Cannot open review input");
        return json::parse(in);
    };
    auto s=load(argv[1]);
    const auto cfg=autohouse::daily_plan_config(load(argv[2]));
    if(!autohouse::permits(edition,"population",s.at("game_build_id").get<std::string>(),
        s.at("save_id").get<std::string>(),"House",false)||s.at("house_scene_ready")!=true||
        s.at("complete")!=true||s.at("game_build_id")!=cfg.rules.game_build_id)
        throw std::runtime_error("Review requires a matching complete House archive");
    const auto choices=argc==4?load(argv[3]):json::object();
    if(s.at("source").at("executable_sha256")!=std::string(autohouse::beta_executable_sha256(cfg.rules.game_build_id)))
        throw std::runtime_error("Unverified archive executable");
    if(choices.contains("evolution")){
        const auto& request=choices.at("evolution");
        const auto ledger=autohouse::observe_evolution(s,cfg,request.value("ledger",json(nullptr)),request);
        auto result=autohouse::evolution_review(s,cfg,ledger);
        result["ledger"]=ledger;
        result["protected"]=s.at("evolution").at("holds");
        result["morning"]=autohouse::review_husbandry(s,cfg);
        if(request.contains("previous_plan")){
            const auto& prior=request.at("previous_plan");
            const auto& scope=prior.at("scope");
            bool consistent=scope.at("save_id")==s.at("save_id")&&scope.at("day")==s.at("day");
            bool pending=false;
            unsigned done=0;
            std::set<std::string> seen;
            for(const auto& move:prior.at("moves")){
                const auto id=move.at("id").get<std::string>();
                if(!seen.insert(id).second||!result.at("rows").contains(id)){consistent=false;break;}
                const auto& row=result.at("rows").at(id);
                if(row.at("native_id64")!=move.at("native_id64")){consistent=false;break;}
                if(row.at("room")==move.at("from"))pending=true;
                else if(row.at("room")==move.at("to")&&!pending)++done;
                else {consistent=false;break;}
            }
            result["readback"]={{"consistent",consistent},{"observed_prefix",consistent?json(done):json(nullptr)},
                {"complete",consistent&&!pending},{"session_changed",scope.at("session_id")!=s.at("source").at("session_id")},
                {"resume_authorized",false}};
        }
        std::cout<<result.dump()<<'\n';return 0;
    }
    if(choices.value("inventory",false)){
        using namespace autohouse;
        auto h=house_from_json(s);
        const auto settings=planner_settings(s,cfg.planner);
        const auto rooms=settings.managed_rooms();
        auto census=resident_census(s);
        if(census.at("ready")!=true)throw std::runtime_error("Ambiguous identities");
        json index=json::object();
        for(auto& c:h.cats){
            c.managed=c.managed&&rooms.contains(c.room_id);
            index[c.id]={{"available",available_donor(c)},{"managed",c.managed},{"active",c.skills},
                {"passive",c.passives},{"known",c.skills_known&&c.passives_known},{"parts",c.parts},
                {"display_active",c.displayed_skills},{"display_passive",c.displayed_passives}};
        }
        const auto away=choices.value("away",std::set<std::string>{});
        auto remaining=h;
        for(auto& c:remaining.cats)if(away.contains(c.id))c.in_adventure_box=true;
        const auto stock=donor_stock(h,cfg.policy);
        json report={{"members",index},{"stock",stock},{"after",donor_stock(remaining,cfg.policy)},
            {"night",overnight_review(s,h,settings,census,json::array(),stock,cfg.husbandry)},
            {"game_writes",false},{"pairs",json::array()}};
        for(const auto& a:h.cats)if(available_donor(a))for(const auto& b:h.cats)
            if(a.id<b.id&&available_donor(b)&&a.compatibility.contains(b.id)&&b.compatibility.contains(a.id)&&
                ordinary_pair(a,b,true)==true)report["pairs"].push_back({a.id,b.id});
        std::cout<<report.dump()<<'\n';return 0;
    }
    auto report=autohouse::review_husbandry(s,cfg,json::object(),choices);
    if(choices.contains("cleanup")){
        auto cleanup=autohouse::daily_cleanup_config(choices.at("cleanup"));
        if(s.at("save_id")!=cleanup.save_id)throw std::runtime_error("Cleanup scope mismatch");
        // Work on an in-memory projection only. Do not emit a dispatchable request.
        auto projection=s;projection["management_ready"]=true;
        const auto journal=autohouse::open_daily_cleanup(cleanup,s.at("source").at("executable_sha256"),nullptr);
        const auto row=autohouse::prepare_daily_cleanup(cleanup,journal,projection,0,&cfg);
        report["cleanup_preview"]=row.is_null()?json(nullptr):row.at("request").at("actions");
    }
    if(report.at("census").at("ready")==true){
        const auto h=autohouse::house_from_json(s);
        report["adoptions"]=autohouse::select_stray_adoptions(s,h,cfg.policy,
            autohouse::planner_settings(s,cfg.planner),autohouse::adoption_limit(s,cfg));
    }
    std::cout<<report.dump(2)<<'\n';
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
