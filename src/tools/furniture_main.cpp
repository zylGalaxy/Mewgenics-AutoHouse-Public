#include "autohouse/furniture.h"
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
        if(argc==2&&std::wstring_view(argv[1])==L"--help") {
            std::cout<<"AutoHouseFurniture snapshot policy planner rules scenario new-output\n"
                     <<"Offline only. Use a complete archive and adaptive competition planner. "
                     <<"Provide a new output path.\n";
            return 0;
        }
        if(argc!=7)throw std::runtime_error("AutoHouseFurniture snapshot policy planner rules scenario new-output");
        if(std::filesystem::exists(argv[6]))throw std::runtime_error("Output already exists");
        const auto snapshot=load_house_snapshot(argv[1]);
        const auto targets=read(argv[2]);
        const auto policy=policy_from_json(targets);
        const auto settings=read(argv[3]);
        const auto rules=rules_from_json(read(argv[4]));
        auto config=read(argv[5]);
#ifdef AUTOHOUSE_USER_EDITION
        if(!config.contains("start_from_current"))config["start_from_current"]=true;
        if(!config.contains("minimal_moves"))config["minimal_moves"]=true;
#endif
        auto report=optimize_furniture(snapshot,policy,settings,rules,config);
        report["policy"]=targets;
        report["planner"]=settings;
        write_json(argv[6],report);
        const auto& preview=report.at("preview");
        std::cout<<"Offline selection: "<<report.at("selected").get<std::string>()
                 <<", store "<<preview.at("store_first").size()<<", place "<<preview.at("place_after_storage").size()
                 <<", cat moves "<<preview.at("cat_moves_after_reobserve").size()<<". No game writes.\n";
        return 0;
    } catch(const std::exception& e) {std::cerr<<"AutoHouseFurniture: "<<e.what()<<'\n';return 1;}
}
