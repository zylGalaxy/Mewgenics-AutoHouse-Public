#include "autohouse/catalog.h"
#include "autohouse/genetics.h"
#include "autohouse/breeding.h"
#include "autohouse/snapshot.h"
#include "autohouse/diagnostics.h"
#include "autohouse/disposition.h"
#include <fstream>
#include <iostream>
#include <map>
#include <algorithm>

namespace {
nlohmann::json read(const std::filesystem::path& path) {
    if(std::filesystem::file_size(path)>64ull*1024*1024)throw std::runtime_error("JSON input exceeds 64 MiB");
    std::ifstream stream(path);
    if(!stream) throw std::runtime_error("Cannot open input JSON");
    return nlohmann::json::parse(stream);
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        std::map<std::wstring,std::filesystem::path> args;
        double stimulation=0.;
        std::string import_cat;
        bool disposition=false;
        for(int i=1;i<argc;++i) {
            std::wstring option=argv[i];
            if(option==L"--help") {
                std::cout<<"AutoHouseAnalyze --snapshot <json> --policy <json> --rules <json> --output <json> [--catalog <json>] [--stimulation <number>] [--import-profile <cat-id>] [--disposition-preview [--tasks <json>]]\n";
                return 0;
            }
            if(option==L"--disposition-preview") {if(disposition)throw std::runtime_error("Duplicate disposition preview option");disposition=true;continue;}
            if(i+1>=argc) throw std::runtime_error("Missing option value");
            if(option==L"--stimulation") {
                const std::wstring value=argv[++i];std::size_t used=0;stimulation=std::stod(value,&used);
                if(used!=value.size()) throw std::runtime_error("Invalid stimulation argument");
            }
            else if(option==L"--import-profile") import_cat=std::filesystem::path(argv[++i]).string();
            else if(option==L"--snapshot"||option==L"--policy"||option==L"--rules"||option==L"--output"||option==L"--catalog"||option==L"--tasks") args[option]=argv[++i];
            else throw std::runtime_error("Unknown option");
        }
        for(const auto* required:{L"--snapshot",L"--policy",L"--rules",L"--output"}) if(!args.contains(required)) throw std::runtime_error("Missing required option; use --help");
        if(args.contains(L"--tasks")&&!disposition)throw std::runtime_error("Tasks require disposition preview mode");
        for(const auto& [key,path]:args) if(key!=L"--output"&&std::filesystem::weakly_canonical(path)==std::filesystem::weakly_canonical(args.at(L"--output")))
            throw std::runtime_error("Output must differ from inputs");
        auto snapshot=autohouse::load_house_snapshot(args.at(L"--snapshot"));
        if(args.contains(L"--catalog")) autohouse::annotate_saved_house(snapshot,autohouse::Catalog::load(args.at(L"--catalog")));
        auto house=autohouse::house_from_json(snapshot);
        house.live=false;house.planning_ready=false; // Archived observations are never execution inputs.
        const auto policy_input=read(args.at(L"--policy"));auto policy=autohouse::policy_from_json(policy_input);
        if(disposition&&!import_cat.empty())throw std::runtime_error("Disposition preview requires an explicit saved Policy, without an implicit imported Profile");
        const auto rules=autohouse::rules_from_json(read(args.at(L"--rules")));
        autohouse::apply_rules(house,rules);
        nlohmann::json imported=nullptr;
        if(!import_cat.empty()) {
            const auto cat=std::find_if(house.cats.begin(),house.cats.end(),[&](const auto& c){return c.id==import_cat;});
            if(cat==house.cats.end()) throw std::runtime_error("Profile source cat is absent");
            auto profile=autohouse::profile_from_cat(*cat,"cat:"+import_cat);
            if(std::any_of(policy.profiles.begin(),policy.profiles.end(),[&](const auto& p){return p.id==profile.id;})) throw std::runtime_error("Imported Profile ID already exists");
            imported=autohouse::profile_to_json(profile);policy.profiles.push_back(std::move(profile));
        }
        nlohmann::json report={{"schema_version",1},{"report_kind","offline_m2_analysis"},
            {"source_snapshot_kind",house.source_kind},{"day",house.day},{"game_writes",false},{"planning_ready",false},{"cat_count",house.cats.size()},{"pedigree_count",house.pedigree.size()},
            {"assets",autohouse::analyze_assets(house,policy)},
            {"breeding",autohouse::analyze_breeding(house,policy,rules,stimulation)},{"imported_profile",imported}};
        if(snapshot.contains("catalog_annotation")) report["catalog_annotation"]=snapshot["catalog_annotation"];
        if(disposition)report["disposition_preview"]=autohouse::disposition_preview(snapshot,policy_input,args.contains(L"--tasks")?read(args.at(L"--tasks")):
            nlohmann::json{{"schema_version",1},{"save_id",house.save_id},{"tasks",nlohmann::json::array()}});
        autohouse::write_json(args.at(L"--output"),report);
        std::cout<<"Offline analysis: "<<house.cats.size()<<" cats, "<<report["breeding"]["candidate_count"]<<" potential pairs ("
            <<report["breeding"]["unknown_compatibility_count"]<<" with unknown compatibility). No game actions.\n";
        return 0;
    } catch(const std::exception& e){std::cerr<<"AutoHouseAnalyze: "<<e.what()<<'\n';return 1;}
}
