#include "autohouse/expedition.h"
#include "autohouse/snapshot.h"
#include "autohouse/diagnostics.h"
#include "autohouse/daily_plan.h"
#include <fstream>
#include <iostream>
#include "autohouse/planning_slot.h"

using namespace autohouse;
using nlohmann::json;
namespace {
json read(const std::filesystem::path& file) {
    std::ifstream in(file);
    if(!in||std::filesystem::file_size(file)>64000000)throw std::runtime_error("Bad input");
    return json::parse(in);
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        autohouse::PlanningSlot slot;
        if(argc!=7&&argc!=8)throw std::runtime_error("AutoHouseExpedition snapshot policy planner rules scenario new-output [catalog]");
        if(std::filesystem::exists(argv[6]))throw std::runtime_error("Output already exists");
        const auto snapshot=load_house_snapshot(argv[1]);
        const auto policy_json=read(argv[2]),planner=read(argv[3]),rule_json=read(argv[4]);
        const auto policy=policy_from_json(policy_json);
        const auto settings=planner_settings(snapshot,planner);
        const auto rules=rules_from_json(rule_json);
        const auto config=read(argv[5]);
        json daily;
        if(argc==8) {
            const auto catalog=Catalog::load(argv[7]);
            if(catalog.data().at("game_build_id")!=snapshot.at("game_build_id")||
               catalog.data().at("catalog_version")!=snapshot.at("catalog_annotation").at("catalog_version"))
                throw std::runtime_error("Unexpected expedition catalog");
            const auto schedule=daily_plan_config({{"schema_version",1},{"policy",policy_json},
                {"planner",planner},{"rules",rule_json},{"samples",64},{"execute_moves",false}});
            daily=build_daily_plan(expedition_planning_input(snapshot),schedule,catalog);
        }
        const auto report=expedition_preview(snapshot,policy,settings,rules,config,argc==8?&daily:nullptr);
        write_json(argv[6],report);
        return 0;
    } catch(const std::exception& e) {std::cerr<<"AutoHouseExpedition: "<<e.what()<<'\n';return 1;}
}
