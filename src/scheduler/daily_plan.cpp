#include "autohouse/daily_plan.h"
#include "autohouse/all7_routes.h"
#include "autohouse/evolution.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/breeding.h"
#include "autohouse/daily_cleanup.h"
#include "autohouse/disposition.h"
#include "autohouse/husbandry.h"
#include "autohouse/genetics.h"
#include "autohouse/lookahead.h"
#include "autohouse/management.h"
#include "autohouse/monte_carlo.h"
#include "autohouse/population.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;

DailyPlanConfig daily_plan_config(const json& input) {
    const std::set<std::string> keys{"schema_version","policy","rules","planner","samples","execute_moves",
        "max_daily_disposals","max_daily_adoptions","coverage_days","move_cost","population_validation","auto_plan_once_per_day","husbandry"};
    if (input.at("schema_version") != 1 ||
        !input.at("samples").is_number_integer() || !input.at("planner").is_object() ||
        (input.contains("auto_plan_once_per_day") && !input.at("auto_plan_once_per_day").is_boolean()) ||
        (input.contains("execute_moves") && !input.at("execute_moves").is_boolean()))
        throw std::runtime_error("Invalid daily planning configuration");
    for (auto entry=input.begin();entry!=input.end();++entry)
        if (!keys.contains(entry.key())) throw std::runtime_error("Unknown daily planning configuration key");
    const auto action_limit=[&](const char* key) {
        const auto limit=input.value(key,json(0));
        if (!limit.is_number_integer() || limit.get<std::uint64_t>()>512)
            throw std::runtime_error("Invalid daily population action limit");
        return limit.get<unsigned>();
    };
    const auto samples = input.at("samples").get<long long>();
    const auto generations = input.at("policy").value("planning", json::object()).value("lookahead_generations", json(3));
    if (samples < 2 || samples > 100000 || !generations.is_number_integer() ||
        generations.get<long long>() < 2 || generations.get<long long>() > 3)
        throw std::runtime_error("Invalid daily planning samples or lookahead length");
    const auto days=input.value("coverage_days",json(0));
    const auto cost=input.value("move_cost",0.);
    const auto policy=policy_from_json(input.at("policy"));
    if(!days.is_number_integer() || (days!=0 && days!=7 && days!=14 && days!=30 && days!=60) ||
        !std::isfinite(cost) || cost<0. || (days==0 && cost!=0.) ||
        (days!=0 && (samples<2*days.get<int>() || (policy.profiles.empty() && !policy.all7))))
        throw std::runtime_error("Daily coverage needs targets, 7/14/30/60 nights, two windows and nonnegative move cost");
    const auto population=input.value("population_validation",json(nullptr));
    if(days>=30 && (population.is_null()||population.value("days",14u)<days))
        throw std::runtime_error("Long daily forecasts require matching population validation");
    if(!population.is_null()) {
        validate_population_scenario(population);
        if((population.contains("expeditions")&&!population.at("expeditions").empty())||population.value("initial_adoptions",0u)||
           population.value("compare_skill_purity",false))
            throw std::runtime_error("Trip, admission and skill purity comparisons belong to the offline population simulator only");
        if(days==0 || policy.profiles.size()>16 || !input.at("planner").value("adaptive_rooms",false) ||
            population.at("move_cost")!=cost || population.at("trials").get<unsigned>()<2 ||
            population.at("seed")==input.at("planner").value("seed",1u))
            throw std::runtime_error("Population validation needs coverage, adaptive rooms, matching cost and independent trials");
    }
    return {policy, rules_from_json(input.at("rules")), input.at("policy"),
        input.at("planner"), static_cast<unsigned>(samples), generations.get<unsigned>(), input.value("execute_moves", false),
        action_limit("max_daily_disposals"),action_limit("max_daily_adoptions"),days.get<unsigned>(),cost,population,input.value("auto_plan_once_per_day",true),
        husbandry_settings(input.value("husbandry",json::object()))};
}

void require_daily_runtime_rules(const RuleSet& rules, std::string_view build, std::string_view executable_sha256,
    const RuleSet& enhancements, bool enhancements_apply_to_save) {
    if (rules.game_build_id != build || rules.executable_sha256 != executable_sha256)
        throw std::runtime_error("Daily planner RuleSet must match the Runtime build and executable SHA256");
    require_beta_enhancement_match({{"birth_enhancements", beta_enhancement_settings(enhancements, enhancements_apply_to_save)}}, rules);
}

bool daily_plan_after_cleanup(const json& snapshot, const json& journal) {
    if (!daily_run_is_current(journal, snapshot)) return false;
    const auto& run = journal.at("runs").back();
    return run.value("deferred_dead",json::array()).empty() &&
        (run.at("status") == "verified" || run.at("status") == "recovered") &&
        cleanup_postconditions(snapshot, run.at("request").at("actions"));
}

namespace {
double coverage_margin(const json& comparison,const std::string& name,double cost) {
    for(const auto& pair:comparison.at("paired_differences")) {
        const bool reverse=pair.at("first")==name;
        if(pair.at(reverse?"second":"first")!="original" || pair.at(reverse?"first":"second")!=name)continue;
        const auto& bound=pair.at("second_minus_first_final_metrics").at("window_goal_coverage")
            .at(reverse?"upper":"lower");
        return (reverse?-1.:1.)*bound.at("mean").get<double>()-
            2.*bound.at("monte_carlo_standard_error").get<double>()-cost;
    }
    throw std::runtime_error("Missing paired original-layout coverage");
}

// Freeze the winner before independent draws. Never promote a runner-up
// using the same confirmation samples.
void confirm_plan(json& report,const json& snapshot,const DailyPlanConfig& config,
    const PlannerSettings& settings,const Policy& policy,const json& layouts,
    const json& comparison,CoverageOptions coverage) {
    const auto winner=report.at("final_selection").at("selected_layout");
    auto& check=report["daily_context"]["confirmation"];
    check={{"candidate",winner},{"accepted",false},{"coverage_days",coverage.days},
        {"move_cost",coverage.move_cost},{"reason","no change"}};
    if(!winner.is_string()||winner=="original")return;
    const auto name=winner.get<std::string>();
    report["screening_selection"]=report.at("final_selection");
    if(!layouts.contains("original") || report.at("original").at("action_preview").at("sequence_feasible")!=true) {
        check["reason"]="no feasible baseline";
        report["final_selection"]["selected_layout"]=nullptr;
        report["action_preview"]={{"preview_only",true},{"actions",json::array()}};
        report.erase("final_assignment");
        return;
    }
    const auto& moves=report.at(name).at("action_preview").at("actions");
    const double cost=coverage.move_cost*moves.size();
    const double screening=coverage_margin(comparison,name,cost);
    check["screening_net_lower_with_margin"]=screening;
    bool accept=screening>1e-9;
    check["reason"]="insufficient screening coverage";
    if(accept) {
        auto validation=compare_beta_layouts(snapshot,policy,config.rules,
            {{"original",layouts.at("original")},{name,layouts.at(name)}},config.samples,
            settings.seed^0x9e3779b9u,nullptr,coverage);
        finalize_beta_room_plan(report,validation,config.policy.all7);
        const double margin=coverage_margin(validation,name,cost);
        accept=report.at("final_selection").at("selected_layout")==name && margin>1e-9;
        check["net_lower_with_margin"]=margin;
        check["reason"]=accept?"confirmed":"holdout did not confirm net gain and stock priority";
        report["confirmation_comparison"]=std::move(validation);
    }
    if(accept && !config.population_validation.is_null()) {
        const auto& options=config.population_validation;
        if(moves.size()>options.at("daily_moves").get<unsigned>()) {
            accept=false;
            check["reason"]="population movement budget exceeded";
        } else {
            auto simulation=simulate_population(snapshot,config.policy,settings,config.rules,options,&moves);
            const auto& evidence=simulation.at("branches").at("comparison").at(std::to_string(coverage.days));
            accept=evidence.at("robust_coverage_gain")==true;
            check["reason"]=accept?"confirmed including population turnover":"population gain incomplete or uncertain";
            report["population_validation"]=std::move(simulation);
        }
    }
    check["accepted"]=accept;
    if(!accept) {
        report["final_selection"]["selected_layout"]="original";
        report["action_preview"]=report.at("original").at("action_preview");
        report["action_preview"]["selected_layout"]="original";
        report["final_assignment"]=report.at("original").at("assignment");
    }
}
}

json build_daily_plan(const json& snapshot, const DailyPlanConfig& config, const Catalog& catalog) {
    auto house = house_from_json(snapshot);
    require_beta_enhancement_match(snapshot, config.rules);
    auto settings = planner_settings(snapshot, config.planner);
    const auto tracking = snapshot.value("runtime_task_tracking", json::object());
    if (tracking.value("in_scope", false)) {
        if (!tracking.at("ready").get<bool>()) throw std::runtime_error("Daily planner requires the current runtime task protection");
        const auto protected_ids = tracking.at("protected_ids").get<std::set<std::string>>();
        settings.task_ids.insert(protected_ids.begin(), protected_ids.end());
    }
    const auto policy = settings.with_stock_protection(config.policy);
    for (std::size_t i=0;i<house.cats.size();++i) {
        const auto& raw=snapshot.at("cats").at(i);
        if (raw.value("in_adventure_box",true) || raw.value("location_kind","")!="room")
            house.cats[i].locked=true;
    }
    // User settings determine allowed uses/capacity. Native effects are always
    // rebound from this exact observation before comparing any layout.
    std::map<std::string, const json*> native_rooms;
    for (const auto& room : snapshot.at("rooms"))
        if (!native_rooms.emplace(room.at("id"), &room).second) throw std::runtime_error("Duplicate native room ID");
    for (auto& room : settings.rooms) {
        const auto& raw = *native_rooms.at(room.id);
        const auto& birth = raw.at("native_birth_rules");
        room.stimulation = raw.at("effective_attributes").at("Stimulation").get<double>();
        if (!std::isfinite(room.stimulation)) throw std::runtime_error("Invalid observed room stimulation");
        room.exemption = birth.at("remove_kitten_limit").get<bool>() ? "exempt" : "limited";
        room.evidence = birth.at("source").get<std::string>();
    }
    auto report = plan_rooms(house, config.policy, config.rules, settings);
    report["source_session_id"] = snapshot.at("source").at("session_id");
    report["outcome_policy"] = {{"settings",config.policy_input},{"effective_protected_ids",policy.protected_ids}};
    report["daily_context"] = {{"status", "planned_from_observation"}, {"execution_authorized", false}};
    report["husbandry"]=review_husbandry(snapshot,config);
    if(snapshot.contains("evolution")&&snapshot.at("evolution").value("ready",false))
        report["exploration"]=evolution_review(snapshot,config,snapshot.at("evolution"));
    if (report.at("status") != "offline_feasible") return report;

    const auto pair_counts = [](const json& candidate) {
        std::map<std::string,unsigned> counts;
        for (const auto& pair : candidate.at("matched_pairs"))
            if (pair.at("allocated_profile").is_string()) ++counts[pair.at("allocated_profile").get<std::string>()];
        return counts;
    };
    const auto current_pairs = pair_counts(report.at("original"));
    json layouts = json::object(), excluded=json::array();
    for (const auto* name : {"original", "greedy", "annealed", "capacity_repair"}) {
        if (!report.contains(name)) continue;
        const auto& candidate = report.at(name);
        if (!candidate.is_object() || candidate.at("feasible") != true) continue;
        auto proposed = pair_counts(candidate);
        const bool worsens = std::any_of(current_pairs.begin(), current_pairs.end(), [&](const auto& count) {
            return proposed[count.first]<count.second;
        });
        if (worsens) excluded.push_back(name);
        else layouts[name] = candidate.at("assignment");
    }
    report["daily_context"]["excluded_for_stock_pair_loss"]=std::move(excluded);
    if (layouts.empty()) return report;
    const CoverageOptions coverage{config.coverage_days,config.move_cost,config.coverage_days?8u:1u};
    auto comparison = compare_beta_layouts(snapshot, policy, config.rules, layouts, config.samples, settings.seed,nullptr,coverage);
    if (!policy.profiles.empty()) {
        report["backcross_proposals"] = propose_beta_backcrosses(snapshot, policy, report, config.generations, 16, &comparison);
        const auto& routes = report.at("backcross_proposals").at("input");
        if (!routes.at("routes").empty()) {
            auto projection = analyze_beta_backcrosses(snapshot, policy, config.rules, catalog, routes);
            comparison = compare_beta_layouts(snapshot, policy, config.rules, layouts, config.samples, settings.seed, &projection,coverage);
            report["conditional_backcross_lookahead"] = std::move(projection);
        }
    }
    finalize_beta_room_plan(report, comparison, config.policy.all7);
    if(coverage.days)confirm_plan(report,snapshot,config,settings,policy,layouts,comparison,coverage);
    report["monte_carlo_comparison"] = std::move(comparison);
    return report;
}

namespace {
const char* stock_label(DailyStockAction action) { return action==DailyStockAction::dispose?"daily-disposal":"daily-adoption"; }

json open_daily_journal(const std::string& save_id,const std::string& executable_sha256,
    const std::string& label,const json& stored) {
    if (stored.is_null())
        return {{"schema_version", 1}, {"save_id", save_id}, {"executable_sha256", executable_sha256}, {"runs", json::array()}};
    if (stored.at("schema_version") != 1 || stored.at("save_id") != save_id ||
        stored.at("executable_sha256") != executable_sha256 || !stored.at("runs").is_array())
        throw std::runtime_error("Daily action journal identity or schema mismatch: "+label);
    long long previous_day = -1;
    for (const auto& run : stored.at("runs")) {
        const auto day = run.at("day").get<long long>();
        const auto& status = run.at("status");
        const auto& request = run.at("request");
        if (day <= previous_day ||
            (status != "claimed" && status != "verified" && status != "recovered" && status != "failed") ||
            request.at("save_id") != save_id || request.at("day") != day ||
            request.at("request_id") != label + "-" + std::to_string(day) ||
            request.at("execute") != true || !request.at("actions").is_array())
            throw std::runtime_error("Daily action journal has invalid or duplicate day records: "+label);
        previous_day = day;
    }
    return stored;
}

bool may_claim(const json& snapshot,const json& journal) {
    const auto& runs=journal.at("runs");
    const auto day=snapshot.at("day").get<long long>();
    return day>=0 && (runs.empty() || runs.back().at("day").get<long long>()<day) &&
        snapshot.at("snapshot_kind")=="live_house" && snapshot.at("complete")==true && snapshot.at("house_scene_ready")==true &&
        snapshot.at("management_ready")==true && snapshot.at("save_id")==journal.at("save_id") &&
        snapshot.at("source").at("executable_sha256")==journal.at("executable_sha256") &&
        !snapshot.at("source").at("session_id").get_ref<const std::string&>().empty();
}

bool stock_postconditions(const json& snapshot, const json& actions, bool require_destination) {
    const auto& cats = snapshot.at("cats");
    return std::all_of(actions.begin(), actions.end(), [&](const json& action) {
        const auto cat = std::find_if(cats.begin(), cats.end(), [&](const json& row) {
            return row.at("id") == action.at("subject_id");
        });
        if (action.at("kind") == "DiscardLiveCat") return cat == cats.end();
        return action.at("kind") == "AcceptStray" && cat != cats.end() &&
            cat->at("stray") == false && cat->at("alive") == true &&
            (!require_destination || cat->at("room_id") == action.at("target_room"));
    });
}

}
json select_stray_adoptions(const json& snapshot,const House& house,const Policy& policy,const PlannerSettings& settings,unsigned limit) {
    json actions=json::array();
    if (!limit||!policy.asset_library_initialized) return actions;
    const auto tracking=snapshot.value("runtime_task_tracking",json::object());
    if(tracking.value("in_scope",false)&&!tracking.value("ready",false))return actions;
    const auto tasks=tracking.value("protected_ids",std::set<std::string>{});
    std::map<std::string,unsigned> population;
    if(snapshot.contains("pending_returns")){
        const auto census=resident_census(snapshot);
        if(census.at("ready")!=true)return actions;
        population=census.at("reserved").get<std::map<std::string,unsigned>>();
    }
    std::vector<const Cat*> strays;
    for (const auto& cat:house.cats) {
        if (!cat.stray) {if(cat.housed())++population[cat.room_id];}
        else if (cat.alive==true && !cat.locked && !policy.protected_ids.contains(cat.id)) strays.push_back(&cat);
    }
    const auto managed=settings.managed_rooms();
    std::set<std::string> safe;
    unsigned available=0,care=0;
    for(const auto& room:settings.rooms)if(room.safe&&room.role!="manual"&&
        !(house.save_id=="steamcampaign03.sav"&&room.id=="Floor1_Small")){
        safe.insert(room.id);
        if(room.capacity>population[room.id])available+=room.capacity-population[room.id];
    }
    for(const auto& c:house.cats)if(!c.stray&&c.alive==true&&c.housed()&&c.needs_care()&&
        managed.contains(c.room_id)&&!safe.contains(c.room_id))++care;
    if(available<=care)return actions;
    limit=std::min(limit,available-care);

    // An alternative at one logical slot fills one gap. Count only currently
    // available sources, then update after every proposed admission.
    using Keys=std::set<std::string>;
    auto traits=[&](const Cat& c){
        Keys found;
        auto collect=[&](const auto& goal,const auto& parts,const auto& active,const auto& passive){
            for(unsigned i=0;i<10;++i)for(const auto& [id,mass]:c.parts[i])if(mass>0&&parts[i].contains(id))
                found.insert(goal+"/slot/"+slot_names[i]);
            if(c.skills_known)for(const auto& id:c.skills)if(active.contains(id))found.insert(goal+"/active/"+id);
            if(c.passives_known)for(const auto& id:c.passives)if(passive.contains(id))found.insert(goal+"/passive/"+id);
        };
        for(const auto& p:policy.profiles)collect(p.id,p.allowed,p.skills,p.passives);
        collect(std::string{},policy.valuable_parts,policy.valuable_skills,policy.valuable_passives);
        return found;
    };
    std::map<std::string,unsigned> stock;
    for(const auto& c:house.cats)if(available_donor(c)&&managed.contains(c.room_id))
        for(const auto& trait:traits(c))++stock[trait];
    struct Candidate {const Cat* cat;Keys traits;unsigned mates,unrelated;bool protected_asset;std::string outcross;};
    std::vector<Candidate> options;
    for (const auto* cat:strays) {
        const auto raw=std::find_if(snapshot.at("cats").begin(),snapshot.at("cats").end(),[&](const json& value) {
            return value.at("id")==cat->id;
        });
        if (raw==snapshot.at("cats").end()||raw->value("location_kind","")!="outside_or_unassigned" ||
            raw->value("in_adventure_box",true)) continue;
        auto keys=traits(*cat);
        const bool protected_asset=!keys.empty()||settings.safe_ids.contains(cat->id)||
            settings.task_ids.contains(cat->id)||tasks.contains(cat->id);
        Candidate option{cat,std::move(keys),0,0,protected_asset,{}};
        for (const auto& room:settings.rooms) {
            if (!room.safe || room.role=="manual" || population[room.id]>=room.capacity ||
                (house.save_id=="steamcampaign03.sav"&&room.id=="Floor1_Small")) continue;
            const auto& kin=raw->at("native_pair_kinship");
            if(cat->breeding_type==BreedingType::unknown||!cat->fertility||*cat->fertility<=0.||!room.breeding)continue;
            for(const auto& mate:house.cats){
                    if (!available_donor(mate)||mate.room_id != room.id || !mate.fertility || *mate.fertility <= 0. ||
                        (policy.simplify_breeding_types && (cat->breeding_type != BreedingType::ordinary ||
                                                          mate.breeding_type != BreedingType::ordinary))) continue;
                    const auto compatible = room.native_allow_same_sex ?
                        beta_room_birth_pair(*cat, mate, *room.native_allow_same_sex) :
                        ordinary_pair(*cat, mate, policy.simplify_breeding_types);
                    if(compatible!=true)continue;
                    ++option.mates;
                    if(kin.contains(mate.id)&&kin.at(mate.id).is_number()&&kin.at(mate.id).get<double>()>=0.&&
                        kin.at(mate.id).get<double>()<.03){
                        ++option.unrelated;
                        if(room.role=="outcross"||(policy.outcross_all7&&seven_mask(mate)==127))
                            option.outcross=room.id;
                    }
            }
        }
        if(protected_asset||!option.outcross.empty())options.push_back(std::move(option));
    }
    while(actions.size()<limit&&!options.empty()){
        auto rank=[&](const Candidate& candidate){
            int missing=0,duplicates=0;
            for(const auto& key:candidate.traits){
                auto n=stock.find(key);
                if(n==stock.end())++missing;else duplicates+=n->second;
            }
            return std::tuple{-missing,-int(candidate.mates),-int(candidate.unrelated),duplicates,candidate.cat->id};
        };
        auto pick=std::ranges::min_element(options,{},rank);
        if(policy.lineage_target>0&&!pick->protected_asset&&has_seven_founder(house)){
            const int incoming=int(actions.size())+1;
            if(settings.residents<0||settings.demand<0||settings.stock<0||
               settings.residents+incoming>policy.lineage_target+5||
               settings.stock<settings.demand+incoming){
                options.erase(pick);
                continue;
            }
        }
        std::string dest;
        for(const auto& room:settings.rooms)if(safe.contains(room.id)&&population[room.id]<room.capacity){
            if(room.id==pick->outcross){dest=room.id;break;}
            if(pick->protected_asset&&dest.empty())dest=room.id;
        }
        if(!dest.empty()){
            actions.push_back({{"kind","AcceptStray"},{"subject_id",pick->cat->id},{"target_room",dest}});
            ++population[dest];
            for(const auto& key:pick->traits)++stock[key];
        }
        options.erase(pick);
    }
    return actions;
}

json open_daily_moves(const std::string& save_id,const std::string& executable_sha256,const json& stored) {
    return open_daily_journal(save_id,executable_sha256,"daily-moves",stored);
}

json prepare_daily_moves(const DailyPlanConfig& config, const json& journal, const json& snapshot, const json& report) {
    // The two independent previews must not consume the same safe vacancy.
    if(report.contains("exploration")&&(!report.at("exploration").at("moves").empty()||
        !report.at("exploration").at("blocked").empty()||report.at("exploration").at("paused")==true))return nullptr;
    if (!config.execute_moves || !may_claim(snapshot,journal) ||
        report.at("status") != "offline_feasible" || !report.contains("final_selection") ||
        !report.at("final_selection").at("selected_layout").is_string())
        return nullptr;
    const auto day = snapshot.at("day").get<long long>();
    const auto house = house_from_json(snapshot);
    const auto& session = snapshot.at("source").at("session_id");
    if (report.at("source_session_id") != session || report.at("save_id") != snapshot.at("save_id") ||
        report.at("day") != day || report.at("state_version") != house.version ||
        report.at("game_build_id") != house.game_build_id || report.at("executable_sha256") != house.executable_sha256)
        return nullptr;
    const auto& preview = report.at("action_preview");
    const auto& actions = preview.at("actions");
    if(config.coverage_days && !actions.empty()) {
        const auto check=report.value("daily_context",json::object()).value("confirmation",json::object());
        const auto selected=report.at("final_selection").at("selected_layout").get<std::string>();
        if(!config.population_validation.is_null()) {
            if(!report.contains("population_validation"))return nullptr;
            const auto& evidence=report.at("population_validation");
            if(evidence.at("scenario")!=config.population_validation || evidence.at("initial_moves")!=actions ||
                evidence.at("branches").at("comparison").at(std::to_string(config.coverage_days)).at("robust_coverage_gain")!=true)
                return nullptr;
        }
        if(!check.value("accepted",false) || check.value("candidate","")!=selected ||
            check.value("coverage_days",0u)!=config.coverage_days || check.value("move_cost",-1.)!=config.move_cost ||
            !report.contains(selected) || report.at(selected).at("action_preview").at("actions")!=actions)
            return nullptr;
    }
    if (preview.at("sequence_feasible") != true || !preview.at("blocked_moves").empty() || !actions.is_array() ||
        !std::all_of(actions.begin(), actions.end(), [](const json& action) { return action.at("kind") == "MoveCat"; }))
        return nullptr;
    json request = {{"schema_version", 1}, {"request_id", "daily-moves-" + std::to_string(day)}, {"execute", true},
        {"save_id", house.save_id}, {"day", day}, {"session_id", session}, {"state_version", snapshot.at("state_version")},
        {"actions", actions}, {"planner_context", {{"schema_version", 1}, {"sequence_feasible", true},
            {"blocked_moves", json::array()}, {"policy", config.policy_input}, {"settings", config.planner}}}};
    return {{"day", day}, {"status", "claimed"}, {"disk_readback_verified", false}, {"request", std::move(request)}};
}

void finish_daily_moves(json& run, const json& result) {
    const auto& request = run.at("request");
    const auto& actions = request.at("actions");
    const bool changed = !actions.empty();
    const auto execution = result.value("execution", json::object());
    const auto steps = execution.value("results", json::array());
    const bool verified = result.value("success", false) && !result.value("preview_only", true) &&
        result.value("game_writes", false) == changed && request.at("request_id") == result.value("request_id", "") &&
        execution.value("success", false) && steps.is_array() && steps.size() == actions.size() &&
        std::equal(steps.begin(), steps.end(), actions.begin(), [](const json& step, const json& action) {
            return step.at("action_id") == action.at("id") && step.at("success") == true && step.at("verified") == true;
        }) && (!changed || (result.value("transition_readback", json::object()).value("success", false) &&
            result.value("persistence", json::object()).value("status", "") == "native_guarded_request_returned"));
    run["status"] = verified ? "verified" : "failed";
    run["result"] = result;
    run["gameplay_postconditions_verified"] = verified;
}

json recover_daily_moves(const json& journal, const json& snapshot) {
    return recover_daily_claim(journal, snapshot, [](const json& current, const json& actions) {
        std::map<std::string, std::string> destinations;
        for (const auto& action : actions) {
            if (action.at("kind") != "MoveCat") return false;
            destinations.insert_or_assign(action.at("subject_id").get<std::string>(),
                action.at("target_room").get<std::string>());
        }
        const auto& cats = current.at("cats");
        return std::all_of(destinations.begin(), destinations.end(), [&](const auto& destination) {
            return std::any_of(cats.begin(), cats.end(), [&](const json& cat) {
                return cat.at("id") == destination.first && cat.at("stray") == false && cat.at("alive") == true &&
                    cat.at("room_id") == destination.second;
            });
        });
    });
}

json open_daily_stock(const std::string& save_id,const std::string& executable_sha256,DailyStockAction action,const json& stored) {
    return open_daily_journal(save_id,executable_sha256,stock_label(action),stored);
}
bool daily_stock_ready(const json& journal, const json& snapshot) {
    if (!daily_run_is_current(journal, snapshot)) return false;
    const auto& run = journal.at("runs").back();
    return (run.at("status") == "verified" || run.at("status") == "recovered") &&
        stock_postconditions(snapshot, run.at("request").at("actions"), false);
}

json recover_daily_stock(const json& journal, const json& snapshot) {
    return recover_daily_claim(journal, snapshot, [](const json& current, const json& actions) {
        return stock_postconditions(current, actions, true);
    });
}
json prepare_daily_stock(const DailyPlanConfig& config,const json& journal,const json& snapshot,DailyStockAction action) {
    const auto limit=action==DailyStockAction::dispose?config.max_daily_disposals:config.max_daily_adoptions;
    if (!limit || !may_claim(snapshot,journal)) return nullptr;
    const auto tracking=snapshot.value("runtime_task_tracking",json::object());
    if (tracking.value("in_scope",false) && !tracking.value("ready",false)) return nullptr;
    const auto house=house_from_json(snapshot);
    auto settings=planner_settings(snapshot,config.planner);
    json request={{"schema_version",1},{"request_id",std::string(stock_label(action))+"-"+std::to_string(house.day)},
        {"execute",true},{"save_id",house.save_id},{"day",house.day},{"session_id",snapshot.at("source").at("session_id")},
        {"state_version",snapshot.at("state_version")}};
    if (action==DailyStockAction::dispose) {
        // Legacy automatic claims never convey consent.
        request["actions"]=json::array();
    } else {
        request["actions"]=select_stray_adoptions(snapshot,house,config.policy,settings,adoption_limit(snapshot,config));
    }
    return {{"day",house.day},{"status","claimed"},{"disk_readback_verified",false},{"request",std::move(request)}};
}
void finish_daily_stock(json& run,const json& result,const json& final_snapshot) {
    const auto& request=run.at("request");
    const auto& actions=request.at("actions");
    const bool changed=!actions.empty();
    const auto steps=result.value("results",json::array());
    bool verified=result.value("success",false) && !result.value("preview_only",true) &&
        result.value("game_writes",false)==changed && request.at("request_id")==result.value("request_id","") &&
        steps.is_array() && steps.size()==actions.size() &&
        (!changed || result.value("persistence",json::object()).value("status","")=="native_guarded_request_returned") &&
        !final_snapshot.is_null() && final_snapshot.at("complete")==true && final_snapshot.at("house_scene_ready")==true &&
        final_snapshot.at("save_id")==request.at("save_id") && final_snapshot.at("day")==request.at("day") &&
        final_snapshot.at("source").at("session_id")==request.at("session_id") &&
        stock_postconditions(final_snapshot, actions, true);
    if (verified) verified=std::equal(steps.begin(),steps.end(),actions.begin(),[](const json& step,const json& action) {
        return step.at("action") == action && step.at("success") == true &&
            (action.at("kind") != "DiscardLiveCat" || step.at("verified") == true);
    });
    run["status"]=verified?"verified":"failed";
    run["result"]=result;
    run["gameplay_postconditions_verified"]=verified;
}
}
