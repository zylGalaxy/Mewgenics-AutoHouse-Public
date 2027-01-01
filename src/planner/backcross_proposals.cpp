#include "autohouse/lookahead.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/beta_target.h"
#include "autohouse/breeding.h"
#include "autohouse/donor_targets.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <tuple>

namespace autohouse {
using nlohmann::json;
json propose_beta_backcrosses(const json& snapshot,const Policy& policy,const json& report,
    unsigned generations,unsigned maximum_routes,const json* joint_comparison) {
    const auto beta_sha=beta_executable_sha256(snapshot.at("game_build_id").get_ref<const std::string&>());
    if(beta_sha.empty()||generations<2||generations>3||maximum_routes<1||maximum_routes>16||policy.profiles.size()>64||
        snapshot.at("complete")!=true||snapshot.at("snapshot_kind")!="live_house"||
        snapshot.at("source").at("executable_sha256").get_ref<const std::string&>()!=beta_sha||
        snapshot.at("native_breeding_inputs").at("complete")!=true||report.at("status")!="offline_feasible")
        throw std::runtime_error("Route proposals require bounded, complete beta inputs and feasible room candidates");
    const auto house=house_from_json(snapshot);
    if(report.at("save_id")!=house.save_id||report.at("day")!=house.day||report.at("state_version")!=house.version||
        report.at("game_build_id")!=house.game_build_id||report.at("executable_sha256")!=house.executable_sha256)
        throw std::runtime_error("Route proposals need room candidates from this snapshot");
    if(!house.native_pedigree_verified||house.cats.size()>512)throw std::runtime_error("Route proposals need verified native kinship");
    Kinship native(house.pedigree,true);
    const auto assets=analyze_assets(house,policy);
    using Event=std::tuple<std::string,std::string,std::string>;
    std::map<Event,double> retained;
    std::map<std::string,std::set<Event>> supported;
    if(joint_comparison) {
        const auto& mc=*joint_comparison;
        if(mc.at("model")!="beta_joint_scenario_v1"||mc.at("save_id")!=snapshot.at("save_id")||
            mc.at("day")!=snapshot.at("day")||mc.at("executable_sha256")!=snapshot.at("source").at("executable_sha256")||
            mc.at("source_state_version")!=snapshot.value("state_version",json(nullptr))||
            mc.at("source_session_id")!=snapshot.at("source").value("session_id",json(nullptr)))
            throw std::runtime_error("Route proposal retention evidence belongs to a different snapshot");
        for(const auto& [name,layout]:mc.at("layouts").items())for(const auto& event:layout.at("retained_parent_events")) {
            auto a=event.at("parent_a").get<std::string>(),b=event.at("parent_b").get<std::string>();
            if(b<a)std::swap(a,b);
            const Event key{a,b,event.at("room_id").get<std::string>()};
            const double mean=event.at("retained_offspring").at("mean").get<double>();
            if(!std::isfinite(mean)||mean<0.)throw std::runtime_error("Invalid retained-event proposal evidence");
            retained[key]=std::max(retained[key],mean);
            if(mean>0.)supported[name].insert(key);
        }
    }
    std::set<std::string> managed;
    for(const auto& room:report.at("room_scenarios"))
        if(room.at("role")!="manual")managed.insert(room.at("id").get<std::string>());
    std::map<std::string,const Cat*> residents;
    for(const auto& c:house.cats)if(available_donor(c)&&c.fertility&&*c.fertility>0.&&c.sex_code&&*c.sex_code<=2)
        if(managed.contains(c.room_id))residents.emplace(c.id,&c);
    std::map<std::string,const json*> rooms;
    for(const auto& r:snapshot.at("rooms"))rooms.emplace(r.at("id"),&r);
    std::map<std::string,unsigned> breeding_rooms;
    for(const auto& r:report.at("room_scenarios"))
        if(r.at("breeding")==true&&r.at("role")!="manual"&&r.at("pair_capacity")>0)
            breeding_rooms.emplace(r.at("id"),r.at("pair_capacity").get<unsigned>());
    const auto kinship=[&](const std::string& a,const std::string& b) {
        const auto k=native.between(a,b);
        if(!k||!std::isfinite(*k)||*k<0.||*k>1.)throw std::runtime_error("Route proposal has unknown native kinship");
        return *k;
    };
    const auto coverage=[](const Cat& c,const Profile& p) {
        double total=0.;unsigned components=0;
        for(unsigned s=0;s<10;++s)if(!p.allowed[s].empty()) {
            ++components;for(const auto& [id,mass]:c.parts[s])if(p.allowed[s].contains(id))total+=mass;
        }
        // A donor of one required skill can start a branch without being a graduate.
        for(const auto& id:p.skills){++components;total+=c.skills.contains(id);}
        for(const auto& id:p.passives){++components;total+=c.passives.contains(id);}
        return components?total/components:0.;
    };
    struct Candidate {std::string a,b,room;double coi,coverage,retained;};
    struct Layout {std::string name;unsigned moves;std::set<Event> pairs;};
    std::vector<Layout> layouts;
    std::vector<std::vector<Candidate>> starts(policy.profiles.size());
    std::vector<std::map<std::string,double>> qualities(policy.profiles.size());
    for(unsigned p=0;p<policy.profiles.size();++p)for(const auto& [id,c]:residents)qualities[p][id]=coverage(*c,policy.profiles[p]);
    for(const auto* name:{"original","greedy","annealed","capacity_repair"}) {
        if(!report.contains(name)||report.at(name).is_null()||report.at(name).at("feasible")!=true||
            report.at(name).at("action_preview").at("sequence_feasible")!=true)continue;
        layouts.push_back({name,report.at(name).at("moves").get<unsigned>(),{}});
        std::map<std::string,std::string> assignment;
        for(const auto& row:report.at(name).at("assignment"))assignment.emplace(row.at("cat_id"),row.at("room_id"));
        for(auto a=residents.begin();a!=residents.end();++a)for(auto b=std::next(a);b!=residents.end();++b) {
            const auto ar=assignment.contains(a->first)?assignment.at(a->first):a->second->room_id;
            const auto br=assignment.contains(b->first)?assignment.at(b->first):b->second->room_id;
            if(ar!=br||!breeding_rooms.contains(ar)||!rooms.contains(ar)||beta_room_blocks_births(*rooms.at(ar))||
                !breeding_pair_in_policy(*a->second,*b->second,policy,assets)||
                beta_room_birth_pair(*a->second,*b->second,rooms.at(ar)->at("native_birth_rules").at("allow_gay_kittens").get<bool>())!=true)continue;
            const double coi=kinship(a->first,b->first);
            const auto observed=retained.find({a->first,b->first,ar});
            const double retained_mean=observed==retained.end()?0.:observed->second;
            if(joint_comparison&&!supported[name].contains({a->first,b->first,ar}))continue;
            layouts.back().pairs.emplace(a->first,b->first,ar);
            for(unsigned p=0;p<policy.profiles.size();++p) {
                const double quality=qualities[p].at(a->first)+qualities[p].at(b->first);
                if(quality<=0.)continue;
                auto& choices=starts[p];
                if(std::any_of(choices.begin(),choices.end(),[&](const Candidate& c){return c.a==a->first&&c.b==b->first&&c.room==ar;}))continue;
                choices.push_back({a->first,b->first,ar,coi,quality,retained_mean});
                std::sort(choices.begin(),choices.end(),[](const Candidate& x,const Candidate& y){
                    if(x.coi!=y.coi)return x.coi<y.coi;
                    if(x.coverage!=y.coverage)return x.coverage>y.coverage;
                    return std::tie(x.a,x.b,x.room)<std::tie(y.a,y.b,y.room);
                });
                // Retain one low-COI option and one alternative with the
                // strongest observed retained target-coverage proxy.
                if(choices.size()>2) {
                    const auto low=choices.front();
                    const auto high=std::max_element(std::next(choices.begin()),choices.end(),[](const Candidate& x,const Candidate& y){
                        if(x.retained*x.coverage!=y.retained*y.coverage)return x.retained*x.coverage<y.retained*y.coverage;
                        if(x.coi!=y.coi)return x.coi>y.coi;
                        return std::tie(x.a,x.b,x.room)>std::tie(y.a,y.b,y.room);
                    });
                    choices={low,*high};
                }
            }
        }
    }
    // Preserve the original alternatives. Add a disjoint start for a competing
    // Profile when possible, preferring a layout that needs fewer moves.
    std::stable_sort(layouts.begin(),layouts.end(),[](const Layout& a,const Layout& b){return a.moves<b.moves;});
    if(starts.size()>1)for(const auto& layout:layouts) {
        std::set<std::string> used;
        auto remaining=breeding_rooms;
        std::vector<unsigned> order;
        for(unsigned p=0;p<starts.size();++p)if(!starts[p].empty())order.push_back(p);
        std::stable_sort(order.begin(),order.end(),[&](unsigned a,unsigned b){return starts[a].size()<starts[b].size();});
        for(const auto p:order) {
            auto& choices=starts[p];
            const auto available=[&](const Candidate& c){
                return !used.contains(c.a)&&!used.contains(c.b)&&remaining.at(c.room)&&layout.pairs.contains({c.a,c.b,c.room});
            };
            auto choice=std::find_if(choices.begin(),choices.end(),available);
            if(choice==choices.end()&&choices.size()<3) {
                std::optional<Candidate> best;
                for(const auto& key:layout.pairs) {
                    const auto& [a,b,room]=key;
                    if(used.contains(a)||used.contains(b)||!remaining.at(room))continue;
                    const double quality=qualities[p].at(a)+qualities[p].at(b);
                    if(quality<=0.)continue;
                    const double coi=kinship(a,b);
                    if(!best||quality>best->coverage||(quality==best->coverage&&coi<best->coi))
                        best=Candidate{a,b,room,coi,quality,joint_comparison?retained.at(key):0.};
                }
                if(best){choices.push_back(*best);choice=std::prev(choices.end());}
            }
            if(choice==choices.end())continue;
            used.insert(choice->a);used.insert(choice->b);--remaining.at(choice->room);
        }
    }
    json routes=json::array();unsigned candidate_profiles=0;
    std::vector<Candidate> initial;
    json gaps=json::object();
    for(const auto& choices:starts)candidate_profiles+=!choices.empty();
    for(unsigned option=0;option<3&&routes.size()<maximum_routes;++option)for(unsigned p=0;p<starts.size()&&routes.size()<maximum_routes;++p) {
        if(starts[p].size()<=option)continue;
        const auto& first=starts[p][option];
        std::map<std::string,double> future_kinship;
        for(const auto& [id,c]:residents)future_kinship[id]=.5*(kinship(first.a,id)+kinship(first.b,id));
        double projected_coverage=.5*first.coverage;
        std::vector<const Cat*> donors{residents.at(first.a),residents.at(first.b)};
        json steps=json::array({{{"room_id",first.room}}});
        for(unsigned generation=1;generation<generations;++generation) {
            std::string mate;double best=-1.,best_coi=2.;
            auto fewest=missing_donor_targets(policy.profiles[p],donors).size();
            for(const auto& [id,c]:residents) {
                if(policy.simplify_breeding_types && c->breeding_type!=BreedingType::ordinary &&
                   !protected_special_breeder(*c,assets))continue;
                const double coi=future_kinship.at(id);
                const double known=1.-(coi>=.05?std::clamp(2.*coi,0.,1.):0.);
                const double value=.5*(projected_coverage+qualities[p].at(id))*known;
                donors.push_back(c);
                const auto missing=missing_donor_targets(policy.profiles[p],donors).size();
                donors.pop_back();
                if(missing<fewest||(missing==fewest&&(value>best+1e-12||
                   (std::abs(value-best)<=1e-12&&(coi<best_coi||(coi==best_coi&&id<mate)))))) {
                    mate=id;best=value;best_coi=coi;fewest=missing;
                }
            }
            if(mate.empty())break;
            donors.push_back(residents.at(mate));
            steps.push_back({{"room_id",first.room},{"partner_id",mate},{"intermediate_source","unknown"}});
            for(auto& [id,k]:future_kinship)k=.5*(k+kinship(mate,id));
            projected_coverage=best*(1.-.2/11.);
        }
        if(steps.size()!=generations)continue;
        initial.push_back(first);
        routes.push_back({{"id","proposed:"+policy.profiles[p].id+":"+std::to_string(option)},
            {"profile_id",policy.profiles[p].id},{"parent_a",first.a},{"parent_b",first.b},{"steps",steps}});
        const auto missing=missing_donor_targets(policy.profiles[p],donors);
        if(!missing.empty())gaps[routes.back().at("id").get<std::string>()]=missing;
    }
    // Enumerate only the displayed routes (at most 16). Future generations
    // need real descendants. Shared future mates are a cost, not a hard veto.
    std::vector<unsigned> best;
    std::string layout_name;
    unsigned best_moves=0,best_shared=0;
    double best_quality=0.,best_coi=0.;
    for(const auto& layout:layouts) {
        std::vector<unsigned> chosen;
        std::set<std::string> profiles,parents;
        std::map<std::pair<unsigned,std::string>,unsigned> partners;
        auto remaining=breeding_rooms;
        const auto visit=[&](auto&& self,unsigned begin,unsigned shared,double quality,double coi)->void {
            if(!chosen.empty()&&std::tuple(chosen.size(),-int(shared),-int(layout.moves),quality,-coi)>
                std::tuple(best.size(),-int(best_shared),-int(best_moves),best_quality,-best_coi)) {
                best=chosen;layout_name=layout.name;best_shared=shared;best_moves=layout.moves;
                best_quality=quality;best_coi=coi;
            }
            for(unsigned i=begin;i<initial.size();++i) {
                const auto& c=initial[i];
                const auto& route=routes.at(i);
                const auto profile=route.at("profile_id").get<std::string>();
                if(gaps.contains(route.at("id").get<std::string>())||
                    profiles.contains(profile)||parents.contains(c.a)||parents.contains(c.b)||!remaining.at(c.room)
                    ||!layout.pairs.contains({c.a,c.b,c.room}))continue;
                profiles.insert(profile);parents.insert(c.a);parents.insert(c.b);--remaining.at(c.room);
                chosen.push_back(i);
                unsigned extra=0;
                for(unsigned g=1;g<generations;++g)
                    extra+=partners[{g,route.at("steps").at(g).at("partner_id").get<std::string>()}]++>0;
                self(self,i+1,shared+extra,quality+c.coverage,coi+c.coi);
                for(unsigned g=1;g<generations;++g)
                    --partners.at({g,route.at("steps").at(g).at("partner_id").get<std::string>()});
                chosen.pop_back();
                profiles.erase(profile);parents.erase(c.a);parents.erase(c.b);++remaining.at(c.room);
            }
        };
        visit(visit,0,0,0.,0.);
    }
    json ids=json::array(),deferred=json::array(),shared=json::array();
    std::set<std::string> selected;
    std::map<std::pair<unsigned,std::string>,unsigned> uses;
    for(const auto i:best) {
        const auto& route=routes.at(i);
        ids.push_back(route.at("id"));selected.insert(route.at("profile_id").get<std::string>());
        for(unsigned g=1;g<generations;++g)++uses[{g+1,route.at("steps").at(g).at("partner_id").get<std::string>()}];
    }
    for(const auto& [key,n]:uses)if(n>1)
        shared.push_back({{"generation",key.first},{"partner_id",key.second},{"routes",n}});
    for(const auto& p:policy.profiles)if(!selected.contains(p.id))deferred.push_back(p.id);
    json joint={{"layout",layout_name},{"moves",best_moves},{"route_ids",ids},{"deferred_profiles",deferred},
        {"shared_future_partners",shared},{"donor_gaps",gaps},{"execution_eligible",false}};
    return {{"input",{{"schema_version",1},{"routes",routes}}},{"candidate_profiles",candidate_profiles},{"joint_start",joint},
        {"maximum_routes",maximum_routes},{"generation_count",generations},
        {"proposal_method","Low-COI start, coverage alternative and optional disjoint start per Profile. Joint selection maximizes distinct Profiles within displayed routes on one feasible layout, then minimizes shared future mates and moves before coverage and COI."},
        {"uses_joint_retention_evidence",joint_comparison!=nullptr},
        {"future_source_roles","unknown, evaluated by both-source envelopes"},{"advances_tasks",false},{"execution_eligible",false}};
}
}
