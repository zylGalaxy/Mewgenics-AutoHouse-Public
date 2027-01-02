#include "autohouse/planner.h"
#include "mutation_rooms.h"
#include "autohouse/all7_routes.h"
#include "autohouse/food.h"
#include "autohouse/husbandry.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/beta_target.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>
#include <random>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
namespace {
unsigned bounded(const json& j,const char* key,unsigned fallback,unsigned maximum=100000) {
    if(!j.contains(key)) return fallback;
    if(!j[key].is_number_integer()) throw std::runtime_error(std::string(key)+" must be an integer");
    const auto n=j[key].get<long long>();
    if(n<0||n>maximum) throw std::runtime_error(std::string(key)+" out of range");
    return static_cast<unsigned>(n);
}
using Layout=std::vector<int>;
using Score=std::array<double,4>;
bool better(const Score& a,const Score& b) {
    for(unsigned i=0;i<4;++i) if(std::abs(a[i]-b[i])>1e-9) return a[i]>b[i];
    return false;
}
struct Edge {
    int a,b,r; double utility,risk,all7; std::vector<double> profiles;
    std::vector<std::pair<unsigned,std::string>> tasks;
    double exposure=0.;
};
struct Evaluation {Score score{};json pairs=json::array();unsigned moves=0,unfilled=0;double opportunities=0.;};
class Search {
public:
    const House& house;const Policy& policy;const PlannerSettings& settings;
    std::vector<const Cat*> cats;
    std::vector<bool> pinned,protected_cat;
    std::vector<std::vector<int>> allowed;
    std::vector<unsigned> fixed_occupancy;
    Layout original;
    std::vector<Edge> edges;
    // Per-room directed choice weights. Nonproductive residents still compete.
    std::vector<std::vector<double>> choice;
    json assets;
    unsigned unknown_pairs=0;
    bool wash=false;
    bool dual=false,maintain=false;
    int pressure=0;
    // One roster per room. Recompute changed rooms in original cat order to
    // avoid floating-point drift when undoing a move or rejecting a proposal.
    struct RoomCompetition {
        std::vector<size_t> members, next;
        std::vector<double> totals;
        double comfort{};
    };
    std::vector<RoomCompetition> room_cache;

    Search(const House& h,const Policy& p,const RuleSet& rules,const PlannerSettings& s):house(h),policy(p),settings(s),assets(analyze_assets(h,p)) {
        fixed_occupancy.assign(s.rooms.size(),0);
        for(const auto& c:h.cats) if(!c.stray&&c.alive==false)
            for(unsigned r=0;r<s.rooms.size();++r) if(c.room_id==s.rooms[r].id) ++fixed_occupancy[r];
        for(const auto& c:h.cats) if(!c.stray&&c.alive!=false) cats.push_back(&c);
        std::map<std::string,int> index;
        for(int i=0;i<static_cast<int>(cats.size());++i) index[cats[i]->id]=i;
        for(const auto* c:cats) {
            int old=-1;
            for(int r=0;r<static_cast<int>(s.rooms.size());++r) if(c->room_id==s.rooms[r].id) old=r;
            original.push_back(old);
            const bool pin=c->locked||p.protected_ids.contains(c->id)||c->alive!=true||old<0||(old>=0&&s.rooms[old].role=="manual");
            pinned.push_back(pin);
            const bool care=c->needs_care()&&old>=0&&s.rooms[old].role!="manual";
            const bool protect=care||assets["protected_cats"].contains(c->id)||s.safe_ids.contains(c->id)||s.task_ids.contains(c->id);
            protected_cat.push_back(protect);
            std::vector<int> options;
            if(pin) options.push_back(old);
            else for(int r=0;r<static_cast<int>(s.rooms.size());++r)
                if(s.rooms[r].role!="manual"&&(!protect||s.rooms[r].safe)) options.push_back(r);
            // Prefer the observed location in feasibility repair.
            if(auto it=std::find(options.begin(),options.end(),old);it!=options.end()) std::rotate(options.begin(),it,it+1);
            allowed.push_back(std::move(options));
        }
        const auto scoring_policy=s.with_stock_protection(p);
        wash=p.outcross_all7&&p.plan_all7_routes&&has_seven_founder(h)&&!s.competition.empty();
        dual=wash&&p.dual_all7&&!rules.prefer_higher_stats;
        maintain=dual&&maintain_lines(p,h);
        if(dual)pressure=lineage_pressure(p.lineage_target,s.residents,s.stock,s.demand);
        const bool hold_risk=dual&&p.lineage_target>0&&s.discovery_holds.size()>=2;
        std::set<std::pair<std::string,std::string>> selected;
        const auto donors=dual?low_seven_ids(h):std::set<std::string>{};
        bool squad=false,refill=false;
        if(dual){
            std::vector<SevenSource> pool;
            int ready=0;
            for(size_t i=0;i<cats.size();++i){
                const auto& c=*cats[i];
                if(!c.managed||c.alive!=true||c.stray||c.locked||!c.age||!c.sex_code||*c.sex_code>=2||
                   c.breeding_eligible!=true||seven_mask(c)<0||original[i]<0||s.rooms[original[i]].role=="manual")continue;
                const bool fit=c.injured==false&&c.disorders_known&&c.disorders.empty();
                ready+=fit&&!c.retired&&seven_mask(c)==127;
                pool.push_back({c.id,seven_mask(c),int(*c.sex_code),*c.age,fit,!c.retired,donors.contains(c.id)});
            }
            squad=ready>=4;
            refill=p.squad_first&&h.squad_seen&&ready<2&&!pressure;
            auto kin=[&](const auto& a,const auto& b){return s.kinship.at(a).at(b);};
            for(auto line:seven_lines(pool,kin))
                selected.insert(std::minmax(pool[line.a].id,pool[line.b].id));
        }
        const bool rebuilding=wash&&std::count_if(cats.begin(),cats.end(),[](const auto* c){
            return c->managed&&c->alive==true&&!c->needs_care()&&c->breeding_eligible==true&&seven_mask(*c)==127;
        })<4;
        std::vector<int> masks;
        std::vector<size_t> future;
        if(p.plan_all7_routes){
            for(size_t i=0;i<cats.size();++i){
                const auto& c=*cats[i];masks.push_back(seven_mask(c));
                if(c.alive==true&&c.breeding_eligible==true&&c.age&&c.managed&&c.housed()&&masks.back()>0&&
                   !c.needs_care()&&!c.locked&&original[i]>=0&&s.rooms[original[i]].role!="manual")future.push_back(i);
            }
            std::stable_sort(future.begin(),future.end(),[&](auto i,auto j){
                return std::popcount(unsigned(masks[i]))>std::popcount(unsigned(masks[j]));
            });
            if(future.size()>24)future.resize(24);
        }
        std::map<std::pair<std::string,std::string>,std::vector<std::pair<unsigned,std::string>>> routes;
        for(const auto& task:s.task_frontiers) {
            const auto goal=std::find_if(p.profiles.begin(),p.profiles.end(),[&](const auto& profile){
                return task.at("profile_id")==profile.id&&task.at("target")==profile_to_json(profile);
            });
            // A different preview policy must still protect participants,
            // but cannot optimize a route against another target definition.
            if(goal==p.profiles.end())continue;
            for(const auto& pair:task.at("pairs")) {
                const auto a=pair.at("a").get<std::string>(),b=pair.at("b").get<std::string>();
                const auto g=pair.at("generation").get<unsigned>();
                if(a==b||g>2||!s.task_ids.contains(a)||!s.task_ids.contains(b))
                    throw std::runtime_error("Unprotected or invalid task pair");
                routes[std::minmax(a,b)].emplace_back(g,task.at("id").get<std::string>());
            }
        }
        choice.resize(s.rooms.size());
        room_cache.resize(choice.size());
        if(!s.competition.empty()) {
            const auto n=cats.size();
            if(n>512 || s.rooms.size()>64) throw std::runtime_error("Competition search exceeds room or resident limit");
            for(unsigned r=0;r<s.rooms.size();++r) {
                const auto& room=s.rooms[r];
                if(!room.breeding||!room.pair_capacity) continue;
                const auto& native=s.competition.at(room.id);
                auto& weights=choice[r];weights.resize(n*n);
                for(size_t i=0;i<n;++i) {
                    const auto& a=*cats[i];
                    if(a.alive!=true||!a.fertility||*a.fertility<0.)
                        throw std::runtime_error("Competition search needs known resident fertility and status");
                    for(size_t j=0;j<n;++j) if(i!=j) {
                        const auto& id=cats[j]->id;
                        const double kin=s.kinship.at(a.id).at(id),score=a.compatibility.at(id);
                        if(!(kin>=0.&&kin<=1.)||!std::isfinite(score)||score<0.)
                            throw std::runtime_error("Invalid competition kinship or compatibility");
                        const double close=std::clamp((kin-.03)*10.526315789473685,0.,1.);
                        weights[i*n+j]=score*std::clamp(1.-close*native.aversion,0.,1.);
                    }
                }
            }
        }
        std::map<std::pair<double,std::optional<bool>>,std::vector<BreedingCandidate>> cache;
        std::optional<Kinship> pedigree;
        if(s.competition.empty())pedigree.emplace(h.pedigree);
        std::map<std::pair<int,int>,double> risks;
        for(int r=0;r<static_cast<int>(s.rooms.size());++r) {
            const auto& room=s.rooms[r];if(!room.breeding||!room.pair_capacity) continue;
            const auto key=std::pair{room.stimulation,room.native_allow_same_sex};
            if(!cache.contains(key)) cache[key]=breeding_candidates(h,scoring_policy,rules,room.stimulation,room.native_allow_same_sex);
            const auto& analysis=cache.at(key);
            for(const auto& pair:analysis) {
                const auto& a=h.cats[pair.a].id;const auto& b=h.cats[pair.b].id;
                if(!index.contains(a)||!index.contains(b)) continue;
                if(pair.compatible!=true) {++unknown_pairs;continue;}
                if((cats[index.at(a)]->fertility&&*cats[index.at(a)]->fertility<=0.)||
                    (cats[index.at(b)]->fertility&&*cats[index.at(b)]->fertility<=0.)) continue;
                Edge e{index.at(a),index.at(b),r,0.,1.,0.,{},{}};
                if(room.safe&&room.role!="manual"&&!routes.empty()){
                    const auto it=routes.find(std::minmax(a,b));
                    if(it!=routes.end()) {
                        e.tasks=it->second;
                        std::sort(e.tasks.rbegin(),e.tasks.rend());
                    }
                }
                for(const auto& value:pair.complete) {
                    e.profiles.push_back(value.lower);e.utility+=value.lower;
                }
                for(const auto& [id,v]:pair.active)if(p.valuable_skills.contains(id))e.utility+=v;
                for(const auto& [id,v]:pair.passive)if(p.valuable_passives.contains(id))e.utility+=v;
                // Kinship and disorder risk are independent of room stimulation.
                auto [risk,fresh]=risks.try_emplace({e.a,e.b},0.);
                if(fresh){
                    const std::optional<double> kin=pedigree?pedigree->between(a,b):
                        std::optional<double>{s.kinship.at(a).at(b)};
                    const auto disorders=predict_disorders(*cats[e.a],*cats[e.b],kin,rules);
                    risk->second=kin.value_or(1.)+disorders.at("new_disorder_probability").at("upper").get<double>();
                }
                e.risk=risk->second;
                e.all7=pair.all7.value_or(0.);
                if(p.plan_all7_routes&&!rules.prefer_higher_stats&&room.safe&&room.role!="manual"){
                    std::vector<std::pair<int,double>> mates;
                    for(auto i:future)if(int(i)!=e.a&&int(i)!=e.b){
                        if(!s.kinship.contains(a)||!s.kinship.contains(b))continue;
                        const auto& id=cats[i]->id;
                        if(!s.kinship.at(a).contains(id)||!s.kinship.at(b).contains(id))continue;
                        const double k=.5*(s.kinship.at(a).at(id)+s.kinship.at(b).at(id));
                        mates.emplace_back(masks[i],.5*std::exp(-4.*k-.04*(*cats[i]->age)));
                    }
                    auto forecast=seven_forecast(masks[e.a],masks[e.b],room.stimulation,mates);
                    e.all7=forecast.direct;
                    if(dual){
                        const double k=s.kinship.at(a).at(b);
                        const double low=outcross_weight(k);
                        const bool line=selected.contains(std::minmax(a,b));
                        // Keep the direct route while accumulating a squad. Once
                        // stocked, favour unrelated crosses and their successors.
                        const double mass=forecast.direct+forecast.progress;
                        const int continuity=(masks[e.a]==127&&donors.contains(a))+
                                             (masks[e.b]==127&&donors.contains(b));
                        e.utility+=low*continuity*(.45+6.*mass);
                        if(squad){
                            e.all7*=.06+low*4.;
                            e.utility+=mass*(.06+5.*low)+low*.32+(line?.65:0.);
                            e.exposure=std::max(0.,k-.10)*1.2*(1.+forecast.direct);
                        }else{
                            e.all7*=1.+2.*low;
                            e.utility+=mass*(1./(1.+4.*e.risk)+3.*low)+(line?.12:0.)+.035*low;
                        }
                        if(maintain||pressure){
                            // Keep productive low-COI alternatives ahead of a repeated close cross.
                            const double safe=k<.125?1.:k<.25?.42:.02;
                            if(squad||pressure||(p.squad_first&&h.squad_seen&&!refill)){
                                e.all7*=safe;
                                e.utility+=mass*safe*(2.+continuity);
                                e.exposure+=std::max(0.,k-.125)*1.5*(1.+forecast.direct);
                            }
                            if(refill&&k>=.25)e.all7*=.35;
                            if(k<.125&&continuity)e.utility+=continuity*(.4+6.*mass);
                            if(p.squad_first&&k<.125)e.utility+=mass*(1.+continuity);
                            if(hold_risk&&(s.discovery_holds.contains(a)||s.discovery_holds.contains(b))){
                                e.exposure+=10.;
                                e.all7=0.;
                            }
                            if(pressure){
                                const double cost=pressure==2?12.:1.5;
                                e.exposure+=cost*(pressure==2?1.:1.-.9*safe);
                            }
                        }
                    }else if(wash){
                        const double k=s.kinship.at(a).at(b);
                        // While the adult stock is thin, keep productive routes
                        // viable. Once four adults exist, emphasize new blood.
                        const double floor=rebuilding?.55:.12;
                        const double w=floor+(1.-floor)*outcross_weight(k);
                        e.all7*=w;
                        e.utility+=w*(forecast.direct+forecast.progress+.12);
                        e.exposure=std::max(0.,k-.10)*(rebuilding?.15:.6)*(1.+forecast.direct);
                    }else e.utility+=(forecast.direct+forecast.progress)/(1.+4.*e.risk);
                }
                edges.push_back(std::move(e));
            }
        }
        std::stable_sort(edges.begin(),edges.end(),[](const Edge& a,const Edge& b){
            if(a.utility!=b.utility) return a.utility>b.utility;
            if(a.tasks.empty()!=b.tasks.empty())return !a.tasks.empty();
            if(!a.tasks.empty()&&a.tasks.front().first!=b.tasks.front().first)
                return a.tasks.front().first>b.tasks.front().first;
            if(a.risk!=b.risk) return a.risk<b.risk;
            return a.all7>b.all7;
        });
    }
    std::vector<std::string> violations(const Layout& x) const {
        std::vector<std::string> errors;auto count=fixed_occupancy;
        if(x.size()!=cats.size()) return {"assignment size mismatch"};
        for(unsigned i=0;i<x.size();++i) {
            const int r=x[i];
            if(std::find(allowed[i].begin(),allowed[i].end(),r)==allowed[i].end()) errors.push_back("locked/manual/unsafe destination: "+cats[i]->id);
            if(r>=0&&r<static_cast<int>(count.size())) {
                ++count[r];
                // A protected cat already in an unsafe manual room is reported, not silently grandfathered.
                if(protected_cat[i]&&!settings.rooms[r].safe) errors.push_back("protected cat lacks confirmed safe room: "+cats[i]->id);
            } else if(r!=-1||r!=original[i]) errors.push_back("invalid destination: "+cats[i]->id);
        }
        for(unsigned r=0;r<count.size();++r) if(count[r]>settings.rooms[r].capacity) errors.push_back("room capacity exceeded: "+settings.rooms[r].id);
        return errors;
    }
    json capacity_diagnostics() const {
        auto fixed=fixed_occupancy;
        json pinned_unsafe=json::array(), overfull=json::object();
        std::size_t needed=0, available=0;
        for (std::size_t i=0;i<cats.size();++i) {
            if (!pinned[i]) {
                if (protected_cat[i]) ++needed;
                continue;
            }
            const int r=original[i];
            if (r<0) continue; // Auxiliary positions do not occupy room capacity.
            ++fixed[r];
            if (protected_cat[i] && !settings.rooms[r].safe)
                pinned_unsafe.push_back({{"cat_id",cats[i]->id},{"room_id",settings.rooms[r].id}});
        }
        for (std::size_t r=0;r<fixed.size();++r) {
            const auto& room=settings.rooms[r];
            if (fixed[r]>room.capacity) overfull[room.id]=fixed[r]-room.capacity;
            else if (room.safe && room.role!="manual") available+=room.capacity-fixed[r];
        }
        return {{"protected_fixed_in_unsafe_rooms",pinned_unsafe},{"fixed_occupancy_overflow",overfull},
            {"movable_protected_count",needed},{"safe_slots_after_fixed_occupancy",available},
            {"safe_slot_shortfall",needed>available?needed-available:0}};
    }
    bool repair(Layout& x) const {
        x.assign(cats.size(),-2);std::vector<std::vector<int>> occupants(settings.rooms.size());
        for(unsigned i=0;i<cats.size();++i) if(pinned[i]) {
            x[i]=original[i];if(x[i]>=0) occupants[x[i]].push_back(i);
        }
        for(unsigned r=0;r<occupants.size();++r) if(occupants[r].size()+fixed_occupancy[r]>settings.rooms[r].capacity) return false;
        std::function<bool(int,std::set<int>&)> place=[&](int i,std::set<int>& seen) {
            for(const int r:allowed[i]) {
                if(r<0||!seen.insert(r).second) continue;
                if(occupants[r].size()+fixed_occupancy[r]<settings.rooms[r].capacity) {occupants[r].push_back(i);x[i]=r;return true;}
                // Copy: recursive relocation mutates occupant lists.
                const auto previous=occupants[r];
                for(int other:previous) if(!pinned[other]&&place(other,seen)) {
                    auto it=std::find(occupants[r].begin(),occupants[r].end(),other);*it=i;x[i]=r;return true;
                }
            }
            return false;
        };
        std::vector<int> order;for(int i=0;i<static_cast<int>(cats.size());++i) if(!pinned[i]) order.push_back(i);
        std::stable_sort(order.begin(),order.end(),[&](int a,int b){return allowed[a].size()<allowed[b].size();});
        for(int i:order) {std::set<int> seen;if(!place(i,seen)) return false;}
        return violations(x).empty();
    }
    Evaluation evaluate(const Layout& x,bool details=false) {
        Evaluation result;std::vector<bool> used(x.size());unsigned matched=0;std::vector<unsigned> count(settings.rooms.size()),profile_pairs(policy.profiles.size());
        std::vector<double> goal_mass;
        if(settings.adaptive_rooms)goal_mass.resize(policy.profiles.size()+1);
        const auto n=x.size();
        if(!settings.competition.empty()) {
            for(auto& cache:room_cache) cache.next.clear();
            for(size_t i=0;i<n;++i) if(x[i]>=0&&!choice[x[i]].empty())
                room_cache[x[i]].next.push_back(i);
            for(size_t r=0;r<choice.size();++r) {
                auto& cache=room_cache[r];
                if(cache.next==cache.members) continue;
                cache.members.swap(cache.next);
                if(cache.members.empty()) continue;
                const auto& room=settings.competition.at(settings.rooms[r].id);
                const auto penalty=[](size_t v){return std::max(0.,double(v)-4.);};
                const auto population=fixed_occupancy[r]+cache.members.size();
                cache.comfort=std::sqrt(std::max(0.,room.comfort+.1*(penalty(room.population)-penalty(population))));
                cache.totals.resize(n);
                for(auto i:cache.members) {
                    double total=0.;
                    for(auto j:cache.members) total+=choice[r][i*n+j];
                    cache.totals[i]=total;
                }
            }
        }
        for(unsigned i=0;i<x.size();++i) if(x[i]!=original[i]) ++result.moves;
        // The simulator may choose a different mate from the greedy matching.
        // Price every co-resident productive competitor, including close relatives.
        if(wash)for(const auto& e:edges)if(e.exposure>0&&x[e.a]==e.r&&x[e.b]==e.r){
            const auto& cache=room_cache[e.r];
            const auto& scores=choice[e.r];
            const double ab=scores[e.a*n+e.b],ba=scores[e.b*n+e.a];
            // During a projected squeeze also count viable contacts directly.
            // A crowded room must not look safe just because choice is diluted.
            if(pressure==2&&ab>0&&ba>0)result.score[1]-=4.;
            if(settings.discovery_holds.size()>=2&&policy.lineage_target>0&&dual&&
               (settings.discovery_holds.contains(cats[e.a]->id)||settings.discovery_holds.contains(cats[e.b]->id))
               &&ab>0&&ba>0)result.score[1]-=10.;
            if(ab>0&&ba>0)result.score[1]-=e.exposure*(ab/cache.totals[e.a]+ba/cache.totals[e.b])*
                std::min(1.,ab*cache.comfort)*std::min(1.,ba*cache.comfort);
        }
        std::set<std::string> served;
        for(const auto& e:edges) if(x[e.a]==e.r&&x[e.b]==e.r&&!used[e.a]&&!used[e.b]&&count[e.r]<settings.rooms[e.r].pair_capacity) {
            double weight=1.;
            if(!choice[e.r].empty()) {
                const double ab=choice[e.r][e.a*n+e.b],ba=choice[e.r][e.b*n+e.a];
                if(ab<=0.||ba<=0.) continue;
                const auto accept=[&](double w){return std::min(1.,w*room_cache[e.r].comfort);};
                const double fertility=std::min(2.,*cats[e.a]->fertility * *cats[e.b]->fertility);
                const auto& totals=room_cache[e.r].totals;
                weight=.5*(ab/totals[e.a]+ba/totals[e.b])*accept(ab)*accept(ba)*fertility;
                if(weight<=0.) continue;
            }
            used[e.a]=used[e.b]=true;++matched;++count[e.r];
            int allocated=-1;
            // A physical pair meets at most one recovery quota, even if Profiles overlap.
            unsigned largest_gap=0;
            for(unsigned k=0;k<e.profiles.size();++k) {
                const auto required=(policy.profiles[k].minimum_breeders+1)/2;
                const auto gap=required>profile_pairs[k]?required-profile_pairs[k]:0;
                if(e.profiles[k]>0&&gap>largest_gap) {allocated=static_cast<int>(k);largest_gap=gap;}
            }
            if(allocated>=0) ++profile_pairs[allocated];
            result.opportunities+=weight;
            result.score[1]+=weight*e.utility;
            // One opportunity per task and one task per physical pairing.
            // Do not credit a projected kitten or alter the quota layer.
            const std::string* route=nullptr;
            for(const auto& [generation,id]:e.tasks)if(served.insert(id).second) {
                result.score[1]+=weight*(generation+1.)/3.;
                route=&id;break;
            }
            if(settings.adaptive_rooms) {
                for(size_t i=0;i<e.profiles.size();++i) {
                    const double mass=weight*e.profiles[i];
                    result.score[1]-=mass;
                    goal_mass[i]+=mass;
                }
                goal_mass.back()+=weight*e.all7;
            }
            result.score[2]+=weight*(1.+e.all7)/(1.+e.risk);
            if(details) result.pairs.push_back({{"parent_a",cats[e.a]->id},{"parent_b",cats[e.b]->id},{"room_id",settings.rooms[e.r].id},
                {"allocated_profile",allocated<0?json(nullptr):json(policy.profiles[allocated].id)},
                {"conditional_target_utility",e.utility},{"risk_proxy",e.risk},{"opportunity_weight",weight}});
            if(details&&allocated>=0)
                result.pairs.back()["allocated_target_lower"]=e.profiles[allocated];
            if(details&&route)result.pairs.back()["task_id"]=*route;
        }
        // Diminishing search utility for repeated opportunities toward one
        // goal. Only the joint simulation measures actual retained coverage.
        for(double mass:goal_mass)result.score[1]+=std::sqrt(mass);
        for(unsigned k=0;k<policy.profiles.size();++k) {
            const auto& a=assets["profiles"][k];
            const auto required=(policy.profiles[k].minimum_breeders+1)/2;
            const auto gap=required>profile_pairs[k]?required-profile_pairs[k]:0;
            result.unfilled+=gap;
            result.score[0]-=gap;
            result.score[0]-=a["carrier_deficit"].get<double>()+a["breeder_deficit"].get<double>()+a["young_deficit"].get<double>();
        }
        result.score[3]=static_cast<double>(matched)-static_cast<double>(result.moves);
        return result;
    }
    json describe(const Layout& x) {
        const auto errors=violations(x);auto e=evaluate(x,true);json assignment=json::array(),population=json::object();
        json fixed=json::object();
        for(unsigned r=0;r<fixed_occupancy.size();++r) {fixed[settings.rooms[r].id]=fixed_occupancy[r];population[settings.rooms[r].id]=fixed_occupancy[r];}
        for(unsigned i=0;i<x.size();++i) {
            const auto dest=x[i]<0?cats[i]->room_id:settings.rooms[x[i]].id;
            assignment.push_back({{"cat_id",cats[i]->id},{"room_id",dest},{"pinned",pinned[i]},{"protected",protected_cat[i]}});
            population[dest]=population.value(dest,0u)+1;
        }
        return {{"feasible",errors.empty()},{"violations",errors},{"score",e.score},{"moves",e.moves},
            {"assignment",assignment},{"population",population},{"fixed_dead_occupancy",fixed},{"matched_pairs",e.pairs},{"unfilled_pair_slots",e.unfilled},{"opportunity_mass",e.opportunities},
            {"retained_offspring_prediction",nullptr},{"potential_birth_prediction",nullptr}};
    }
};
}
std::optional<json> order_room_moves(const json& moves,std::map<std::string,unsigned> counts,
    const std::map<std::string,unsigned>& capacities) {
    // Bounded retry only when greedy ordering exhausted a vacancy too early.
    // Moves with the same endpoints are interchangeable for capacity purposes.
    if(moves.size()>64) return std::nullopt;
    using Edge=std::pair<std::string,std::string>;
    std::map<Edge,std::vector<size_t>> groups;
    for(size_t i=0;i<moves.size();++i) {
        const auto& m=moves.at(i);
        groups[{m.at("source_room").get<std::string>(),m.at("target_room").get<std::string>()}].push_back(i);
    }
    std::set<std::vector<size_t>> visited;
    std::vector<size_t> path;
    const auto search=[&](auto& self)->bool {
        if(path.size()==moves.size()) return true;
        if(visited.size()>=4096) return false;
        std::vector<size_t> key;
        for(const auto& [edge,ids]:groups) key.push_back(ids.size());
        if(!visited.insert(std::move(key)).second) return false;
        for(auto& [edge,ids]:groups) {
            const auto& [from,to]=edge;
            if(ids.empty()||!counts[from]||counts[to]>=capacities.at(to)) continue;
            path.push_back(ids.back());ids.pop_back();--counts[from];++counts[to];
            if(self(self)) return true;
            ++counts[from];--counts[to];ids.push_back(path.back());path.pop_back();
        }
        return false;
    };
    if(!search(search)) return std::nullopt;
    auto ordered=json::array();
    for(auto index:path) {
        auto action=moves.at(index);
        action["depends_on"]=json::array();
        if(!ordered.empty()) action["depends_on"].push_back(ordered.back().at("id"));
        ordered.push_back(std::move(action));
    }
    return ordered;
}
PlannerSettings planner_settings(const json& snapshot,const json& input) {
    if(!input.at("rooms").is_array()) throw std::runtime_error("Planner rooms must be an array");
    PlannerSettings s;s.seed=bounded(input,"seed",1,2147483647);s.iterations=bounded(input,"iterations",2000,1000000);
    if(snapshot.value("complete",false)&&snapshot.contains("cats")&&snapshot.at("cats").is_array()&&
       snapshot.contains("food")&&snapshot.at("food").is_number_integer()){
        for(const auto& c:snapshot.at("cats"))
            if(c.contains("evolution_hold")&&c.value("alive",json(false))==true&&c.value("stray",json(true))==false)
                s.discovery_holds.insert(c.at("id").get<std::string>());
        const auto census=resident_census(snapshot);
        if(census.at("ready")==true){
            s.residents=census.at("population");
            s.stock=snapshot.at("food");
            s.demand=food_estimate(snapshot,census).at("estimated_daily");
        }
    }
    s.greedy_passes=bounded(input,"greedy_passes",3,100);s.top_k=bounded(input,"top_k",8,100000);
    if(!s.top_k) throw std::runtime_error("top_k must be positive");
    s.temperature=input.value("temperature",1.);s.cooling=input.value("cooling",.995);
    if(!std::isfinite(s.temperature)||s.temperature<=0||!std::isfinite(s.cooling)||s.cooling<=0||s.cooling>1.) throw std::runtime_error("Invalid annealing schedule");
    s.safe_ids=input.value("safe_ids",std::set<std::string>{});s.task_ids=input.value("task_ids",std::set<std::string>{});
    const auto tracking=snapshot.value("runtime_task_tracking",json::object());
    if(tracking.value("in_scope",false)&&tracking.value("ready",false)) {
        const auto ids=tracking.at("protected_ids").get<std::set<std::string>>();
        s.task_ids.insert(ids.begin(),ids.end());
        s.task_frontiers=tracking.value("frontiers",json::array());
    }
    const bool competition=input.value("competition_scoring",false);
    s.adaptive_rooms=input.value("adaptive_rooms",false);
    if(s.adaptive_rooms&&!competition)throw std::runtime_error("Adaptive rooms require competition scoring");
    if(input.contains("search_move_budget")) s.search_move_budget=bounded(input,"search_move_budget",0);
    if(competition) {
        const auto digest=beta_executable_sha256(snapshot.value("game_build_id",""));
        if(digest.empty()||snapshot.at("source").at("executable_sha256")!=std::string(digest)||
           snapshot.at("snapshot_kind")!="live_house"||snapshot.at("complete")!=true)
            throw std::runtime_error("Competition scoring needs a complete build-matched live archive");
        for(const auto& cat:snapshot.at("cats")) if(!cat.at("stray").get<bool>()&&cat.at("alive")==true)
            s.kinship.emplace(cat.at("id").get<std::string>(),cat.at("native_pair_kinship").get<std::map<std::string,double>>());
    }
    std::set<std::string> seen,available;
    for(const auto& room:snapshot.at("rooms")) available.insert(room.at("id").get<std::string>());
    for(const auto& j:input.at("rooms")) {
        PlanningRoom r;r.id=j.at("id").get<std::string>();r.role=j.value("role","manual");
        if(r.id.empty()||!seen.insert(r.id).second||!available.contains(r.id)) throw std::runtime_error("Duplicate/absent room ID");
        const std::set<std::string> roles{"manual","breeding","genetics","outcross","mutation","fight","mutation_fight","safe","storage"};
        if(!roles.contains(r.role)) throw std::runtime_error("Unknown room role");
        r.capacity=bounded(j,"capacity",0);r.pair_capacity=bounded(j,"pair_capacity",0);
        r.safe=j.value("safe",false);r.breeding=j.value("breeding",false);r.stimulation=j.value("stimulation",0.);
        if(!std::isfinite(r.stimulation)) throw std::runtime_error("Invalid stimulation");
        if((r.role=="fight"||r.role=="mutation_fight")&&r.safe) throw std::runtime_error("Fight room cannot be marked safe");
        r.exemption=j.value("exemption","unknown");r.evidence=j.value("evidence","");
        if (!beta_executable_sha256(snapshot.value("game_build_id","")).empty() && snapshot.value("snapshot_kind","")=="live_house")
            for (const auto& observed : snapshot.at("rooms")) if (observed.at("id")==r.id && observed.contains("native_birth_rules")) {
                const auto& birth=observed.at("native_birth_rules");
                if (birth.contains("allow_gay_kittens")) r.native_allow_same_sex=birth.at("allow_gay_kittens").get<bool>();
                if (beta_room_blocks_births(observed)) r.breeding=false;
                if(competition&&r.breeding&&r.pair_capacity) {
                    if(s.adaptive_rooms) {
                        r.stimulation=observed.at("base_attributes").at("Stimulation").get<double>();
                        if(!std::isfinite(r.stimulation))throw std::runtime_error("Invalid observed stimulation");
                        r.evidence="Observed Stimulation and population Comfort; configured role and capacity";
                    }
                    if(birth.at("comfort_effect_enum")!=0x1c||birth.at("kinship_aversion_effect_enum")!=0x27)
                        throw std::runtime_error("Unknown competition room effects");
                    const double comfort=birth.at("comfort_multiplier_for_population"),aversion=birth.at("kinship_aversion");
                    if(!std::isfinite(comfort)||!std::isfinite(aversion)) throw std::runtime_error("Invalid room inputs");
                    s.competition.emplace(r.id,PlannerSettings::Competition{comfort,aversion,observed.at("resident_count").get<unsigned>()});
                }
            }
        if(competition&&r.breeding&&r.pair_capacity&&!s.competition.contains(r.id))
            throw std::runtime_error("Missing native competition inputs");
        if(r.exemption!="unknown"&&r.exemption!="limited"&&r.exemption!="exempt") throw std::runtime_error("Invalid exemption state");
        if(r.exemption!="unknown"&&r.evidence.empty()) throw std::runtime_error("Exemption scenario requires explicit evidence/assumption");
        s.rooms.push_back(std::move(r));
    }
    // Unconfigured observed rooms are manual. They cannot receive new cats.
    for(const auto& j:snapshot.at("rooms")) if(!seen.contains(j.at("id").get<std::string>())) {
        PlanningRoom r;r.id=j.at("id").get<std::string>();
        r.capacity=100000;s.rooms.push_back(std::move(r));
    }
    if(s.rooms.empty()) throw std::runtime_error("No rooms to plan");
    return s;
}
std::set<std::string> PlannerSettings::managed_rooms() const {
    std::set<std::string> ids;
    for (const auto& room : rooms) if (room.role != "manual") ids.insert(room.id);
    return ids;
}
Policy PlannerSettings::with_stock_protection(Policy policy) const {
    policy.protected_ids.insert(task_ids.begin(), task_ids.end());
    policy.protected_ids.insert(safe_ids.begin(), safe_ids.end());
    return policy;
}
json plan_rooms(const House& input,const Policy& policy,const RuleSet& rules,const PlannerSettings& settings) {
    const auto start=std::chrono::steady_clock::now();House house=input;apply_rules(house,rules);
    Search search(house,policy,rules,settings);
    json report={{"schema_version",1},{"report_kind","offline_m3_room_plan"},{"game_writes",false},{"planning_ready",false},
        {"save_id",house.save_id},{"day",house.day},{"state_version",house.version},{"game_build_id",house.game_build_id},
        {"executable_sha256",house.executable_sha256},{"seed",settings.seed},{"assets",search.assets},{"original",search.describe(search.original)},
        {"unknown_pair_room_combinations",search.unknown_pairs},{"competition_scoring",!settings.competition.empty()},
        {"adaptive_rooms",settings.adaptive_rooms},{"all7_outcross_active",search.wash},{"all7_dual_active",search.dual},
        {"lineage_pressure",search.pressure},{"lineage_maintenance",search.maintain},
        {"score_layers",{"negative_recovery_deficits","weighted_target_utility","risk_adjusted_opportunities","matched_pairs_minus_moves"}},
        {"model_status","offline_uncalibrated_proxy"},{"birth_selection_status","unknown_pending_verified_selector"},
        {"notes",{"No calibrated birth rate, retained-offspring model, MC or finite-generation lookahead is claimed.",
            "Pair matching is greedy without replacement; unknown compatibility is excluded from score, not removed from population.",
            "Opportunity weights are search proxies, not calibrated birth probabilities. Nonpositive known fertility cannot form a birth pair.",
            "Stimulation, safety, capacity and exemption are explicit offline assumptions; no furniture ID grants native compatibility.",
            "All resident cats are retained; strays/dead cats are not assigned. No discard, furniture move or native execution is generated."}}};
    json rooms=json::array();for(const auto& r:settings.rooms) rooms.push_back({{"id",r.id},{"role",r.role},{"capacity",r.capacity},
        {"safe",r.safe},{"breeding",r.breeding},{"pair_capacity",r.pair_capacity},{"stimulation",r.stimulation},{"exemption",r.exemption},{"evidence",r.evidence}});
    report["room_scenarios"]=rooms;
    if(search.dual&&policy.lineage_target>0){
        auto& budget=report["lineage_resources"];
        budget={{"target",policy.lineage_target},{"residents",settings.residents},{"food",settings.stock},
                {"discovery_holds",settings.discovery_holds.size()},
                {"daily_demand",settings.demand},{"advisory_only",true}};
        if(settings.demand>=0&&settings.stock>=0){
            const auto three_days=3LL*settings.demand;
            budget["three_day_food"]=three_days;
            budget["shortfall"]=std::max(0LL,three_days-settings.stock);
        }
    }
    report["task_frontiers"]=settings.task_frontiers;
    Layout greedy=search.original;
    if(!search.violations(greedy).empty()&&!search.repair(greedy)) {
        report["capacity_diagnostics"]=search.capacity_diagnostics();
        report["status"]="infeasible";report["reason"]="No safe capacity assignment satisfies pinned/manual/protection constraints";
        report["greedy"]=nullptr;report["annealed"]=nullptr;report["action_preview"]={{"preview_only",true},{"actions",json::array()}};return report;
    }
    const auto greedy_start=std::chrono::steady_clock::now();
    const Layout repaired=greedy;
    const auto initial=search.evaluate(greedy);
    auto best_score=initial.score;
    // The budget limits voluntary changes, never the required feasibility repair.
    const auto within_budget=[&](const Layout& layout) {
        if(!settings.search_move_budget) return true;
        unsigned moved=0;
        for(size_t i=0;i<layout.size();++i) moved+=layout[i]!=search.original[i];
        return moved<=initial.moves+*settings.search_move_budget;
    };
    report["repair_moves"]=initial.moves;
    if(settings.search_move_budget) report["search_move_budget"]=*settings.search_move_budget;
    unsigned k=settings.top_k,evaluations=0,expansions=0;
    std::vector<const Edge*> proposals;
    auto rebuild=[&] {
        proposals.clear();std::map<std::pair<int,int>,unsigned> counts;
        const auto priority = [&](int cat) {
            const auto& id=search.cats[cat]->id;
            const auto reasons=search.assets.at("protected_cats").find(id);
            return settings.task_ids.contains(id) || (reasons!=search.assets.at("protected_cats").end() &&
                std::any_of(reasons->begin(),reasons->end(),[](const json& reason) {
                    const auto& label=reason.get_ref<const std::string&>();
                    return label=="target_skill_donor" || label.starts_with("unique_profile_trait:") || label.starts_with("valuable_part:");
                }));
        };
        for(const auto& edge:search.edges) {
            const bool preserve=priority(edge.a)||priority(edge.b);
            if(preserve||counts[{edge.a,edge.r}]<k||counts[{edge.b,edge.r}]<k) {proposals.push_back(&edge);++counts[{edge.a,edge.r}];++counts[{edge.b,edge.r}];}
        }
    };
    rebuild();
    // Competition scoring commits one best neighbour per pass. A second
    // independent target may need a new mate for a displaced pair. Re-evaluate
    // the changed layout before annealing, keeping the original move budget.
    const auto goals=std::count_if(policy.profiles.begin(),policy.profiles.end(),
        [](const auto& p){return p.minimum_breeders>0;});
    const unsigned coverage_limit=settings.greedy_passes&&settings.adaptive_rooms&&
        !settings.competition.empty()&&goals>1?static_cast<unsigned>(std::min<std::ptrdiff_t>(goals+1,6)):0;
    unsigned extra_passes=0;
    for(unsigned pass=0;pass<std::max(settings.greedy_passes,coverage_limit);++pass) {
        if(pass>=settings.greedy_passes){
            if(!search.evaluate(greedy).unfilled)break;
            ++extra_passes;
        }
        bool improved=false;
        // With continuous choice weights even tiny denominator changes can improve
        // a score. Compare the whole neighbourhood before accepting a move.
        Layout pass_best;
        auto consider=[&](Layout candidate) {
            if(!within_budget(candidate)||!search.violations(candidate).empty()) return;
            ++evaluations;
            if(candidate==greedy) return;
            auto score=search.evaluate(candidate).score;
            if(better(score,best_score)) {
                if(settings.competition.empty()) greedy=std::move(candidate);
                else pass_best=std::move(candidate);
                best_score=score;improved=true;
            }
        };
        for(unsigned i=0;i<greedy.size();++i) for(int r:search.allowed[i]) {auto x=greedy;x[i]=r;consider(std::move(x));}
        for(unsigned i=0;i<greedy.size();++i) if(!search.pinned[i]) for(unsigned j=i+1;j<greedy.size();++j) if(!search.pinned[j]) {
            auto x=greedy;std::swap(x[i],x[j]);consider(std::move(x));
        }
        for(const auto* edge:proposals) {auto x=greedy;x[edge->a]=edge->r;x[edge->b]=edge->r;consider(std::move(x));}
        if(improved&&!settings.competition.empty()) greedy=std::move(pass_best);
        if(!improved&&!search.edges.empty()&&k<search.cats.size()) {k=std::min(static_cast<unsigned>(search.cats.size()),k*2);++expansions;rebuild();}
        else if(!improved) break;
    }
    const auto annealing_start=std::chrono::steady_clock::now();
    Layout current=greedy,best=greedy;auto current_score=best_score;
    std::mt19937 rng(settings.seed);std::uniform_real_distribution<double> uniform(0.,1.);
    unsigned accepted=0,valid=0;
    unsigned previous_phase=0;
    if(!current.empty()) for(unsigned step=0;step<settings.iterations;++step) {
        const unsigned phase=std::min(3u,static_cast<unsigned>((static_cast<unsigned long long>(step)*4)/std::max(1u,settings.iterations)));
        if(phase!=previous_phase) {current=best;current_score=best_score;previous_phase=phase;}
        auto x=current;const unsigned i=rng()%static_cast<unsigned>(x.size());
        if(step%3==0&&!proposals.empty()) {const auto* edge=proposals[rng()%proposals.size()];x[edge->a]=edge->r;x[edge->b]=edge->r;}
        else if(step%3==1) {const unsigned j=rng()%static_cast<unsigned>(x.size());std::swap(x[i],x[j]);}
        else if(!search.allowed[i].empty()) x[i]=search.allowed[i][rng()%search.allowed[i].size()];
        if(!within_budget(x)||!search.violations(x).empty()) continue;
        ++valid;++evaluations;const auto score=search.evaluate(x).score;
        // Four phases: freeze higher-level best values before annealing a lower layer.
        bool higher_equal=true;
        for(unsigned level=0;level<phase;++level) {
            if(score[level]>best_score[level]+1e-9) break;
            if(score[level]<best_score[level]-1e-9) {higher_equal=false;break;}
        }
        const double temperature=std::max(1e-12,settings.temperature*std::pow(settings.cooling,step%(std::max(1u,settings.iterations/4))));
        if(higher_equal&&(better(score,current_score)||uniform(rng)<std::exp(std::min(0.,(score[phase]-current_score[phase])/temperature)))) {
            current=std::move(x);current_score=score;++accepted;
            if(better(score,best_score)) {best=current;best_score=score;}
        }
    }
    report["status"]="offline_feasible";report["greedy"]=search.describe(greedy);report["annealed"]=search.describe(best);
    const auto preview=[&](const Layout& target_layout) {
        json pending=json::array(),actions=json::array();
        for(unsigned i=0;i<target_layout.size();++i) if(target_layout[i]!=search.original[i]) pending.push_back({{"id","move:"+search.cats[i]->id},
            {"kind","MoveCat"},{"subject_id",search.cats[i]->id},{"source_room",search.cats[i]->room_id},{"target_room",settings.rooms[target_layout[i]].id},{"depends_on",json::array()}});
        std::map<std::string,unsigned> counts,capacities;
        for(const auto& cat:house.cats) if(!cat.stray) ++counts[cat.room_id];
        for(const auto& room:settings.rooms) capacities[room.id]=room.capacity;
        const auto initial_counts=counts;
        // Order vacancy-producing moves first. Full-room cycles need a verified buffer/native protocol.
        while(!pending.empty()) {
            auto it=std::find_if(pending.begin(),pending.end(),[&](const json& action){
                const auto target=action["target_room"].get<std::string>();return counts[target]<capacities[target];
            });
            if(it==pending.end()) break;
            auto action=*it;--counts[action["source_room"].get<std::string>()];++counts[action["target_room"].get<std::string>()];
            if(!actions.empty()) action["depends_on"].push_back(actions.back()["id"]);
            actions.push_back(std::move(action));pending.erase(it);
        }
        if(!pending.empty() && actions.size()+pending.size()<=64) {
            auto all=actions;
            for(const auto& action:pending) all.push_back(action);
            if(auto ordered=order_room_moves(all,initial_counts,capacities)) {
                actions=std::move(*ordered);
                pending.clear();
            }
        }
        return json{{"save_id",house.save_id},{"day",house.day},{"state_version",house.version},{"preview_only",true},
            {"execution_status","native_adapter_not_connected"},{"actions",actions},{"blocked_moves",pending},
            {"sequence_feasible",pending.empty()},{"sequence_note",pending.empty()?"Ordered under declared offline capacities":"Full-room cycle needs verified temporary capacity; no buffer is invented"}};
    };
    // Optional manual refinement. The normal search chooses the actual parents.
    // Never exchange an allocated cross or a task opportunity for another room.
    if(settings.separate_mutations&&settings.adaptive_rooms&&settings.search_move_budget&&
       !settings.competition.empty()&&nursery::goal_count(policy)>=2){
        const auto& baseline=report.at("annealed").at("matched_pairs");
        std::set<std::string> mutation_goals;
        for(const auto& profile:policy.profiles)if(nursery::mutation_goal(profile))mutation_goals.insert(profile.id);
        std::map<std::string,int> indices;
        auto frozen=search.pinned;
        for(int i=0;i<int(search.cats.size());++i){
            const auto& c=*search.cats[i];
            indices[c.id]=i;
            if(settings.task_ids.contains(c.id)||settings.safe_ids.contains(c.id)||c.needs_care())frozen[i]=true;
        }
        std::vector<nursery::Pair> pairs;
        std::set<std::string> active,occupied;
        for(const auto& row:baseline){
            const auto a=indices.at(row.at("parent_a").get<std::string>());
            const auto b=indices.at(row.at("parent_b").get<std::string>());
            const auto goal=row.at("allocated_profile").is_string()?row.at("allocated_profile").get<std::string>():"";
            if(mutation_goals.contains(goal)){
                active.insert(goal);occupied.insert(row.at("room_id").get<std::string>());
                pairs.push_back({a,b,goal});
            }else if(!goal.empty())frozen[a]=frozen[b]=true;
        }
        auto& info=report["mutation_rooms"];
        info={{"goals",active.size()},{"before",occupied.size()},{"after",occupied.size()},{"changed",false}};
        if(active.size()>=2&&occupied.size()<active.size()){
            std::vector<nursery::Room> nurseries;
            for(size_t r=0;r<settings.rooms.size();++r){
                const auto& room=settings.rooms[r];
                const auto it=settings.competition.find(room.id);
                const bool breed=room.breeding&&room.safe&&room.pair_capacity&&it!=settings.competition.end();
                nurseries.push_back({room.capacity,search.fixed_occupancy[r],breed?it->second.population:0u,
                    breed?it->second.comfort:0.,breed,room.role=="manual",room.role=="storage"});
            }
            const auto weight=[&](int r,int a,int b){return search.choice[r][a*search.cats.size()+b];};
            const auto allowed=[&](int i,int r){
                const auto& options=search.allowed[i];
                return (!frozen[i]||best[i]==r)&&std::find(options.begin(),options.end(),r)!=options.end();
            };
            const auto check=[&](const Layout& x){
                if(!within_budget(x)||!search.violations(x).empty())return false;
                for(size_t i=0;i<x.size();++i)if(frozen[i]&&x[i]!=best[i]&&x[i]!=search.original[i])return false;
                std::set<int> distinct;
                for(const auto& pair:pairs)distinct.insert(x[pair.a]);
                if(distinct.size()<=occupied.size())return false;
                // A locked-in route can stay in its original room instead of
                // inheriting unrelated voluntary moves from the first search.
                const auto candidate=search.evaluate(x,true);
                for(const auto& old:baseline){
                    if(old.at("allocated_profile").is_null()&&!old.contains("task_id"))continue;
                    if(std::none_of(candidate.pairs.begin(),candidate.pairs.end(),[&](const json& row){
                        return row.at("parent_a")==old.at("parent_a")&&row.at("parent_b")==old.at("parent_b")&&
                            row.at("allocated_profile")==old.at("allocated_profile")&&
                            row.value("task_id","")==old.value("task_id","");
                    }))return false;
                }
                return preview(x).at("sequence_feasible")==true;
            };
            const auto refined=nursery::separate(nurseries,pairs,search.original,best,frozen,
                initial.moves+*settings.search_move_budget,weight,allowed,check);
            if(refined!=best){
                best=refined;
                std::set<int> distinct;
                for(const auto& pair:pairs)distinct.insert(best[pair.a]);
                info["after"]=distinct.size();info["changed"]=true;
                report["annealed"]=search.describe(best);
            }
        }
    }
    report["original"]["action_preview"]=preview(search.original);
    report["greedy"]["action_preview"]=preview(greedy);
    report["annealed"]["action_preview"]=preview(best);
    // Optional swaps can consume the last vacant position needed to evacuate an
    // overfull room. Keep the original hard-repair proposal for normal screening.
    if(initial.moves && report["greedy"]["action_preview"]["sequence_feasible"]==false &&
        report["annealed"]["action_preview"]["sequence_feasible"]==false) {
        auto sequence=preview(repaired);
        if(sequence.at("sequence_feasible")==true) {
            report["capacity_repair"]=search.describe(repaired);
            report["capacity_repair"]["action_preview"]=std::move(sequence);
        }
    }
    report["action_preview"]=report["annealed"]["action_preview"];
    report["search"]={{"iterations",settings.iterations},{"feasible_neighbors",valid},{"accepted",accepted},{"evaluations",evaluations},
        {"extra_coverage_passes",extra_passes},{"initial_top_k",settings.top_k},{"final_top_k",k},{"expansions",expansions},
        {"initialization_ms",std::chrono::duration<double,std::milli>(greedy_start-start).count()},
        {"greedy_ms",std::chrono::duration<double,std::milli>(annealing_start-greedy_start).count()},
        {"annealing_ms",std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-annealing_start).count()},
        {"elapsed_ms",std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()}};
    return report;
}
BirthSelection select_births(const std::vector<BirthCandidate>& candidates,const std::vector<PlanningRoom>& rooms,const BirthSelector& selector) {
    if(!selector) return {false,{},"No verified birth selection rule; unknown is not unlimited"};
    const auto result=selector(candidates,rooms);std::set<std::string> available,retained;
    for(const auto& c:candidates) if(c.id.empty()||!available.insert(c.id).second) throw std::runtime_error("Invalid birth candidate identity");
    for(const auto& id:result.retained_ids) if(!available.contains(id)||!retained.insert(id).second) throw std::runtime_error("Selector returned duplicate/absent candidate");
    if((!result.known&&!result.retained_ids.empty())||(result.known&&result.evidence.empty())) throw std::runtime_error("Selector lacks verified result/evidence");
    return result;
}
}
