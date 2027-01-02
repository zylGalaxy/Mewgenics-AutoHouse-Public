#include "autohouse/planner.h"
#include "autohouse/scheduler.h"
#include "autohouse/snapshot.h"
#include "autohouse/diagnostics.h"
#include "autohouse/monte_carlo.h"
#include "autohouse/lookahead.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/beta_target.h"
#include "autohouse/daily_plan.h"
#include <fstream>
#include <iostream>
#include "autohouse/planning_slot.h"
#include <climits>

namespace {
nlohmann::json read(const std::filesystem::path& path) {
    std::ifstream stream(path);if(!stream) throw std::runtime_error("Cannot open JSON input");
    if(std::filesystem::file_size(path)>64ull*1024*1024) throw std::runtime_error("JSON input exceeds 64 MiB");
    return nlohmann::json::parse(stream);
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        autohouse::PlanningSlot slot;
        std::map<std::wstring,std::filesystem::path> args;bool separate=false,manual=false,auto_lookahead=false,cleanup_poop=false;
        for(int i=1;i<argc;++i) {
            const std::wstring option=argv[i];
            if(option==L"--help") {
                std::cout<<"AutoHousePlan --snapshot <json> --policy <json> --rules <json> --planner <json> --output <json> [--tasks <json>] [--start-tasks <routes.json>] [--journal <json>] [--birth-sample <json>] [--mc <json>] [(--lookahead <routes.json> | --auto-lookahead) --catalog <catalog.json>] [--cleanup-poop] [--manual [--separate-mutations]]\n"
                    <<"AutoHousePlan --snapshot <json> --daily-config <json> --catalog <catalog.json> --output <json>\n";
                return 0;
            }
            if(option==L"--separate-mutations") {separate=true;continue;}
            if(option==L"--manual") {manual=true;continue;}
            if(option==L"--auto-lookahead") {if(auto_lookahead)throw std::runtime_error("Duplicate auto-lookahead option");auto_lookahead=true;continue;}
            if(option==L"--cleanup-poop") {if(cleanup_poop)throw std::runtime_error("Duplicate cleanup-poop option");cleanup_poop=true;continue;}
            if(option!=L"--snapshot"&&option!=L"--policy"&&option!=L"--rules"&&option!=L"--planner"&&option!=L"--output"&&option!=L"--tasks"&&option!=L"--start-tasks"&&option!=L"--journal"&&option!=L"--birth-sample"&&option!=L"--mc"&&option!=L"--lookahead"&&option!=L"--catalog"&&option!=L"--daily-config") throw std::runtime_error("Unknown option");
            if(i+1>=argc||args.contains(option)) throw std::runtime_error("Missing/duplicate argument");
            args[option]=argv[++i];
        }
        for(const auto* key:{L"--snapshot",L"--output"}) if(!args.contains(key)) throw std::runtime_error("Missing required argument; use --help");
        const auto& output=args.at(L"--output");
        for(const auto& [key,path]:args) if(key!=L"--output"&&
            ((std::filesystem::exists(output)&&std::filesystem::equivalent(path,output))||
                std::filesystem::weakly_canonical(path)==std::filesystem::weakly_canonical(output)))
            throw std::runtime_error("Output must differ from every input");
        const auto snapshot=autohouse::load_house_snapshot(args.at(L"--snapshot"));
        if (args.contains(L"--daily-config")) {
            if (separate || args.size()!=4 || !args.contains(L"--catalog") || manual || auto_lookahead || cleanup_poop)
                throw std::runtime_error("Daily preview uses only snapshot, daily config, catalog and output");
            const autohouse::Catalog catalog(read(args.at(L"--catalog")));
            if (catalog.data().at("game_build_id")!=snapshot.at("game_build_id"))
                throw std::runtime_error("Daily catalog build differs from the snapshot");
            const auto config=autohouse::daily_plan_config(read(args.at(L"--daily-config")));
            const auto report=autohouse::build_daily_plan(snapshot,config,catalog);
            autohouse::write_json(output,report);
            std::cout<<"Daily room preview: "<<report.at("status").get<std::string>()<<". No game actions.\n";
            return 0;
        }
        for(const auto* key:{L"--policy",L"--rules",L"--planner"}) if(!args.contains(key)) throw std::runtime_error("Missing required argument; use --help");
        if(auto_lookahead&&args.contains(L"--lookahead"))throw std::runtime_error("Choose explicit or automatic lookahead routes");
        if((auto_lookahead||args.contains(L"--lookahead"))!=args.contains(L"--catalog"))throw std::runtime_error("Lookahead and its build-matched catalog must be supplied together");
        auto house=autohouse::house_from_json(snapshot);house.live=false;house.planning_ready=false;
        const auto policy_input=read(args.at(L"--policy"));auto policy=autohouse::policy_from_json(policy_input);
        const auto rules=autohouse::rules_from_json(read(args.at(L"--rules")));
        if (snapshot.at("snapshot_kind") == "live_house" && !autohouse::beta_executable_sha256(rules.game_build_id).empty())
            autohouse::require_beta_enhancement_match(snapshot, rules);
        std::optional<autohouse::Catalog> catalog;
        if(args.contains(L"--catalog")) {
            catalog.emplace(read(args.at(L"--catalog")));
            if(catalog->data().at("game_build_id")!=snapshot.at("game_build_id"))throw std::runtime_error("Lookahead catalog build differs");
        }
        autohouse::apply_rules(house,rules);
        auto settings=autohouse::planner_settings(snapshot,read(args.at(L"--planner")));
        if(separate){
            if(!manual||args.contains(L"--mc")||!settings.adaptive_rooms||!settings.search_move_budget)
                throw std::runtime_error("Separation requires a manual adaptive preview with a movement budget and no MC override");
            settings.separate_mutations=true;
        }
        auto tasks=args.contains(L"--tasks")?read(args.at(L"--tasks")):nlohmann::json{{"schema_version",1},{"save_id",house.save_id},{"tasks",nlohmann::json::array()}};
        tasks=autohouse::update_tasks(house,policy,tasks);
        if(args.contains(L"--start-tasks")) {
            const auto starts=read(args.at(L"--start-tasks"));
            if(starts.at("schema_version")!=1||!starts.at("routes").is_array()||starts.at("routes").empty()||starts.at("routes").size()>16)
                throw std::runtime_error("Start-tasks needs 1..16 explicitly selected routes");
            const auto managed=settings.managed_rooms();
            for(const auto& route:starts.at("routes")) {
                tasks=autohouse::start_backcross_task(house,policy,tasks,route,route.at("id").get<std::string>());
                const auto participants=tasks.at("tasks").back().at("participants").get<std::set<std::string>>();
                for(const auto& cat:house.cats)if(participants.contains(cat.id)&&!managed.contains(cat.room_id))
                    throw std::runtime_error("Task registration cannot use manual or unassigned residents");
            }
            tasks=autohouse::update_tasks(house,policy,tasks);
        }
        if(!tasks.at("tasks").empty())settings.task_frontiers=autohouse::task_frontiers(tasks);
        const auto protection=autohouse::task_protection(tasks);settings.task_ids.insert(protection.begin(),protection.end());
        const auto tracking=snapshot.value("runtime_task_tracking",nlohmann::json::object());
        if (tracking.value("in_scope",false)) {
            if (!tracking.value("ready",false)) throw std::runtime_error("Runtime task protection unavailable");
            const auto ids=tracking.at("protected_ids").get<std::set<std::string>>();
            settings.task_ids.insert(ids.begin(),ids.end());
        }
        const auto journal=args.contains(L"--journal")?read(args.at(L"--journal")):nlohmann::json{{"schema_version",1},{"save_id",house.save_id},{"runs",nlohmann::json::array()}};
        const auto schedule=autohouse::scheduler_status(house,journal,manual);
        // Keep boxed identities for task observation above. They cannot occupy a
        // simulated room. The forecast checks the original snapshot and box count.
        if(args.contains(L"--mc"))std::erase_if(house.cats,[](const auto& c){return c.in_adventure_box;});
        auto report=autohouse::plan_rooms(house,policy,rules,settings);
        policy=settings.with_stock_protection(policy);
        if (args.contains(L"--mc") || args.contains(L"--birth-sample"))
            report["outcome_policy"] = {{"settings", policy_input}, {"effective_protected_ids", policy.protected_ids}};
        const auto propose_routes=[&](const nlohmann::json* comparison) {
            const auto generations=policy_input.value("planning",nlohmann::json::object()).value("lookahead_generations",nlohmann::json(3));
            if(!generations.is_number_integer()||generations.get<long long>()<2||generations.get<long long>()>3)
                throw std::runtime_error("Automatic lookahead needs 2..3 generations");
            if(report.at("status")=="offline_feasible") {
                report["backcross_proposals"]=autohouse::propose_beta_backcrosses(snapshot,policy,report,generations.get<unsigned>(),16,comparison);
                const auto& input=report.at("backcross_proposals").at("input");
                if(!input.at("routes").empty())report["conditional_backcross_lookahead"]=autohouse::analyze_beta_backcrosses(snapshot,policy,rules,
                    *catalog,input);
            }
        };
        if(auto_lookahead&&!args.contains(L"--mc"))propose_routes(nullptr);
        if(args.contains(L"--lookahead"))report["conditional_backcross_lookahead"]=autohouse::analyze_beta_backcrosses(snapshot,policy,rules,
            *catalog,read(args.at(L"--lookahead")));
        report["source_session_id"]=snapshot.at("source").value("session_id",nlohmann::json(nullptr));
        if(args.contains(L"--mc")) {
            const auto mc=read(args.at(L"--mc"));
            if(!mc.is_object())throw std::runtime_error("MC options must be an object");
            for(auto it=mc.begin();it!=mc.end();++it)
                if(it.key()!="samples"&&it.key()!="seed"&&it.key()!="coverage_days"&&it.key()!="move_cost")
                    throw std::runtime_error("Unknown MC setting");
            const auto integer=[&](const char* key,unsigned fallback,unsigned maximum) {
                if(!mc.contains(key))return fallback;
                if(!mc.at(key).is_number_integer()||mc.at(key).get<long long>()<0||mc.at(key).get<long long>()>maximum)
                    throw std::runtime_error("Invalid MC sample/seed setting");
                return mc.at(key).get<unsigned>();
            };
            if(mc.contains("move_cost")&&!mc.at("move_cost").is_number())throw std::runtime_error("Numeric move cost required");
            autohouse::CoverageOptions coverage{integer("coverage_days",0,14),mc.value("move_cost",0.)};
            coverage.assume_boxed_away=true;
            nlohmann::json layouts=nlohmann::json::object();
            for(const auto* name:{"original","greedy","annealed"})
                if(report.contains(name)&&report[name].is_object()&&report[name].at("feasible")==true)
                    layouts[name]=report[name].at("assignment");
            if(!layouts.empty()) {
                report["monte_carlo_comparison"]=autohouse::compare_beta_layouts(snapshot,policy,rules,layouts,
                    integer("samples",1024,100000),integer("seed",settings.seed,2147483647),
                    report.contains("conditional_backcross_lookahead")?&report.at("conditional_backcross_lookahead"):nullptr,coverage);
                if(auto_lookahead) {
                    propose_routes(&report.at("monte_carlo_comparison"));
                    if(report.contains("conditional_backcross_lookahead"))report["monte_carlo_comparison"]=autohouse::compare_beta_layouts(
                        snapshot,policy,rules,layouts,integer("samples",1024,100000),integer("seed",settings.seed,2147483647),
                        &report.at("conditional_backcross_lookahead"),coverage);
                }
                autohouse::finalize_beta_room_plan(report,report.at("monte_carlo_comparison"),policy.all7);
            }
        }
        if(args.contains(L"--birth-sample")) {
            const auto sample=read(args.at(L"--birth-sample"));
            if(sample.at("schema_version")!=1 || sample.at("complete_candidate_sample")!=true ||
                sample.at("game_build_id")!=rules.game_build_id || sample.at("executable_sha256")!=rules.executable_sha256)
                throw std::runtime_error("Birth sample must be complete and match the RuleSet executable identity");
            autohouse::require_beta_enhancement_match(sample, rules);
            const auto& source=snapshot.at("source");
            if ((sample.contains("session_id") && (!sample.at("session_id").is_string() ||
                    sample.at("session_id")=="" || sample.at("session_id")!=source.at("session_id"))) ||
                (sample.contains("process_id") && sample.at("process_id")!=source.at("process_id")))
                throw std::runtime_error("Birth sample and pre-night observation belong to different sessions");
            if ((sample.contains("save_id") && sample.at("save_id") != house.save_id) ||
                (sample.contains("day") && sample.at("day") != house.day))
                throw std::runtime_error("Birth sample does not match the snapshot save and night");
            auto selection_rooms = settings.rooms;
            const bool observed_rooms = sample.contains("rooms");
            if (observed_rooms) {
                std::map<std::string, nlohmann::json> at_sort;
                for (const auto& room : sample.at("rooms"))
                    if (!at_sort.emplace(room.at("id").get<std::string>(), room).second)
                        throw std::runtime_error("Duplicate birth sample room");
                for (auto& room : selection_rooms) {
                    const auto observed = at_sort.find(room.id);
                    room.exemption = observed == at_sort.end() ? "unknown" : observed->second.at("exemption").get<std::string>();
                    room.evidence = observed == at_sort.end() ? "" : observed->second.at("evidence").get<std::string>();
                }
            }
            std::vector<autohouse::BirthCandidate> candidates;
            const bool two_pass = autohouse::uses_two_pass_selection(rules.game_build_id);
            for(const auto& row:sample.at("candidates")) {
                if(!row.at("base_stats").is_array() || row.at("base_stats").size()!=7)
                    throw std::runtime_error("Birth sample needs seven joint base stats per candidate");
                for(const auto& stat:row.at("base_stats"))
                    if(!stat.is_number_integer() || (stat.is_number_unsigned() ? stat.get<std::uint64_t>()>INT_MAX :
                        (stat.get<std::int64_t>()<INT_MIN || stat.get<std::int64_t>()>INT_MAX)))
                        throw std::runtime_error("Birth sample stats must be native i32 values");
                candidates.push_back({row.at("id").get<std::string>(),row.at("room_id").get<std::string>(),
                    row.at("event_id").get<std::string>(),row.at("base_stats").get<std::array<int,7>>(),
                    row.value("target_traits",nlohmann::json::object())});
                if (two_pass && row.contains("native_genetic_output")) {
                    const auto& genetics = row.at("native_genetic_output");
                    if (genetics.contains("native_inbreeding_coefficient"))
                        candidates.back().native_inbreeding_coefficient =
                            genetics.at("native_inbreeding_coefficient").get<double>();
                }
            }
            const auto shuffle = sample.at("post_shuffle_ids").get<std::vector<std::string>>();
            if(rules.game_build_id==autohouse::beta_build_27561992) {
                const auto residents=sample.at("native_residents").get<unsigned>();
                if(sample.at("house_type")!=snapshot.at("house_type")||
                    sample.at("native_kept_prefix")!=autohouse::kitten_limit_27561992(
                      sample.at("house_type").get<std::string>(),residents,static_cast<unsigned>(candidates.size())))
                    throw std::runtime_error("Observed kitten limit differs from the house rule");
            }
            const auto selection = rules.game_build_id==autohouse::beta_build_27561992
                ? autohouse::select_births_27561992(candidates,selection_rooms,rules,shuffle,
                    sample.at("house_type").get<std::string>(),sample.at("native_residents").get<unsigned>())
                : two_pass
                ? autohouse::select_births_27215874(candidates, selection_rooms, rules, shuffle,
                    sample.at("coi_post_shuffle_ids").get<std::vector<std::string>>())
                : autohouse::select_births_27136843(candidates, selection_rooms, rules, shuffle);
            report["sample_birth_selection"]={{"known",selection.known},{"retained_ids",selection.retained_ids},
                {"evidence",selection.evidence},{"candidate_count",candidates.size()},
                {"room_evidence_source",observed_rooms?"birth_sample":"planner_scenario"},
                {"scope","conditional supplied joint sample; does not calibrate or change planner objective"}};
            if (selection.known && snapshot.value("complete", false))
                report["observed_sample_metrics"] = autohouse::measure_beta_retained_sample(
                    autohouse::house_from_json(snapshot), policy, sample.at("candidates"), selection.retained_ids);
        }
        report["tasks"]=tasks;report["scheduler"]=schedule;report["journal"]=journal;
        report["cleanup_preview"]=autohouse::action_plan_json(autohouse::plan_cleanup(house,true,settings.with_stock_protection(policy),cleanup_poop));
        autohouse::write_json(args.at(L"--output"),report);
        std::cout<<"Offline M3: "<<report["status"].get<std::string>()<<"; preview only. No game actions.\n";return 0;
    } catch(const std::exception& e) {std::cerr<<"AutoHousePlan: "<<e.what()<<'\n';return 1;}
}
