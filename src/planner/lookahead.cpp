#include "autohouse/lookahead.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/beta_target.h"
#include "autohouse/breeding.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <tuple>

namespace autohouse {
using nlohmann::json;
namespace {
constexpr auto& physical_names=beta_physical_slots;
constexpr auto& logical_slot=beta_logical_slots;
constexpr auto& first_side=beta_first_side;
struct Part {
    std::uint32_t id;bool definition,defect;
    bool operator<(const Part& other)const{return std::tie(id,definition,defect)<std::tie(other.id,other.definition,other.defect);}
};
using PartPool=std::map<Part,double>;
using SkillState=std::vector<std::string>;
struct SkillPool {std::map<SkillState,double> states;bool known=true;std::string forced_passive;};
struct Projection {
    std::array<PartPool,15> parts;
    std::array<std::map<int,double>,7> stats;
    SkillPool active,passive;
    std::map<std::string,double> native_kinship;
    std::map<std::string,std::optional<double>> supported_kinship;
};
double clamp(double p){return std::clamp(p,0.,1.);}
Probability known_mass_bounds(double match, double known) {
    const double lower = clamp(match);
    return {lower, clamp(lower + clamp(1. - known))};
}
Probability intersection(const std::vector<Probability>& components) {
    if(components.empty())return {1.,1.};
    double lower=1.-components.size(),upper=1.;
    for(const auto& p:components){lower+=p.lower;upper=std::min(upper,p.upper);}
    return {clamp(lower),clamp(upper)};
}
void keys(const json& object,const std::set<std::string>& allowed) {
    if(!object.is_object())throw std::runtime_error("Lookahead configuration must be an object");
    for(auto i=object.begin();i!=object.end();++i)if(!allowed.contains(i.key()))throw std::runtime_error("Unknown lookahead key: "+i.key());
}
Part canonical_part(unsigned logical,std::uint32_t id,const Catalog& catalog) {
    const auto category=logical==5?"legs":slot_names.at(logical);
    const auto* definition=catalog.find("mutations",std::string(category)+":"+std::to_string(std::bit_cast<std::int32_t>(id)));
    return {id,definition!=nullptr,definition?definition->at("birth_defect").get<bool>():false};
}
bool is_class(const SkillState& state,bool passive,const Catalog& catalog) {
    bool found=false;
    for(const auto& id:state) {
        const auto* definition=catalog.find(passive?"passives":"abilities",id);
        if(!definition||!definition->contains("class_id"))throw std::runtime_error("Lookahead requires resolved skill class metadata: "+id);
        const auto& type=definition->at("class_id");
        if(!type.is_null()&&!type.is_string())throw std::runtime_error("Invalid skill class metadata");
        if(type.is_string()&&!type.get_ref<const std::string&>().empty()&&type!="Colorless")found=true;
    }
    return found;
}
SkillPool real_skills(const json& raw,bool passive,const Catalog& catalog) {
    SkillState slots;
    const auto& input=raw.at(passive?"passive_slots":"active_skill_slots");
    if(!input.is_array()||input.size()>(passive?2u:4u))throw std::runtime_error("Lookahead skill slot budget exceeded");
    for(const auto& value:input) {
        const auto id=value.is_string()?value.get<std::string>():value.at("id").get<std::string>();
        if(id.empty()||id=="None")continue;
        slots.push_back(id);
    }
    std::sort(slots.begin(),slots.end());
    if(is_class(slots,passive,catalog)!=raw.at(passive?"native_has_class_passive":"native_has_class_active"))
        throw std::runtime_error("Lookahead class metadata differs from the native donor flag");
    return {{{slots,1.}},true,passive?beta_skill_share_passive(input):std::string{}};
}
SkillPool inherit_skills(const SkillPool& mom,const SkillPool& dad,const BetaInheritance& environment,
    bool passive,const Catalog& catalog,const std::optional<std::map<std::string,double>>& initial_active) {
    SkillPool result;
    if(!mom.known||!dad.known) {
        result.known=false;return result;
    }
    SkillState initial;
    if (passive) {
        const auto& forced=dad.forced_passive.empty()?mom.forced_passive:dad.forced_passive;
        if (!forced.empty()) initial.push_back(forced);
    }
    for(const auto& [m,pm]:mom.states)for(const auto& [d,pd]:dad.states) {
        const auto draws=beta_skill_draw(m,d,is_class(m,passive,catalog),is_class(d,passive,catalog),environment,passive);
        std::map<SkillState,double> states{{initial,pm*pd}};
        for(unsigned attempt=0;attempt<(passive?1u:2u);++attempt) {
            const double chance=clamp(environment.parameters[passive?2:attempt]);
            std::map<SkillState,double> next;
            for(const auto& [state,p]:states) {
                // BBFB0's initial active is cleared only on a successful
                // first attempt (ADD24). Legacy archives may lack its pool.
                if(passive||attempt!=0)next[state]+=p*(1.-chance);
                else if(initial_active)for(const auto& [id,probability]:*initial_active) {
                    SkillState starter;
                    if(!id.empty())starter.push_back(id);
                    next[starter]+=p*(1.-chance)*probability;
                }
                for(const auto& [id,probability]:draws) {
                    auto child=state;
                    if(!id.empty()) {
                        if(passive) child={id};
                        else if(!std::binary_search(child.begin(),child.end(),id))
                            child.insert(std::lower_bound(child.begin(),child.end(),id),id);
                    }
                    next[child]+=p*chance*probability;
                }
            }
            states=std::move(next);
        }
        for(const auto& [state,p]:states)result.states[state]+=p;
    }
    return result;
}
void project_mutation_protection(Projection& child,const Projection& mom,const Projection& dad,
    const RuleSet& rules,const Catalog& catalog) {
    if (!rules.protect_parental_target_mutations) return;
    for (unsigned slot=0;slot<slot_names.size();++slot) {
        const auto& targets=rules.target_mutation_ids[slot];
        if (targets.empty()) continue;
        const auto start=first_side[slot],end=start+(beta_bilateral_slot(slot)?2u:1u);
        std::set<std::uint32_t> possible,certain;
        for (const auto* parent : {&mom,&dad}) for (unsigned side=start;side<end;++side) {
            double mass=0.;
            for (const auto& [part,p] : parent->parts[side]) {
                mass+=p;
                if (p<=0. || !part.definition || part.defect || !targets.contains(part.id)) continue;
                possible.insert(part.id);
                if (p>=1.-1e-12) certain.insert(part.id);
            }
            if (mass<1.-1e-12) possible.insert(targets.begin(),targets.end());
        }
        if (possible.empty()) continue;
        std::optional<Part> known;
        if (possible.size()==1 && certain.contains(*possible.begin())) {
            auto part=canonical_part(slot,*possible.begin(),catalog);
            if (part.definition && !part.defect) known=part;
        }
        for (unsigned side=start;side<end;++side) {
            auto& pool=child.parts[side];
            double affected=0.;
            for (auto it=pool.begin();it!=pool.end();) {
                if (it->first.defect) {++it;continue;}
                affected+=it->second;
                it=pool.erase(it);
            }
            if (known) pool[*known]+=affected;
        }
    }
}
Projection cross(const Projection& mom,const Projection& dad,const BetaInheritance& environment,double coi,const Catalog& catalog,
    const std::optional<std::map<std::string,double>>& initial_active) {
    Projection child;
    for(unsigned slot=0;slot<15;++slot) {
        if(environment.parameters[15]==0.&&2.*coi+environment.parameters[16]==0.) {
            // A known source remains usable even when the other side was
            // reset: unbiased parental choice does not depend on its ID.
            for(const auto* parent:{&mom,&dad})for(const auto& [part,p]:parent->parts[slot])
                child.parts[slot][canonical_part(logical_slot[slot],part.id,catalog)]+=.5*p;
            continue;
        }
        for(const auto& [m,pm]:mom.parts[slot])for(const auto& [d,pd]:dad.parts[slot]) {
            const double q=beta_part_maternal_probability(m.definition,m.defect,d.definition,d.defect,coi,environment);
            child.parts[slot][canonical_part(logical_slot[slot],m.id,catalog)]+=pm*pd*q;
            child.parts[slot][canonical_part(logical_slot[slot],d.id,catalog)]+=pm*pd*(1.-q);
        }
    }
    for(unsigned left=4;left<14;left+=2) {
        auto mixture=child.parts[left];
        for(auto& [part,p]:mixture)p*=.5;
        for(const auto& [part,p]:child.parts[left+1])mixture[part]+=.5*p;
        child.parts[left]=child.parts[left+1]=std::move(mixture);
    }
    if (environment.enhancements) project_mutation_protection(child,mom,dad,*environment.enhancements,catalog);
    // Missing reset pools and post-inheritance COI effects stay unknown.
    // Removing their whole event mass is conservative for every physical slot.
    const double known=(1.-.2/11.)*(1.-(coi>=.05?clamp(2.*coi):0.));
    for(auto& pool:child.parts)for(auto& [part,p]:pool)p*=known;
    for(unsigned stat=0;stat<7;++stat)for(const auto& [m,pm]:mom.stats[stat])for(const auto& [d,pd]:dad.stats[stat]) {
        const double q=beta_stat_maternal_probability(m,d,environment);
        child.stats[stat][m]+=pm*pd*q;child.stats[stat][d]+=pm*pd*(1.-q);
    }
    child.active=inherit_skills(mom.active,dad.active,environment,false,catalog,initial_active);
    child.passive=inherit_skills(mom.passive,dad.passive,environment,true,catalog,initial_active);
    for(const auto& [id,kin]:mom.native_kinship) {
        child.native_kinship[id]=.5*(kin+dad.native_kinship.at(id));
        const auto a=mom.supported_kinship.at(id),b=dad.supported_kinship.at(id);
        child.supported_kinship[id]=a&&b?std::optional<double>(.5*(*a+*b)):std::nullopt;
    }
    return child;
}
Projection mixture(const Projection& a,const Projection& b,double q) {
    Projection result=a;
    for(unsigned s=0;s<15;++s) {
        for(auto& [key,p]:result.parts[s])p*=q;
        for(const auto& [key,p]:b.parts[s])result.parts[s][key]+=(1.-q)*p;
    }
    for(unsigned s=0;s<7;++s) {
        for(auto& [key,p]:result.stats[s])p*=q;
        for(const auto& [key,p]:b.stats[s])result.stats[s][key]+=(1.-q)*p;
    }
    for(const bool passive:{false,true}) {
        auto& out=passive?result.passive:result.active;
        const auto& other=passive?b.passive:b.active;
        out.known=out.known&&other.known;
        for(auto& [state,p]:out.states)p*=q;
        for(const auto& [state,p]:other.states)out.states[state]+=(1.-q)*p;
    }
    return result;
}
Projection source_envelope(const Projection& a,const Projection& b) {
    // An unknown future source role has no invented sex probability. Keep
    // only mass common to both conditional projections; the rest is unknown.
    Projection result=a;
    const auto common=[](auto& out,const auto& other) {
        for(auto it=out.begin();it!=out.end();) {
            const auto found=other.find(it->first);
            if(found==other.end())it=out.erase(it);
            else {it->second=std::min(it->second,found->second);++it;}
        }
    };
    for(unsigned s=0;s<15;++s)common(result.parts[s],b.parts[s]);
    for(unsigned s=0;s<7;++s)common(result.stats[s],b.stats[s]);
    for(const bool passive:{false,true}) {
        auto& out=passive?result.passive:result.active;const auto& other=passive?b.passive:b.active;
        out.known=out.known&&other.known;common(out.states,other.states);
    }
    return result;
}
Probability skill_match(const SkillPool& pool,const std::set<std::string>& targets) {
    if(targets.empty())return {1.,1.};
    if(!pool.known)return {0.,1.};
    double p=0.,known=0.;
    for(const auto& [state,mass]:pool.states) {
        known+=mass;
        if(std::includes(state.begin(),state.end(),targets.begin(),targets.end()))p+=mass;
    }
    return known_mass_bounds(p, known);
}
json describe(const Projection& child,const Profile& profile,bool all7) {
    std::vector<Probability> targets;
    double lower_progress=0.,upper_progress=0.;unsigned required=0;
    json slots=json::object();
    for(unsigned logical=0;logical<10;++logical) {
        double mass=0.,match=0.;json frequencies=json::object();
        for(const auto& [part,p]:child.parts[first_side[logical]]) {
            const auto id=std::string(slot_names[logical])+":"+std::to_string(part.id);
            frequencies[id]=frequencies.value(id,0.)+p;mass+=p;
            if(profile.allowed[logical].contains(id))match+=p;
        }
        const double unknown=clamp(1.-mass);
        slots[slot_names[logical]]={{"known_frequencies",frequencies},{"unknown_mass",unknown}};
        if(!profile.allowed[logical].empty()) {
            const Probability p{clamp(match),clamp(match+unknown)};
            slots[slot_names[logical]]["target_match"]=p.json();
            targets.push_back(p);lower_progress+=p.lower;upper_progress+=p.upper;++required;
        }
    }
    const auto body=intersection(targets);
    const auto active=skill_match(child.active,profile.skills),passive=skill_match(child.passive,profile.passives);
    const auto complete=intersection({body,active,passive});
    const unsigned components=required+!profile.skills.empty()+!profile.passives.empty();
    const double component_lower=lower_progress+(profile.skills.empty()?0.:active.lower)+(profile.passives.empty()?0.:passive.lower);
    const double component_upper=upper_progress+(profile.skills.empty()?0.:active.upper)+(profile.passives.empty()?0.:passive.upper);
    json result={{"logical_parts",slots},{"profile_body_probability_given_route_births",body.json()},
        {"active_targets_probability_given_route_births",active.json()},
        {"passive_targets_probability_given_route_births",passive.json()},
        {"complete_profile_probability_given_route_births",complete.json()},
        {"expected_target_slot_fraction",Probability{required?lower_progress/required:1.,required?upper_progress/required:1.}.json()},
        {"target_component_count",components},
        {"expected_target_component_fraction",Probability{components?component_lower/components:1.,components?component_upper/components:1.}.json()},
        {"retained_complete_profile_probability",Probability{0.,complete.upper}.json()},
        {"all7_probability_given_route_births",nullptr}};
    if(all7) {
        std::vector<Probability> stats;
        for(const auto& pool:child.stats) {
            double p=0.,known=0.;for(const auto& [value,mass]:pool){known+=mass;if(value>=7)p+=mass;}
            stats.push_back(known_mass_bounds(p, known));
        }
        result["all7_probability_given_route_births"]=intersection(stats).json();
    }
    return result;
}
}
json analyze_beta_backcrosses(const json& snapshot,const Policy& policy,const RuleSet& rules,const Catalog& catalog,const json& input) {
    const auto beta_sha=beta_executable_sha256(rules.game_build_id);
    if(beta_sha.empty()||snapshot.at("snapshot_kind")!="live_house"||snapshot.at("complete")!=true||
        snapshot.at("game_build_id")!=rules.game_build_id||snapshot.at("native_breeding_inputs").at("complete")!=true||
        snapshot.at("source").at("executable_sha256").get_ref<const std::string&>()!=beta_sha||
        rules.executable_sha256!=beta_sha||catalog.data().at("game_build_id")!=rules.game_build_id)
        throw std::runtime_error("Lookahead requires complete, exact beta native inputs, rules and catalog");
    const bool prefer_higher_stats = require_beta_enhancement_match(snapshot, rules);
    if(rules.birth_reset_probability!=.2||rules.parent_a_probability!=.5||rules.stat_delta_pool!=std::map<int,double>{{0,1.}})
        throw std::runtime_error("Lookahead requires native reset, parent and stat-delta rules");
    const RuleSet defaults;
    if(rules.active_attempt_base!=defaults.active_attempt_base||rules.active_attempt_slope!=defaults.active_attempt_slope||
        rules.passive_attempt_base!=defaults.passive_attempt_base||rules.passive_attempt_slope!=defaults.passive_attempt_slope||
        rules.active_capacity!=4||rules.passive_capacity!=2)
        throw std::runtime_error("Lookahead requires native skill rules from observed rooms");
    if(rules.disorder_inherit_attempt!=defaults.disorder_inherit_attempt||rules.disorder_floor!=defaults.disorder_floor||
        rules.disorder_coi_slope!=defaults.disorder_coi_slope||rules.disorder_offset!=defaults.disorder_offset)
        throw std::runtime_error("Lookahead requires native Disorder rules from observed rooms");
    for(unsigned s=0;s<10;++s)if(!rules.reset_pools[s].empty()||!rules.part_selection_weights[s].empty())
        throw std::runtime_error("Lookahead does not accept custom physical pools or weights");
    keys(input,{"schema_version","routes"});
    if(input.at("schema_version")!=1||!input.at("routes").is_array()||input.at("routes").empty()||input.at("routes").size()>16)
        throw std::runtime_error("Lookahead needs 1..16 explicit routes");
    const auto house=house_from_json(snapshot);
    const auto initial_active=beta_initial_active_distribution(snapshot);
    if(initial_active)for(const auto& [id,p]:*initial_active)if(!id.empty()) {
        const auto* definition=catalog.find("abilities",id);
        if(!definition||is_class(SkillState{id},false,catalog))
            throw std::runtime_error("Initial active pool differs from native non-class starter evidence");
    }
    if(!house.native_pedigree_verified||house.cats.size()>512||snapshot.at("rooms").size()>64)
        throw std::runtime_error("Lookahead requires verified native pedigree semantics and bounded population");
    Kinship supported(house.pedigree),native(house.pedigree,true);
    std::map<std::string,const json*> raw;
    for(const auto& cat:snapshot.at("cats"))if(cat.at("alive")==true&&!cat.value("stray",false))raw.emplace(cat.at("id"),&cat);
    std::map<std::string,BetaInheritance> environments;
    std::map<std::string,const json*> rooms;
    for(const auto& room:snapshot.at("rooms"))if(!environments.emplace(room.at("id"),beta_inheritance_from_json(room)).second)
        throw std::runtime_error("Duplicate lookahead room ID");
    for(auto& [id,environment]:environments) {
        environment.prefer_higher_stats=prefer_higher_stats;
        environment.enhancements=&rules;
    }
    for(const auto& room:snapshot.at("rooms"))rooms.emplace(room.at("id"),&room);
    std::map<std::string,Projection> real;
    const auto parent=[&](const std::string& id)->const Projection& {
        if(real.contains(id))return real.at(id);
        if(!raw.contains(id))throw std::runtime_error("Lookahead parent is not a living actual resident");
        const auto& cat=*raw.at(id);Projection result;std::set<unsigned> seen;
        const auto domain=std::find_if(house.cats.begin(),house.cats.end(),[&](const Cat& c){return c.id==id;});
        if(cat.value("native_no_breed",false)||!domain->fertility||*domain->fertility<=0.)
            throw std::runtime_error("Lookahead cannot presume birth from a currently nonproductive fixed parent");
        for(const auto& part:cat.at("physical_parts")) {
            const auto name=part.at("slot").get<std::string>();
            const auto i=std::find(physical_names.begin(),physical_names.end(),name);
            if(i==physical_names.end()||!seen.insert(static_cast<unsigned>(i-physical_names.begin())).second)
                throw std::runtime_error("Invalid lookahead physical slots");
            if(!part.at("native_definition_type").is_number_integer()||part.at("native_definition_type").get<std::int64_t>()<0||
                part.at("native_definition_type").get<std::uint64_t>()>UINT32_MAX)
                throw std::runtime_error("Invalid native part definition type");
            const auto index=static_cast<unsigned>(i-physical_names.begin());
            const auto raw_id=part.at("part_id").get<std::uint32_t>();
            const Part observed{raw_id,part.at("native_definition_type")!=0,part.at("birth_defect").get<bool>()};
            const auto expected=canonical_part(logical_slot[index],part.value("lookup_part_id",raw_id),catalog);
            if(observed.definition!=expected.definition||observed.defect!=expected.defect)
                throw std::runtime_error("Lookahead physical metadata differs from native resource evidence");
            result.parts[index][observed]=1.;
        }
        if(seen.size()!=15)throw std::runtime_error("Lookahead requires all 15 physical slots");
        const auto stats=cat.at("base_stats").get<std::array<int,7>>();
        for(unsigned i=0;i<7;++i)result.stats[i][stats[i]]=1.;
        result.active=real_skills(cat,false,catalog);result.passive=real_skills(cat,true,catalog);
        for(const auto& [other,unused]:raw) {
            const auto k=id==other?native.between(id,id):std::optional<double>(cat.at("native_pair_kinship").at(other).get<double>());
            if(!k||!std::isfinite(*k)||*k<0.||*k>1.)throw std::runtime_error("Invalid lookahead native kinship");
            result.native_kinship[other]=*k;result.supported_kinship[other]=supported.between(id,other);
        }
        return real.emplace(id,std::move(result)).first->second;
    };
    std::set<std::string> ids;json routes=json::array();
    for(const auto& route:input.at("routes")) {
        keys(route,{"id","profile_id","parent_a","parent_b","steps"});
        const auto id=route.at("id").get<std::string>();
        if(id.empty()||!ids.insert(id).second)throw std::runtime_error("Duplicate/empty lookahead route ID");
        const auto profile_id=route.at("profile_id").get<std::string>();
        const auto profile=std::find_if(policy.profiles.begin(),policy.profiles.end(),[&](const Profile& p){return p.id==profile_id;});
        if(profile==policy.profiles.end())throw std::runtime_error("Lookahead route has no target Profile");
        const auto a=route.at("parent_a").get<std::string>(),b=route.at("parent_b").get<std::string>();
        if(a==b)throw std::runtime_error("Lookahead initial parents must be distinct");
        auto current=parent(a);const auto& second=parent(b);
        for(const auto& [from,to]:{std::pair{a,b},std::pair{b,a}}) {
            const double score=raw.at(from)->at("compatibility").at(to).get<double>();
            if(!std::isfinite(score)||score<=0.)throw std::runtime_error("Initial lookahead pair has a nonpositive native directional score");
        }
        if(!route.at("steps").is_array()||route.at("steps").size()<2||route.at("steps").size()>3)
            throw std::runtime_error("Lookahead route must have 2..3 generations");
        std::set<std::string> participants{a,b};json generations=json::array();unsigned generation=0;
        for(const auto& step:route.at("steps")) {
            keys(step,generation==0?std::set<std::string>{"room_id"}:std::set<std::string>{"room_id","partner_id","intermediate_source"});
            const auto room=step.at("room_id").get<std::string>();
            if(!environments.contains(room))throw std::runtime_error("Lookahead room is not observed");
            if(beta_room_blocks_births(*rooms.at(room)))throw std::runtime_error("Lookahead room currently blocks births");
            const auto mate=generation==0?b:step.at("partner_id").get<std::string>();
            const auto& other=generation==0?second:parent(mate);participants.insert(mate);
            const auto coi=current.native_kinship.at(mate);
            const auto supported_coi=current.supported_kinship.at(mate);
            const auto& environment=environments.at(room);double maternal=0.;
            if(generation==0) {
                const auto sa=raw.at(a)->at("sex_code").get<unsigned>(),sb=raw.at(b)->at("sex_code").get<unsigned>();
                if(sa>2||sb>2)throw std::runtime_error("Unknown lookahead native sex code");
                if(!beta_room_allows_birth(sa,sb,rooms.at(room)->at("native_birth_rules").at("allow_gay_kittens").get<bool>()))
                    throw std::runtime_error("Initial same-sex route needs an observed productive room rule");
                maternal=sa==sb?.5:sa==2?1.:sb==2?0.:sa==1?1.:0.;
            } else {
                const auto source=step.at("intermediate_source").get<std::string>();
                if(source!="maternal"&&source!="paternal"&&source!="unknown")throw std::runtime_error("Lookahead intermediate_source must name a native source side or unknown");
                maternal=source=="unknown"?-1.:source=="maternal"?1.:0.;
            }
            if(maternal<0.)current=source_envelope(cross(current,other,environment,coi,catalog,initial_active),cross(other,current,environment,coi,catalog,initial_active));
            else if(maternal==1.)current=cross(current,other,environment,coi,catalog,initial_active);
            else if(maternal==0.)current=cross(other,current,environment,coi,catalog,initial_active);
            else current=mixture(cross(current,other,environment,coi,catalog,initial_active),cross(other,current,environment,coi,catalog,initial_active),maternal);
            auto report=describe(current,*profile,policy.all7);
            report["generation"]=++generation;report["room_id"]=room;report["actual_partner_id"]=mate;
            report["intermediate_maternal_source_probability_given_condition"]=maternal<0.?json(nullptr):json(maternal);
            report["native_offspring_coi"]=coi;report["pedigree_supported_offspring_coi"]=supported_coi?json(*supported_coi):json(nullptr);
            report["new_disorder_attempt_given_birth"]=beta_new_disorder_attempt(coi,environment);
            generations.push_back(std::move(report));
        }
        routes.push_back({{"id",id},{"profile_id",profile_id},{"actual_participants",participants},{"generations",generations},
            {"profile_definition",profile_to_json(*profile)},
            {"initial_parent_a",a},{"initial_parent_b",b},{"initial_room_id",route.at("steps")[0].at("room_id")},
            {"initial_native_source_order_fixed",raw.at(a)->at("sex_code")!=raw.at(b)->at("sex_code")}});
    }
    return {{"schema_version",1},{"model","beta bounded expected-genotype backcross routes"},{"routes",routes},
        {"save_id",snapshot.at("save_id")},{"day",snapshot.at("day")},{"game_build_id",snapshot.at("game_build_id")},
        {"executable_sha256",snapshot.at("source").at("executable_sha256")},
        {"source_state_version",snapshot.value("state_version",json(nullptr))},
        {"source_session_id",snapshot.at("source").value("session_id",json(nullptr))},
        {"calibrated",false},{"execution_eligible",false},{"advances_tasks",false},{"changes_search_objective",false},
        {"prefer_higher_stats",prefer_higher_stats},{"birth_enhancements",beta_enhancement_settings(rules)},
        {"assumptions",{"Every route generation is conditional on its birth and the specified native source side; future sex, fertility, mating, survival, age and room competition are not invented.",
            "This marginal projection is not conditioned on future native birth selection. Retained complete-profile lower bounds remain zero until joint multi-night selection is modeled.",
            "Unknown reset and COI physical effects remain unknown mass; joint Profile and all7 bounds use Frechet inequalities, not products of independent slot marginals.",
            "Only existing residents can be partners. No simulated child ID is inserted into actual tasks, pedigree or journals.",
            "Skill draws retain joint within-generation sets and duplicate consumption. An ordinary passive draw can replace a tier-two SkillShare copy.",
            "The observed initial Colorless active pool is held fixed over a route; missing pool evidence remains unknown mass when the first inheritance attempt fails.",
            "Unknown future native source roles use an envelope of both conditional projections, with no assumed sex probability. Target component progress averages required physical slots and required active/passive groups.",
            "Projected inherited indices use native constructor-enabled slots and catalog definitions; actual source bias uses exported definition presence. Inherited Disorder identity and long-term death risk are not projected."}}};
}
}
