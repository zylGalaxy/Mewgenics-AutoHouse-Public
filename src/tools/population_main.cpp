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
        if(argc!=7)throw std::runtime_error("AutoHousePopulation snapshot policy planner rules scenario new-output");
        if(std::filesystem::exists(argv[6]))throw std::runtime_error("Output already exists");
        const auto snapshot=load_house_snapshot(argv[1]);
        const auto policy=policy_from_json(read(argv[2]));
        const auto settings=planner_settings(snapshot,read(argv[3]));
        const auto rules=rules_from_json(read(argv[4]));
        const auto config=read(argv[5]);
        const auto report=simulate_population(snapshot,policy,settings,rules,config);
        write_json(argv[6],report);
        return 0;
    } catch(const std::exception& e) {std::cerr<<"AutoHousePopulation: "<<e.what()<<'\n';return 1;}
}
