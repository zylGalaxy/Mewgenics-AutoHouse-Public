#include "autohouse/population.h"
#include "autohouse/snapshot.h"
#include "autohouse/diagnostics.h"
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
        if(argc!=7&&(argc!=9||std::wstring(argv[7])!=L"--initial-plan"))
            throw std::runtime_error("AutoHousePopulation snapshot policy planner rules scenario new-output [--initial-plan report]");
        if(std::filesystem::exists(argv[6]))throw std::runtime_error("Output already exists");
        const auto snapshot=load_house_snapshot(argv[1]);
        const auto policy=policy_from_json(read(argv[2]));
        const auto settings=planner_settings(snapshot,read(argv[3]));
        const auto rules=rules_from_json(read(argv[4]));
        const auto config=read(argv[5]);
        json moves;
        if(argc==9){
            const auto plan=read(argv[8]);
            const auto& preview=plan.at("action_preview");
            if(plan.at("report_kind")!="offline_m3_room_plan"||plan.at("status")!="offline_feasible"||
                plan.at("save_id")!=snapshot.at("save_id")||plan.at("day")!=snapshot.at("day")||
                plan.at("state_version")!=house_from_json(snapshot).version||
                plan.at("source_session_id")!=snapshot.at("source").at("session_id")||
                plan.at("game_build_id")!=snapshot.at("game_build_id")||
                plan.at("executable_sha256")!=snapshot.at("source").at("executable_sha256")||
                preview.at("sequence_feasible")!=true||!preview.at("blocked_moves").empty())
                throw std::runtime_error("Expected a feasible plan from this observation");
            moves=preview.at("actions");
        }
        const auto report=simulate_population(snapshot,policy,settings,rules,config,argc==9?&moves:nullptr);
        write_json(argv[6],report);
        return 0;
    } catch(const std::exception& e) {std::cerr<<"AutoHousePopulation: "<<e.what()<<'\n';return 1;}
}
