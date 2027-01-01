#include "autohouse/donor_targets.h"
#include "autohouse/scheduler.h"
#include "autohouse/genetics.h"
#include <algorithm>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
namespace {
bool valuable(const Cat& c,const Profile& p) {
    for(unsigned slot=0;slot<10;++slot)for(const auto& [id,mass]:c.parts[slot])
        if(mass>0.&&p.allowed[slot].contains(id))return true;
    for(const auto& id:p.skills)if(c.skills.contains(id))return true;
    for(const auto& id:p.passives)if(c.passives.contains(id))return true;
    return false;
}
bool same_parents(const Ancestor& a,const std::string& x,const std::string& y) {
    return a.parent_a&&a.parent_b&&((*a.parent_a==x&&*a.parent_b==y)||(*a.parent_a==y&&*a.parent_b==x));
}
}
json start_backcross_task(const House& house,const Policy& policy,const json& input,const json& route,const std::string& task_id) {
    if(input.at("schema_version")!=1||input.at("save_id")!=house.save_id||house.save_id.empty()||
        house.source_kind!="live_house"||house.game_build_id.empty()||house.executable_sha256.empty()||
        task_id.empty()||!input.at("tasks").is_array()||input.at("tasks").size()>=64)
        throw std::runtime_error("Backcross tasks require an actual resident snapshot, matching ledger and bounded task ID");
    if(std::any_of(input.at("tasks").begin(),input.at("tasks").end(),[&](const json& t){return t.at("id")==task_id;}))
        throw std::runtime_error("Task ID already exists");
    const auto profile_id=route.at("profile_id").get<std::string>();
    const auto profile=std::find_if(policy.profiles.begin(),policy.profiles.end(),[&](const Profile& p){return p.id==profile_id;});
    if(profile==policy.profiles.end())throw std::runtime_error("Backcross task target is absent");
    bool target=!profile->skills.empty()||!profile->passives.empty();
    for(const auto& slot:profile->allowed)target=target||!slot.empty();
    if(!target)throw std::runtime_error("Backcross task needs a concrete target");
    const auto a=route.at("parent_a").get<std::string>(),b=route.at("parent_b").get<std::string>();
    const auto& steps=route.at("steps");
    if(a==b||!steps.is_array()||steps.size()<2||steps.size()>3)throw std::runtime_error("Backcross task needs distinct parents and 2..3 generations");
    std::set<std::string> participants{a,b},baseline;
    json partners=json::array();
    for(unsigned g=1;g<steps.size();++g){const auto id=steps[g].at("partner_id").get<std::string>();participants.insert(id);partners.push_back(id);}
    for(const auto& c:house.cats)baseline.insert(c.id);
    json identities=json::object();
    for(const auto& id:participants) {
        const auto c=std::find_if(house.cats.begin(),house.cats.end(),[&](const Cat& c){return c.id==id;});
        if(c==house.cats.end()||!available_donor(*c))
            throw std::runtime_error("Backcross task participant must be an actual eligible living resident");
        if(!c->native_id64.empty())identities[id]=c->native_id64;
    }
    auto result=input;
    result["tasks"].push_back({{"id",task_id},{"profile_id",profile_id},{"stage","donor_cross"},{"participants",participants},
        {"protected_participant_ids",participants},{"intermediate_ids",json::array()},{"accepted_observation_ids",json::array()},
        {"last_observed_day",house.day},{"route_id",route.at("id")},
        {"tracking",{{"kind","native_retained_descendants_v1"},{"started_day",house.day},{"baseline_resident_ids",baseline},
            {"game_build_id",house.game_build_id},{"executable_sha256",house.executable_sha256},
            {"profile_definition",profile_to_json(*profile)},{"initial_parents",{a,b}},{"future_partner_ids",partners},
            {"observed_generations",json::object()},{"initial_native_ids",identities}}}});
    return result;
}

void validate_backcross_task(const House& house,const Profile& profile,const json& task) {
    const auto& tracking=task.at("tracking");
    if(tracking.at("kind")!="native_retained_descendants_v1"||tracking.at("game_build_id")!=house.game_build_id||
        tracking.at("executable_sha256")!=house.executable_sha256||tracking.at("profile_definition")!=profile_to_json(profile)||
        house.source_kind!="live_house"||tracking.at("started_day").get<long long>()>house.day)
        throw std::runtime_error("Backcross task source or target changed; replan the task explicitly");
}
// Internal scheduler entry point; this mutates only the caller's JSON copy.
void observe_backcross_task(const House& house,const Profile& profile,json& task) {
    validate_backcross_task(house,profile,task);
    auto& tracking=task.at("tracking");
    const auto baseline=tracking.at("baseline_resident_ids").get<std::set<std::string>>();
    const auto initial=tracking.at("initial_parents").get<std::vector<std::string>>();
    const auto partners=tracking.at("future_partner_ids").get<std::vector<std::string>>();
    if(initial.size()!=2||initial[0]==initial[1]||partners.empty()||partners.size()>2)
        throw std::runtime_error("Invalid tracked backcross route");
    auto generations=tracking.at("observed_generations").get<std::map<std::string,unsigned>>();
    unsigned maximum=0;
    for(const auto& [id,g]:generations) {
        if(!g||g>partners.size()+1||baseline.contains(id))throw std::runtime_error("Invalid observed backcross generation");
        maximum=std::max(maximum,g);
    }
    std::map<std::string,const Cat*> residents;
    std::map<std::string,const Ancestor*> pedigree;
    for(const auto& c:house.cats)residents.emplace(c.id,&c);
    const auto participants=task.at("participants").get<std::set<std::string>>();
    auto identities=task.value("observed_native_ids",json::object());
    if(tracking.contains("initial_native_ids"))
        for(const auto& [key,id]:tracking.at("initial_native_ids").items())identities[key]=id;
    json unavailable=json::array();
    auto dead=task.value("confirmed_dead_ids",std::set<std::string>{});
    bool conflict=false;
    const auto record=[&](const std::string& id) {
        std::string reason;
        if(!residents.contains(id)){
            if(dead.contains(id))return;
            reason="not_observed";
        }
        else {
            const auto& c=*residents.at(id);
            if(identities.contains(id)&&identities.at(id)!=c.native_id64){
                reason="identity_mismatch";conflict=true;
            }else{
                if(!c.native_id64.empty())identities[id]=c.native_id64;
                if(c.alive==false){dead.insert(id);return;}
                dead.erase(id);
                if(c.alive!=true||c.stray)reason="unconfirmed";
                else if(c.in_adventure_box||c.room_id=="AdventureBox")reason="boxed";
                else if(c.room_id=="HousePipe")reason="pending_delivery";
                else if(!c.housed())reason="outside";
                else if(!c.breeding_eligible.has_value())reason="breeding_unknown";
                else if(!*c.breeding_eligible)reason="breeding_ineligible";
            }
        }
        if(!reason.empty())unavailable.push_back({{"id",id},{"reason",reason}});
    };
    for(const auto& id:participants)record(id);
    for(const auto& [id,g]:generations)record(id);
    task["confirmed_dead_ids"]=dead;
    for(const auto& a:house.pedigree)pedigree.emplace(a.id,&a);
    bool pedigree_pending=false;
    for(const auto& [id,g]:generations)if(!pedigree.contains(id)) {
        if(!task.contains("observed_native_ids")||!task.at("observed_native_ids").contains(id))
            throw std::runtime_error("Recorded task intermediate is absent from actual pedigree");
        if(!dead.contains(id))pedigree_pending=true;
    }
    if(conflict||pedigree_pending) {
        // Keep the last confirmed lineage, but never attribute new descendants
        // or release protection on the strength of a reused short ID.
        task["unavailable"]=unavailable;
        task["observed_native_ids"]=identities;
        std::set<std::string> protected_ids=participants;
        for(const auto& [id,g]:generations)protected_ids.insert(id);
        for(const auto& id:dead)protected_ids.erase(id);
        task["protected_participant_ids"]=protected_ids;
        task["intermediate_ids"]=json::array();
        for(const auto& [id,g]:generations)if(residents.contains(id)&&residents.at(id)->housed()&&
            residents.at(id)->alive==true&&!residents.at(id)->stray&&
            (!identities.contains(id)||identities.at(id)==residents.at(id)->native_id64))
            task["intermediate_ids"].push_back(id);
        task["next_pairs"]=json::array();task["donor_gaps"]=json::array();
        task["route_status"]=conflict?"identity_mismatch":"waiting_for_pedigree";
        if(task.at("stage")=="complete")task["stage"]="expansion";
        task["historical_generation"]=maximum;task["last_observed_day"]=house.day;
        return;
    }
    for(const auto& [id,g]:generations) {
        if(!pedigree.contains(id)&&dead.contains(id))continue;
        const auto& a=*pedigree.at(id);bool supported=g==1&&same_parents(a,initial[0],initial[1]);
        for(const auto& [parent,pg]:generations)if(pg+1==g&&pg<=partners.size()&&same_parents(a,parent,partners[pg-1]))supported=true;
        if(!supported)throw std::runtime_error("Recorded task generation differs from actual two-parent pedigree");
    }
    json accepted=json::array(),rejected=json::array();
    const auto elapsed=house.day-tracking.at("started_day").get<long long>();
    // Up to three passes also recover real generations when days were skipped.
    // Each pass reads the prior frontier, so sibling births cannot advance it.
    for(unsigned pass=0;elapsed>0&&pass<partners.size()+1;++pass) {
        const auto frontier=generations;bool changed=false;
        for(const auto& [id,c]:residents) {
            if(baseline.contains(id)||generations.contains(id)||c->alive!=true||c->stray||!c->age||*c->age<0||*c->age>elapsed||!pedigree.contains(id))continue;
            const auto& ancestry=*pedigree.at(id);unsigned generation=same_parents(ancestry,initial[0],initial[1])?1:0;
            for(const auto& [parent,g]:frontier)if(g<=partners.size()&&same_parents(ancestry,parent,partners[g-1]))
                generation=std::max(generation,g+1);
            if(!generation)continue;
            if(!valuable(*c,profile)) {if(pass==0)rejected.push_back(id);continue;}
            generations[id]=generation;maximum=std::max(maximum,generation);accepted.push_back(id);changed=true;
            record(id);
        }
        if(!changed)break;
    }
    std::set<std::string> live_intermediates,observed,protected_participants;
    bool graduate=false;
    for(const auto& [id,g]:generations) {
        observed.insert(id);
        if(!residents.contains(id)||residents.at(id)->alive!=true||residents.at(id)->stray||!residents.at(id)->housed())continue;
        live_intermediates.insert(id);
        const auto& c=*residents.at(id);const auto match=match_profile(c,profile);
        graduate=graduate||(match.stable_combination&&match.skills_match&&
            (profile.skills.empty()||c.skills_known)&&(profile.passives.empty()||c.passives_known));
    }
    for(const auto& id:participants)
        if(residents.contains(id)&&residents.at(id)->alive==true&&!residents.at(id)->stray)protected_participants.insert(id);
    // Retain the historical pedigree even when its most advanced branch dies.
    // Only a living, useful descendant can support today's next step.
    unsigned current=0;
    json candidates=json::array();
    json gaps=json::array();
    const auto available=[&](const std::string& id) {
        if(!residents.contains(id))return false;
        const auto& c=*residents.at(id);
        return available_donor(c);
    };
    const auto consider=[&](const std::string& a,const std::string& b,unsigned g) {
        if(!available(a)||!available(b))return;
        // Only the current pair and the *remaining* route can supply a
        // missing trait. A past founder no longer in the route cannot.
        std::vector<const Cat*> donors{residents.at(a),residents.at(b)};
        for(size_t i=g;i<partners.size();++i)
            if(available(partners[i]))donors.push_back(residents.at(partners[i]));
        auto missing=missing_donor_targets(profile,donors);
        if(!valuable(*donors[0],profile)&&!valuable(*donors[1],profile))
            missing.insert(missing.begin(),"immediate_target_carrier");
        if(!missing.empty())gaps.push_back({{"a",a},{"b",b},{"missing",missing}});
        else candidates.push_back({{"a",a},{"b",b},{"generation",g}});
    };
    if(!graduate) {
        for(const auto& id:live_intermediates) {
            if(!valuable(*residents.at(id),profile))continue;
            const auto g=generations.at(id);
            current=std::max(current,g);
            if(g<=partners.size())consider(id,partners[g-1],g);
        }
        // Retry the founding cross only when no useful branch remains.
        const bool pending=std::any_of(unavailable.begin(),unavailable.end(),[&](const json& row){
            const auto id=row.at("id").get<std::string>();
            return generations.contains(id)&&!live_intermediates.contains(id);
        });
        if(!current&&!pending)consider(initial[0],initial[1],0);
    }
    task["stage"]=graduate?"expansion":current>=2?"backcross":current?"intermediate":"donor_cross";
    task["historical_generation"]=maximum;
    task["next_pairs"]=candidates;
    task["donor_gaps"]=gaps;
    task["route_status"]=graduate?"expanding":!candidates.empty()?"awaiting_compatibility":
        !gaps.empty()?"missing_donor":current>partners.size()?"route_exhausted":"waiting_for_participants";
    tracking["observed_generations"]=generations;
    // Newly identified siblings may be discovered in different passes.
    // Keep the persisted rows stable on the next observation of the same day.
    std::sort(unavailable.begin(),unavailable.end(),[](const json& a,const json& b){
        return a.at("id")<b.at("id");
    });
    task["unavailable"]=unavailable;
    task["observed_native_ids"]=identities;
    task["intermediate_ids"]=live_intermediates;task["accepted_observation_ids"]=observed;
    task["protected_participant_ids"]=protected_participants;task["last_observed_day"]=house.day;
    if(elapsed>0&&(!accepted.empty()||!task.contains("last_accepted_ids")||task.value("receipt_day",-1ll)!=house.day)){
        task["last_accepted_ids"]=accepted;task["last_rejected_ids"]=rejected;
        task["receipt_day"]=house.day;
    }
}
}
