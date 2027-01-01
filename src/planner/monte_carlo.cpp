#include "night_model.h"
#include "parallel_trials.h"
#include "autohouse/monte_carlo.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/beta_target.h"
#include "autohouse/breeding.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
using namespace night;
namespace {
constexpr std::array<const char*,7> final_metrics{"newborn_recovery_candidates","distinct_retained_profile_candidates",
    "retained_target_skill_candidates","retained_all7","negative_native_coi_risk","negative_new_disorder_attempt_risk","retained_policy_offspring"};
double probability(double value) {return std::clamp(value,0.,1.);}
struct Moments {
    double sum=0.,squares=0.;
    void add(double value){sum+=value;squares+=value*value;}
    json report(unsigned n,bool window=false) const {
        const double mean=sum/n;
        const double variance=n>1?std::max(0.,(squares-sum*sum/n)/(n-1)):0.;
        return {{"mean",mean},{window?"window_standard_deviation":"single_night_standard_deviation",std::sqrt(variance)},
            {"monte_carlo_standard_error",std::sqrt(variance/n)}};
    }
};
// Each block consumes independent whole-house nights. Keep simultaneous hits
// together instead of multiplying marginal skill and body probabilities.
struct CoverageWindow {
    unsigned days;
    std::vector<unsigned> lower,upper;
    std::vector<std::array<double,2>> counts;
    Moments low,high,all_low,all_high,route_hit;
    bool route=false;
    CoverageWindow(unsigned d,size_t goals):days(d),lower(goals),upper(goals){}
    void add(unsigned sample,const std::vector<unsigned>& lo,const std::vector<unsigned>& hi,
             bool all7,bool route_today) {
        for(size_t i=0;i<lo.size();++i) {lower[i]|=lo[i]>0;upper[i]|=hi[i]>0;}
        if(lower.size()>lo.size()&&all7) lower.back()=upper.back()=1;
        route|=route_today;
        if((sample+1)%days) return;
        const double a=std::accumulate(lower.begin(),lower.end(),0.);
        const double b=std::accumulate(upper.begin(),upper.end(),0.);
        counts.push_back({a,b});low.add(a);high.add(b);
        all_low.add(a==lower.size());all_high.add(b==upper.size());route_hit.add(route);
        std::fill(lower.begin(),lower.end(),0);std::fill(upper.begin(),upper.end(),0);route=false;
    }
    json report(bool has_routes) const {
        const auto n=static_cast<unsigned>(counts.size());
        json out={{"windows",n},{"goals",lower.size()},
            {"distinct_goals",{{"lower",low.report(n,true)},{"upper",high.report(n,true)}}},
            {"all_goals_present",{{"lower",all_low.report(n,true)},{"upper",all_high.report(n,true)}}}};
        if(has_routes)out["any_retained_route_intermediate"]=route_hit.report(n,true);
        return out;
    }
};
// Shared latent outcomes are coupled only within one CRN trial, with exactly
// the same parents, twin, birth room, kinship and profile evidence.
struct SharedOutcome {
    std::string child,room;
    double kinship;
    std::uint64_t definite=0,possible=0;
    bool operator==(const SharedOutcome&) const = default;
};
using OutcomeSet=std::vector<SharedOutcome>;
unsigned recovery_candidates(const std::vector<const Child*>& children,const std::vector<unsigned>& gaps,bool upper) {
    std::vector<std::vector<unsigned>> assigned(gaps.size());
    std::function<bool(unsigned,std::vector<bool>&)> augment=[&](unsigned child,std::vector<bool>& visited) {
        const auto& eligible=upper?children[child]->upper:children[child]->lower;
        for(unsigned profile=0;profile<gaps.size();++profile) {
            if(visited[profile]||!gaps[profile]||!eligible[profile])continue;
            visited[profile]=true;
            if(assigned[profile].size()<gaps[profile]){assigned[profile].push_back(child);return true;}
            for(auto& prior:assigned[profile])if(augment(prior,visited)){prior=child;return true;}
        }
        return false;
    };
    unsigned count=0;
    for(unsigned child=0;child<children.size();++child){std::vector<bool> visited(gaps.size());if(augment(child,visited))++count;}
    return count;
}
std::vector<unsigned> recovery_gaps_for(const json& assets) {
    std::vector<unsigned> gaps;
    for (const auto& profile : assets.at("profiles")) {
        gaps.push_back(std::max({profile.at("carrier_deficit").get<unsigned>(),
            profile.at("breeder_deficit").get<unsigned>(), profile.at("young_deficit").get<unsigned>()}));
    }
    return gaps;
}
std::pair<std::set<std::string>, std::set<std::string>> target_skills(const Policy& policy) {
    auto active = policy.valuable_skills;
    auto passive = policy.valuable_passives;
    for (const auto& profile : policy.profiles) {
        active.insert(profile.skills.begin(), profile.skills.end());
        passive.insert(profile.passives.begin(), profile.passives.end());
    }
    return {std::move(active), std::move(passive)};
}
std::vector<std::string> skills(const json& c,bool passive) {
    std::vector<std::string> ids;
    for(const auto& v:c.at(passive?"passive_slots":"active_skill_slots"))
        ids.push_back(v.is_string()?v.get<std::string>():v.at("id").get<std::string>());
    return ids;
}
std::string choose(const std::map<std::string,double>& distribution,double u) {
    double sum=0.;
    for(const auto& [id,p]:distribution) {sum+=p;if(u<sum) return id;}
    if(std::abs(sum-1.)>1e-9) throw std::runtime_error("Invalid MC discrete distribution");
    return distribution.rbegin()->first;
}
struct SkillDraw {std::set<std::string> ids;bool unknown_starter=false;};
SkillDraw draw_skills(const Resident& mom,const Resident& dad,const BetaInheritance& e,
    bool passive,const std::function<double(const std::string&)>& random,
    const std::optional<std::map<std::string,double>>& initial_active) {
    const auto pool=beta_skill_draw(skills(*mom.raw,passive),skills(*dad.raw,passive),
        mom.raw->at(passive?"native_has_class_passive":"native_has_class_active").get<bool>(),
        dad.raw->at(passive?"native_has_class_passive":"native_has_class_active").get<bool>(),e,passive);
    SkillDraw result;
    if (passive) {
        // AD400 visits the maternal slots first, then the paternal slots.
        const auto& forced = dad.forced_passive.empty() ? mom.forced_passive : dad.forced_passive;
        if (!forced.empty()) result.ids.insert(forced);
    }
    for(unsigned i=0;i<(passive?1u:2u);++i) {
        const std::string key=(passive?"passive:":"active:")+std::to_string(i);
        if(random(key+":attempt")<probability(e.parameters[passive?2:i])) {
            const auto id=choose(pool,random(key+":donor"));
            if(!id.empty()) {
                if (passive) result.ids.clear();
                result.ids.insert(id);
            }
        } else if(!passive&&i==0) {
            if(initial_active) {
                const auto id=choose(*initial_active,random("active:starter"));
                if(!id.empty())result.ids.insert(id);
            } else result.unknown_starter=true;
        }
    }
    return result;
}
std::optional<PartDistribution> physical_distribution(const Resident& mom,const Resident& dad,
    unsigned slot,double coi,const BetaInheritance& environment) {
    static const std::array<std::vector<std::string>,10> physical{{{"head"},{"body"},{"tail"},{"mouth"},{"fur"},
        {"arm_left","arm_right"},{"leg_left","leg_right"},{"eye_left","eye_right"},
        {"brow_left","brow_right"},{"ear_left","ear_right"}}};
    const auto find=[](const json& parts,const std::string& name)->const json* {
        for(const auto& part:parts)if(part.at("slot")==name)return &part;
        return nullptr;
    };
    PartDistribution pool;
    for(const auto& name:physical.at(slot)) {
        const auto* m=find(mom.raw->at("physical_parts"),name);
        const auto* d=find(dad.raw->at("physical_parts"),name);
        if(!m||!d)return std::nullopt;
        const bool biased=environment.parameters[15]!=0.||2.*coi+environment.parameters[16]!=0.;
        if(biased&&(!m->contains("native_definition_type")||!d->contains("native_definition_type")))return std::nullopt;
        const double q=biased?beta_part_maternal_probability(m->at("native_definition_type")!=0,m->at("birth_defect"),
            d->at("native_definition_type")!=0,d->at("birth_defect"),coi,environment):.5;
        const auto id=[&](const json& part){return std::string(slot_names[slot])+":"+std::to_string(part.at("part_id").get<unsigned>());};
        // Each raw side is inherited separately, then AD400 copies a fair
        // random child's side to both sides. The exact marginal is the
        // equally weighted mixture of the two conditional side draws.
        const double side=1./physical.at(slot).size();
        pool[id(*m)]+=side*q;pool[id(*d)]+=side*(1.-q);
    }
    return pool;
}
Child child(const Resident& a,const Resident& b,const Room& room,const Match& pair,unsigned twin,
    double coi,unsigned sample,unsigned seed,const Policy& policy,bool descendants) {
    // AD400: if input A is actual male, input B supplies the maternal side;
    // otherwise input A does. These names describe native source ordering.
    const auto random=[&](const std::string& key){return stable_event_uniform(seed,sample,pair.event,twin,key);};
    // 1F32A7 randomizes the event's parent order before the two sex-based
    // swaps at 1F32E7/1F32F6. The order is shared by both twins. AD400 then
    // assigns maternal/paternal weights from the first input's actual sex.
    const Resident* first=a.cat->id<b.cat->id?&a:&b;
    const Resident* second=a.cat->id<b.cat->id?&b:&a;
    if(stable_event_uniform(seed,sample,pair.event,0,"parent_order")<.5)std::swap(first,second);
    if(first->cat->sex_code==1)std::swap(first,second);
    if(second->cat->sex_code==0)std::swap(first,second);
    const auto& mom=first->cat->sex_code==0?*second:*first;
    const auto& dad=first->cat->sex_code==0?*first:*second;
    Child result;
    result.native_coi=coi;
    result.disorder_attempt=beta_new_disorder_attempt(coi,room.inheritance);
    result.candidate.id=pair.event+":"+std::to_string(twin);
    result.candidate.event_id=pair.event;result.candidate.room_id=room.selection.id;
    result.all7=true;
    for(unsigned i=0;i<7;++i) {
        if(!mom.cat->base_stats[i]||!dad.cat->base_stats[i]) throw std::runtime_error("MC needs known native base stats");
        const int m=*mom.cat->base_stats[i],d=*dad.cat->base_stats[i];
        const double q=beta_stat_maternal_probability(m,d,room.inheritance);
        const int value=random("stat:"+std::to_string(i))<q?m:d;
        result.candidate.base_stats[i]=value;result.all7=result.all7&&value>=7;
    }
    const auto active=draw_skills(mom,dad,room.inheritance,false,random,room.initial_active);
    const auto passive=draw_skills(mom,dad,room.inheritance,true,random,room.initial_active);
    if(descendants) {result.active=active.ids;result.passive=passive.ids;}
    // Unknown reset pools and physical-defect overwrites are bounded as
    // unknown traits. They never become invented IDs or favorable draws.
    const int reset=random("birth_reset")<.2?static_cast<int>(random("reset_group")*11.):-1;
    const bool physical_override=coi>=.05&&random("coi_physical")<probability(2.*coi);
    std::array<std::set<std::string>,10> possible;
    std::array<bool,10> unknown{};
    for(unsigned slot=0;slot<10;++slot) {
        // Native reset order: fur,palette,body,head,tail,legs,arms,ears,eyes,brows,mouth.
        constexpr std::array<int,10> reset_group{3,2,4,10,0,6,5,8,9,7};
        if(physical_override||reset==reset_group[slot]) {
            unknown[slot]=true;
            if(descendants)result.unresolved[slot]=true;
            continue;
        }
        const auto pool=physical_distribution(mom,dad,slot,coi,room.inheritance);
        if(!pool) {
            std::optional<std::string> known;
            if(descendants&&(mom.cat->parts[slot].empty()!=dad.cat->parts[slot].empty()))
                known=certain_part(mom,dad,slot,coi,room.inheritance,
                    random("part_side:"+std::to_string(slot)),random("part_source:"+std::to_string(slot)));
            if(known) {
                possible[slot].insert(*known);
                ++result.resolved_from_one_parent;
            } else for(const auto* parent:{mom.cat,dad.cat}) {
                double mass=0.;
                for(const auto& [id,p]:parent->parts[slot]) {mass+=p;if(p>0.)possible[slot].insert(id);}
                if(std::abs(mass-1.)>1e-9)unknown[slot]=true;
            }
        } else {
            double mass=0.;for(const auto& [id,p]:*pool)mass+=p;
            if(std::abs(mass-1.)<1e-9) possible[slot].insert(choose(*pool,random("part:"+std::to_string(slot))));
            else unknown[slot]=true;
        }
        unknown[slot]=unknown[slot]||possible[slot].empty();
        const auto* enhancements=room.inheritance.enhancements;
        if (enhancements && enhancements->protect_parental_target_mutations && !unknown[slot]) {
            const auto donors=beta_parental_mutation_ids(mom.raw->at("physical_parts"),dad.raw->at("physical_parts"),
                slot,enhancements->target_mutation_ids[slot]);
            if (!donors.empty()) {
                const auto prefix=std::string(slot_names[slot])+":";
                std::set<std::string> protected_outcomes;
                for (const auto& original : possible[slot]) {
                    if (mom.cat->defect_parts[slot].contains(original) || dad.cat->defect_parts[slot].contains(original)) {
                        protected_outcomes.insert(original);
                        continue;
                    }
                    const auto selected=beta_protected_mutation_id(donors,{static_cast<std::uint32_t>(std::stoul(original.substr(prefix.size())))});
                    protected_outcomes.insert(prefix+std::to_string(selected));
                }
                possible[slot]=std::move(protected_outcomes);
            }
        }
        if(descendants) {
            result.unresolved[slot]=unknown[slot]||possible[slot].size()!=1;
            if(!result.unresolved[slot])result.inherited[slot]=*possible[slot].begin();
        }
    }
    for(const auto& profile:policy.profiles) {
        bool lower=true,upper=true;
        for(unsigned slot=0;slot<10;++slot) if(!profile.allowed[slot].empty()) {
            if(unknown[slot]) {lower=false;continue;}
            bool any=false,all=true;
            for(const auto& id:possible[slot]) {const bool match=profile.allowed[slot].contains(id);any=any||match;all=all&&match;}
            lower=lower&&all;upper=upper&&any;
        }
        unsigned missing_active=0;
        for(const auto& id:profile.skills)if(!active.ids.contains(id))++missing_active;
        lower=lower&&missing_active==0;
        // BBFB0 supplies one initial Colorless ability. ADD24 clears it only
        // when the first inheritance attempt succeeds. Until the unlocked
        // native starter pool is observed, it can fill at most one missing ID.
        upper=upper&&(missing_active==0||(active.unknown_starter&&missing_active==1));
        const bool passive_matches=std::includes(passive.ids.begin(),passive.ids.end(),
            profile.passives.begin(),profile.passives.end());
        lower=lower&&passive_matches;upper=upper&&passive_matches;
        result.lower.push_back(lower);result.upper.push_back(upper);
    }
    const auto [active_targets, passive_targets] = target_skills(policy);
    for(const auto& id:active_targets) {
        result.skill_donor_lower=result.skill_donor_lower||active.ids.contains(id);
        result.skill_donor_upper=result.skill_donor_upper||active.ids.contains(id)||active.unknown_starter;
    }
    for(const auto& id:passive_targets) {
        result.skill_donor_lower=result.skill_donor_lower||passive.ids.contains(id);
        result.skill_donor_upper=result.skill_donor_upper||passive.ids.contains(id);
    }
    return result;
}
}
namespace night {
std::optional<std::string> certain_part(const Resident& mom,const Resident& dad,unsigned slot,
    double coi,const BetaInheritance& environment,double side_draw,double source_draw) {
    if(slot>=10||!(side_draw>=0.&&side_draw<1.&&source_draw>=0.&&source_draw<1.))
        throw std::runtime_error("Invalid one-parent part draw");
    const auto* options=environment.enhancements;
    if(options&&options->protect_parental_target_mutations&&!options->target_mutation_ids[slot].empty())
        return std::nullopt;
    const bool maternal=dad.cat->parts[slot].empty();
    const auto& known=maternal?mom:dad;
    const auto& other=maternal?dad:mom;
    if(!other.cat->id.starts_with("sim/")||!other.cat->parts[slot].empty()||known.cat->parts[slot].empty())
        return std::nullopt;
    const auto side=beta_physical_slots[beta_first_side[slot]+(beta_bilateral_slot(slot)&&side_draw>=.5)];
    for(const auto& part:known.raw->at("physical_parts"))if(part.at("slot")==side) {
        if(!part.contains("native_definition_type")||!part.at("birth_defect").is_boolean())return std::nullopt;
        const bool definition=part.at("native_definition_type")!=0;
        const bool defect=part.at("birth_defect");
        // Absent definition, normal definition, or birth defect. Treat the
        // unknown side as adversarial instead of sampling a made-up trait.
        for(unsigned state=0;state<3;++state) {
            const double q=maternal?
                beta_part_maternal_probability(definition,defect,state!=0,state==2,coi,environment):
                beta_part_maternal_probability(state!=0,state==2,definition,defect,coi,environment);
            if((source_draw<q)!=maternal)return std::nullopt;
        }
        const auto id=std::string(slot_names[slot])+":"+std::to_string(part.at("part_id").get<unsigned>());
        if(known.cat->parts[slot].contains(id)&&known.cat->parts[slot].at(id)>0.)return id;
        return std::nullopt;
    }
    return std::nullopt;
}
std::map<std::string,Room> read_rooms(const json& snapshot,const RuleSet& rules) {
    const bool two_pass=uses_two_pass_selection(rules.game_build_id);
    const bool prefer_higher_stats=require_beta_enhancement_match(snapshot,rules);
    const auto initial_active=beta_initial_active_distribution(snapshot);
    std::map<std::string,Room> rooms;
    for(const auto& r:snapshot.at("rooms")) {
        const auto& birth=r.at("native_birth_rules");
        if(birth.at("kinship_aversion_effect_enum")!=0x27) throw std::runtime_error("MC rejects legacy aversion enum");
        Room room;
        if(rules.game_build_id==beta_build_27561992) {
            room.house_type=snapshot.at("house_type").get<std::string>();
            kitten_limit_27561992(room.house_type,0,0);
        }
        room.selection.id=r.at("id").get<std::string>();room.selection.evidence="build-bound native room readout";
        room.selection.exemption=birth.at("remove_kitten_limit").get<bool>()?"exempt":"limited";
        room.observed_population=r.at("resident_count").get<unsigned>();
        if(birth.contains("comfort_multiplier_for_population")&&birth.at("comfort_effect_enum")!=0x1c)
            throw std::runtime_error("MC rejects an unknown population Comfort effect enum");
        room.comfort=birth.value("comfort_multiplier_for_population",birth.at("comfort_multiplier").get<double>());room.aversion=birth.at("kinship_aversion").get<double>();
        if ((two_pass||rules.game_build_id==beta_build_27561992) && !birth.contains("breed_suppression") && !r.contains("effects"))
            throw std::runtime_error("New beta MC needs native BreedSuppression evidence for every room");
        room.prevent=beta_room_blocks_births(r);room.allow_same_sex=birth.at("allow_gay_kittens").get<bool>();
        room.inheritance=beta_inheritance_from_json(r);
        room.inheritance.prefer_higher_stats=prefer_higher_stats;
        room.inheritance.enhancements=&rules;
        room.initial_active=initial_active;
        if(!std::isfinite(room.comfort)||!std::isfinite(room.aversion)||!rooms.emplace(room.selection.id,room).second)
            throw std::runtime_error("Invalid/duplicate MC room");
    }
    return rooms;
}
std::map<std::string,Competition> prepare(const std::map<std::string,Room>& rooms,
    const std::map<std::string,std::vector<Resident>>& occupants) {
    std::map<std::string,Competition> competitions;
    for(const auto& [room_id,population]:occupants) {
        const auto& room=rooms.at(room_id);
        const auto penalty=[](unsigned n){return n>4?n-4:0u;};
        const double comfort=room.comfort+.1*(static_cast<double>(penalty(room.observed_population))-penalty(static_cast<unsigned>(population.size())));
        Competition c;c.population=population;c.comfort_factor=std::sqrt(std::max(0.,comfort));
        c.scores.resize(population.size(),std::vector<double>(population.size()));
        for(unsigned a=0;a<population.size();++a)for(unsigned b=0;b<population.size();++b) {
            const auto& x=*population[a].cat;const auto& y=*population[b].cat;
            if(a==b||x.alive!=true||y.alive!=true||!population[a].mature||!population[b].mature)continue;
            if(!x.compatibility.contains(y.id))throw std::runtime_error("Missing beta MC directional score");
            const double kin=population[a].raw->at("native_pair_kinship").at(y.id).get<double>();
            if(!std::isfinite(kin)||kin<0.||kin>1.)throw std::runtime_error("Invalid native MC kinship");
            const double aversion=probability(1.-probability((kin-.03)*10.526315789473685)*room.aversion);
            const double score=x.compatibility.at(y.id)*aversion;
            if(!std::isfinite(score)||score<0.)throw std::runtime_error("Negative/nonfinite native MC choice weight is unsupported");
            c.scores[a][b]=score;
        }
        competitions.emplace(room_id,std::move(c));
    }
    return competitions;
}
Night simulate(const std::map<std::string,Room>& rooms,const std::map<std::string,Competition>& competitions,
    const std::vector<PlanningRoom>& selection_rooms,const RuleSet& rules,const Policy& policy,const json& assets,
    unsigned sample,unsigned seed,bool descendants) {
    Night result;
    auto& [children,selected,generated_count,event_count,twin_count,total_events,total_twins]=result;
    const bool two_pass=uses_two_pass_selection(rules.game_build_id);
    for(const auto& [room_id,competition]:competitions) {
        const auto& room=rooms.at(room_id);if(room.prevent)continue;
        const auto& population=competition.population;
        std::vector<unsigned> order(population.size());std::iota(order.begin(),order.end(),0u);
        std::sort(order.begin(),order.end(),[&](unsigned a,unsigned b) {
            const auto key=[&](unsigned i){return stable_event_uniform(seed,sample,population[i].cat->id,0,"initiator_order");};
            return key(a)==key(b)?population[a].cat->id<population[b].cat->id:key(a)<key(b);
        });
        std::set<unsigned> used;
        for(const unsigned initiator:order) {
            if(used.contains(initiator)||population[initiator].cat->alive!=true)continue;
            // 1FAFC0 chooses by the initiator's D7600 score, then
            // 1F30E5/1F3116 test both directions. Exponential races
            // implement the same weighted categorical distribution
            // while keeping individual choices coupled across layouts.
            unsigned chosen=static_cast<unsigned>(population.size());double best=INFINITY;
            for(unsigned target=0;target<population.size();++target) {
                if(used.contains(target)||competition.scores[initiator][target]<=0.)continue;
                const auto key=json::array({population[initiator].cat->id,population[target].cat->id}).dump();
                const double rank=-std::log(stable_event_uniform(seed,sample,key,0,"partner_choice"))/competition.scores[initiator][target];
                if(rank<best){best=rank;chosen=target;}
            }
            if(chosen==population.size())continue;
            const auto& a=population[initiator];const auto& b=population[chosen];
            const auto directed=json::array({a.cat->id,b.cat->id}).dump();
            const double weight=probability(competition.scores[initiator][chosen]*competition.comfort_factor)*
                probability(competition.scores[chosen][initiator]*competition.comfort_factor);
            if(stable_event_uniform(seed,sample,directed,0,"acceptance")>=weight)continue;
            used.insert(initiator);used.insert(chosen);
            // Accepted infertile or nonproductive same-sex events
            // still occupy competitors; failed attempts do not.
            if(!beta_room_allows_birth(*a.cat->sex_code,*b.cat->sex_code,room.allow_same_sex))continue;
            const auto event=a.cat->id<b.cat->id?json::array({a.cat->id,b.cat->id}).dump():json::array({b.cat->id,a.cat->id}).dump();
            const Match edge{initiator,chosen,event,weight};
            const double fertility=*a.cat->fertility**b.cat->fertility;
            const double coi=a.raw->at("native_pair_kinship").at(b.cat->id).get<double>();
            const auto before=children.size();
            for(unsigned twin=0;twin<2;++twin)if(stable_event_uniform(seed,sample,edge.event,twin,"fertility")<probability(fertility-twin)) {
                auto newborn=child(a,b,room,edge,twin,coi,sample,seed,policy,descendants);
                newborn.in_policy=breeding_pair_in_policy(*a.cat,*b.cat,policy,assets);
                children.push_back(std::move(newborn));
            }
            const auto born=static_cast<unsigned>(children.size()-before);
            generated_count[room_id]+=born;
            event_count[room_id]+=born>0;total_events+=born>0;
            twin_count[room_id]+=born==2;total_twins+=born==2;
        }
    }
    std::vector<BirthCandidate> candidates;std::vector<std::string> shuffled;
    for(const auto& c:children) {
        candidates.push_back(c.candidate);
        candidates.back().native_inbreeding_coefficient=c.native_coi;
        shuffled.push_back(c.candidate.id);
    }
    const auto shuffle_for = [&](std::vector<std::string>& ids, const char* channel) {
        std::sort(ids.begin(),ids.end(),[&](const auto& a,const auto& b){
            const auto ka=stable_event_uniform(seed,sample,a,0,channel),kb=stable_event_uniform(seed,sample,b,0,channel);
            return ka==kb?a<b:ka<kb;
        });
    };
    shuffle_for(shuffled, "tie_shuffle");
    if(rules.game_build_id==beta_build_27561992) {
        unsigned residents=0;
        for(const auto& [id,group]:competitions)residents+=static_cast<unsigned>(group.population.size());
        selected=select_births_27561992(candidates,selection_rooms,rules,shuffled,rooms.begin()->second.house_type,residents);
    } else if (two_pass) {
        auto coi_shuffled = shuffled;
        shuffle_for(coi_shuffled, "birth_coi_tie_shuffle");
        selected = select_births_27215874(candidates,selection_rooms,rules,shuffled,coi_shuffled,
            BirthCoiOrder::simulated_complete_sample);
    } else {
        selected = select_births_27136843(candidates,selection_rooms,rules,shuffled);
    }
    if(!selected.known)throw std::runtime_error("MC selection unexpectedly unknown");
    return result;
}
}
json measure_beta_retained_sample(const House& house, const Policy& policy, const json& candidates,
    const std::vector<std::string>& retained_ids) {
    const auto assets = analyze_assets(house, policy);
    const auto gaps = recovery_gaps_for(assets);
    const auto [active_targets, passive_targets] = target_skills(policy);
    json demands = json::object(), genes = json::array();
    for (std::size_t i = 0; i < policy.profiles.size(); ++i)
        demands[policy.profiles[i].id] = gaps[i];
    std::map<std::string, const Cat*> residents;
    for (const auto& cat : house.cats) residents.emplace(cat.id, &cat);
    std::map<std::string, const json*> by_id;
    for (const auto& row : candidates) by_id.emplace(row.at("id").get<std::string>(), &row);
    for (const auto& id : retained_ids) {
        const auto& row = *by_id.at(id);
        if (!row.contains("parents") || !row.at("parents").is_object() || !row.contains("native_genetic_output"))
            return nullptr;
        const auto& parents = row.at("parents");
        if (!parents.contains("parent_a") || !parents.at("parent_a").is_string() ||
            !parents.contains("parent_b") || !parents.at("parent_b").is_string()) return nullptr;
        const auto& output = row.at("native_genetic_output");
        if (!output.contains("physical_parts") || !output.contains("active_skill_slots") ||
            !output.contains("passive_slots") || !output.contains("native_inbreeding_coefficient") ||
            !output.at("native_inbreeding_coefficient").is_number()) return nullptr;
        genes.push_back(output);
        genes.back()["id"] = id;
        genes.back()["base_stats"] = row.at("base_stats");
    }
    const auto newborns = house_from_json({{"day", house.day}, {"cats", genes}});
    std::vector<Child> scored;
    scored.reserve(newborns.cats.size());
    std::vector<const Child*> included;
    json profiles=json::object(),policy_ids=json::array(),perfect_ids=json::array();
    for(const auto& goal:policy.profiles)
        profiles[goal.id]={{"lower",json::array()},{"upper",json::array()}};
    unsigned distinct_lower = 0, distinct_upper = 0, donors = 0, all7 = 0;
    double coi = 0.;
    for (std::size_t i = 0; i < newborns.cats.size(); ++i) {
        const auto& cat = newborns.cats[i];
        const auto& row = *by_id.at(cat.id);
        const auto& parents = row.at("parents");
        const auto a = residents.find(parents.at("parent_a").get<std::string>());
        const auto b = residents.find(parents.at("parent_b").get<std::string>());
        if (a == residents.end() || b == residents.end() || a == b) return nullptr;
        if (!breeding_pair_in_policy(*a->second, *b->second, policy, assets)) continue;
        policy_ids.push_back(cat.id);
        if (!cat.skills_known || !cat.passives_known || cat.physical_parts.size() != 15) return nullptr;
        const double native_coi = genes[i].at("native_inbreeding_coefficient").get<double>();
        if (!std::isfinite(native_coi) || native_coi < 0. || native_coi > 1.) return nullptr;
        coi += native_coi;
        auto& child = scored.emplace_back();
        for (const auto& profile : policy.profiles) {
            const auto match = match_profile(cat, profile);
            child.lower.push_back(match.stable_combination && match.skills_match);
            child.upper.push_back(match.carries_combination && match.skills_match);
            if(child.lower.back())profiles[profile.id]["lower"].push_back(cat.id);
            if(child.upper.back())profiles[profile.id]["upper"].push_back(cat.id);
        }
        distinct_lower += std::ranges::count(child.lower, true) > 0;
        distinct_upper += std::ranges::count(child.upper, true) > 0;
        donors += std::ranges::any_of(cat.skills, [&](const auto& id) { return active_targets.contains(id); }) ||
            std::ranges::any_of(cat.passives, [&](const auto& id) { return passive_targets.contains(id); });
        if(std::ranges::all_of(cat.base_stats, [](const auto& stat) { return stat && *stat >= 7; })){
            ++all7;
            if(policy.all7)perfect_ids.push_back(cat.id);
        }
        included.push_back(&child);
    }
    const auto interval = [](double lower, double upper) -> json { return {{"lower", lower}, {"upper", upper}}; };
    const auto risk = included.empty() ? -1. : -coi / included.size();
    json metrics = {
        {"newborn_recovery_candidates", interval(recovery_candidates(included, gaps, false), recovery_candidates(included, gaps, true))},
        {"distinct_retained_profile_candidates", interval(distinct_lower, distinct_upper)},
        {"retained_target_skill_candidates", interval(donors, donors)},
        {"negative_native_coi_risk", interval(risk, risk)},
        {"retained_policy_offspring", interval(static_cast<double>(included.size()), static_cast<double>(included.size()))}};
    if (policy.all7) metrics["retained_all7"] = interval(all7, all7);
    return {{"retained_ids", retained_ids}, {"recovery_candidate_slots", demands}, {"metrics", metrics},
            {"policy_ids",policy_ids},{"all7_ids",policy.all7?perfect_ids:json(nullptr)},{"profile_ids",profiles}};
}

void finalize_beta_room_plan(json& report,const json& comparison,bool all7) {
    if(report.at("status")!="offline_feasible"||comparison.at("schema_version")!=1||
        comparison.at("model")!="beta_joint_scenario_v1")throw std::runtime_error("Final selection needs a feasible beta joint MC report");
    std::vector<const char*> priorities(final_metrics.begin(),final_metrics.end());
    if(comparison.contains("conditional_backcross_routes"))priorities.insert(priorities.begin()+3,"conditional_backcross_target_progress");
    const double move_cost=comparison.value("move_cost",0.);
    if(comparison.contains("coverage_days")) priorities.insert(priorities.begin()+1,"window_goal_coverage");
    std::vector<std::string> available;json excluded=json::array(),decisions=json::array();
    for(auto it=comparison.at("layouts").begin();it!=comparison.at("layouts").end();++it) {
        if(!report.contains(it.key())||report.at(it.key()).at("feasible")!=true)
            throw std::runtime_error("MC final candidate lacks hard feasibility");
        const auto& preview=report.at(it.key()).at("action_preview");
        if(preview.at("sequence_feasible")!=true||!preview.at("blocked_moves").empty())excluded.push_back(it.key());
        else available.push_back(it.key());
    }
    const auto moves=[&](const std::string& name){return report.at(name).at("moves").get<unsigned>();};
    std::sort(available.begin(),available.end(),[&](const auto& a,const auto& b){
        if(moves(a)!=moves(b))return moves(a)<moves(b);
        if((a=="original")!=(b=="original"))return a=="original";
        return a<b;
    });
    std::string selected=available.empty()?"":available.front();
    for(unsigned index=1;index<available.size();++index) {
        const auto candidate=available[index];const json* paired=nullptr;bool reverse=false;
        for(const auto& pair:comparison.at("paired_differences")) {
            if(pair.at("first")==selected&&pair.at("second")==candidate){paired=&pair;break;}
            if(pair.at("second")==selected&&pair.at("first")==candidate){paired=&pair;reverse=true;break;}
        }
        if(!paired)throw std::runtime_error("Final candidate lacks paired CRN statistics");
        bool improve=false;std::string reason="indistinguishable; kept fewer moves";json evidence=json::array();
        for(const auto* metric:priorities) {
            if(std::string(metric)=="retained_all7"&&!all7)continue;
            const auto& bounds=paired->at("second_minus_first_final_metrics").at(metric);
            const auto& low=bounds.at(reverse?"upper":"lower");const auto& high=bounds.at(reverse?"lower":"upper");
            const double sign=reverse?-1.:1.;
            const double lower=sign*low.at("mean").get<double>()-2.*low.at("monte_carlo_standard_error").get<double>();
            const double upper=sign*high.at("mean").get<double>()+2.*high.at("monte_carlo_standard_error").get<double>();
            if(!std::isfinite(lower)||!std::isfinite(upper)||lower>upper+1e-9)
                throw std::runtime_error("Invalid paired final-candidate bounds");
            evidence.push_back({{"metric",metric},{"difference_lower_with_sampling_margin",lower},
                {"difference_upper_with_sampling_margin",upper}});
            if(std::string_view(metric)=="window_goal_coverage") {
                const double threshold=move_cost*(double(moves(candidate))-moves(selected));
                evidence.back()["additional_move_cost"]=threshold;
                if(lower>threshold+1e-9){improve=true;reason="coverage gain exceeds incremental move cost";break;}
                if(threshold>0.||lower< -1e-9||upper>1e-9){reason="insufficient coverage gain after move cost";break;}
                continue;
            }
            if(lower>1e-9){improve=true;reason="higher-priority retained metric improves";break;}
            if(upper< -1e-9){reason="higher-priority retained metric worsens";break;}
            if(lower< -1e-9||upper>1e-9){reason="higher-priority model or sampling uncertainty; kept fewer moves";break;}
        }
        decisions.push_back({{"incumbent",selected},{"candidate",candidate},{"accepted",improve},{"reason",reason},{"evidence",evidence}});
        if(improve)selected=candidate;
    }
    report["final_selection"]={{"method","lexicographic joint retained MC with CRN bounds"},
        {"selected_layout",selected.empty()?json(nullptr):json(selected)},{"excluded_blocked_previews",excluded},{"decisions",decisions},
        {"sampling_margin_standard_errors",2.},{"execution_eligible",false},{"calibrated",false},
        {"changes_final_candidate",true},{"search_still_uses_proxy",true},
        {"priority_metrics",priorities},{"all7_preference_enabled",all7},
        {"limitations",{"Two standard errors are a sampling margin, not a guarantee of model accuracy or simultaneous confidence.",
            "Replacement candidates do not fulfill actual mature-breeder quotas or advance tasks.",
            "When supplied, conditional route progress counts only retained first intermediates, and still assumes the route's future births, survival and source conditions. It is not a realized multi-night graduate forecast.",
            "This offline selection cannot authorize native daily execution."}}};
    if(!selected.empty()) {
        report["action_preview"]=report.at(selected).at("action_preview");
        report["action_preview"]["selected_layout"]=selected;
        report["final_assignment"]=report.at(selected).at("assignment");
        report["birth_selection_status"]="beta_native_joint_retained_scenario";
        report["model_status"]="beta_joint_mc_final_candidate_uncalibrated";
    }
}
double stable_event_uniform(unsigned seed,unsigned sample,const std::string& event,unsigned child,const std::string& channel) {
    // Versioned FNV-1a field hashing + SplitMix64. No std::hash or traversal
    // index: the same biological event keeps its draws across layouts.
    std::uint64_t value=14695981039346656037ull;
    const auto field=[&](const std::string& input) {
        const auto size=static_cast<std::uint64_t>(input.size());
        for(unsigned i=0;i<8;++i) {value^=(size>>(8*i))&255;value*=1099511628211ull;}
        for(const unsigned char c:input) {value^=c;value*=1099511628211ull;}
    };
    field("AutoHouse-CRN-v1");field(std::to_string(seed));field(std::to_string(sample));field(event);field(std::to_string(child));field(channel);
    value+=0x9e3779b97f4a7c15ull;value=(value^(value>>30))*0xbf58476d1ce4e5b9ull;
    value=(value^(value>>27))*0x94d049bb133111ebull;value^=value>>31;
    return (static_cast<double>(value>>12)+.5)/4503599627370496.;
}
json compare_beta_layouts(const json& snapshot,const Policy& policy,const RuleSet& rules,const json& layouts,unsigned samples,unsigned seed,
    const json* conditional_routes,CoverageOptions coverage,const json* projected_rooms) {
    if(projected_rooms&&(conditional_routes||!projected_rooms->is_object()||projected_rooms->size()!=layouts.size()))
        throw std::runtime_error("Projected rooms require a full scenario per layout and no fixed-room routes");
    const size_t goals=policy.profiles.size()+static_cast<size_t>(policy.all7);
    if(!coverage.workers||coverage.workers>32)throw std::runtime_error("Expected 1..32 CPU workers");
    if(!std::isfinite(coverage.move_cost)||coverage.move_cost<0.||(!coverage.days&&coverage.move_cost!=0.)||
       (coverage.days&&((coverage.days!=7&&coverage.days!=14&&coverage.days!=30&&coverage.days!=60)||samples<2*coverage.days||!goals)))
        throw std::runtime_error("Coverage needs targets, 7, 14, 30 or 60 days, two complete windows and nonnegative move cost");
    if(samples<2||samples>100000||!layouts.is_object()||layouts.empty()||layouts.size()>(projected_rooms?21u:16u))
        throw std::runtime_error("MC needs 2..100000 samples and 1..16 named layouts (21 for furniture projections)");
    const auto beta_sha = beta_executable_sha256(rules.game_build_id);
    const bool two_pass = uses_two_pass_selection(rules.game_build_id);
    if(beta_sha.empty()||snapshot.at("game_build_id")!=rules.game_build_id||
        snapshot.at("source").at("executable_sha256").get_ref<const std::string&>()!=beta_sha||
        snapshot.at("snapshot_kind")!="live_house"||snapshot.at("complete")!=true||
        snapshot.at("native_breeding_inputs").at("complete")!=true||rules.executable_sha256!=beta_sha)
        throw std::runtime_error("MC requires complete beta native inputs and exact executable identity");
    const bool prefer_higher_stats = require_beta_enhancement_match(snapshot, rules);
    if(rules.birth_reset_probability!=.2||rules.parent_a_probability!=.5||
        rules.stat_delta_pool!=std::map<int,double>{{0,1.}})
        throw std::runtime_error("MC native scenario requires native reset, parent and stat-delta rules");
    const RuleSet native_defaults;
    if(rules.active_attempt_base!=native_defaults.active_attempt_base||rules.active_attempt_slope!=native_defaults.active_attempt_slope||
        rules.passive_attempt_base!=native_defaults.passive_attempt_base||rules.passive_attempt_slope!=native_defaults.passive_attempt_slope||
        rules.active_capacity!=4||rules.passive_capacity!=2)
        throw std::runtime_error("MC native scenario requires native skill rules; room effects come from the readout");
    for(unsigned i=0;i<10;++i)if(!rules.reset_pools[i].empty()||!rules.part_selection_weights[i].empty())
        throw std::runtime_error("MC native scenario does not accept custom physical pools/weights");
    const auto house=house_from_json(snapshot);
    if(house.cats.size()>512||snapshot.at("rooms").size()>64||policy.profiles.size()>64||
        static_cast<std::uint64_t>(samples)*layouts.size()*house.cats.size()*std::max<std::size_t>(1,policy.profiles.size())>10000000)
        throw std::runtime_error("MC resident/sample/layout budget exceeded");
    const auto assets=analyze_assets(house,policy);
    const auto recovery_gaps = recovery_gaps_for(assets);
    json recovery_demands=json::object();
    for(unsigned i=0;i<policy.profiles.size();++i) {
        const auto& profile=assets.at("profiles").at(i);
        recovery_demands[policy.profiles[i].id]={{"candidate_slots",recovery_gaps[i]},{"carrier_deficit",profile.at("carrier_deficit")},
            {"breeder_deficit",profile.at("breeder_deficit")},{"young_breeder_deficit",profile.at("young_deficit")}};
    }
    const auto rooms=night::read_rooms(snapshot,rules);
    std::map<std::string,Resident> residents;
    std::set<std::string> boxed;
    for(unsigned i=0;i<house.cats.size();++i) {
        const auto& c=house.cats[i];
        const auto& raw=snapshot.at("cats").at(i);
        if(c.in_adventure_box||c.room_id=="AdventureBox"){
            if(!coverage.assume_boxed_away||projected_rooms||!c.in_adventure_box||c.room_id!="AdventureBox"||
               c.stray||c.alive!=true||raw.at("native_resident_history")!=true||raw.at("location_kind")!="room")
                throw std::runtime_error("Expedition box requires a confirmed resident and standalone forecast");
            boxed.insert(c.id);
            continue;
        }
        if(c.stray)continue;
        if(!rooms.contains(c.room_id))throw std::runtime_error("Resident outside observed MC rooms");
        if(!c.alive||!c.sex_code||*c.sex_code>2||!c.fertility)
            throw std::runtime_error("Missing/unknown native MC resident inputs");
        for(const auto value:c.base_stats)if(!value)throw std::runtime_error("Missing native MC base stats");
        for(const auto& part:snapshot.at("cats").at(i).at("physical_parts"))
            if(part.contains("native_definition_type")&&(!part.at("native_definition_type").is_number_integer()||
                part.at("native_definition_type").get<std::int64_t>()<0||part.at("native_definition_type").get<std::uint64_t>()>UINT32_MAX))
                throw std::runtime_error("Invalid native physical definition type");
        residents.emplace(c.id,Resident{&c,&raw,beta_skill_share_passive(raw.at("passive_slots"))});
    }
    if(coverage.assume_boxed_away){
        bool seen=false;
        for(const auto& location:snapshot.value("auxiliary_locations",json::array()))if(location.at("id")=="AdventureBox"){
            if(seen||location.at("cat_count")!=boxed.size())throw std::runtime_error("Inconsistent expedition box count");
            seen=true;
        }
        if(!boxed.empty()&&!seen)throw std::runtime_error("Missing expedition box count");
    }
    for(const auto& [room_id,room]:rooms) {
        const auto count=std::count_if(residents.begin(),residents.end(),[&](const auto& c){return c.second.cat->room_id==room_id;});
        if(count!=room.observed_population)throw std::runtime_error("MC room population does not match resident list");
    }
    struct Route {std::string id,event,room;double lower,upper;};
    std::vector<Route> routes;
    if(conditional_routes) {
        const auto& projection=*conditional_routes;
        auto legacy_enhancements=beta_enhancement_settings(rules,false);
        legacy_enhancements["prefer_higher_stats"]=projection.value("prefer_higher_stats",false);
        if(projection.at("model")!="beta bounded expected-genotype backcross routes"||
            projection.at("save_id")!=snapshot.at("save_id")||projection.at("day")!=snapshot.at("day")||
            projection.at("game_build_id")!=snapshot.at("game_build_id")||
            projection.at("executable_sha256").get_ref<const std::string&>()!=beta_sha||
            projection.at("source_state_version")!=snapshot.value("state_version",json(nullptr))||
            projection.value("prefer_higher_stats",false)!=prefer_higher_stats||
            projection.value("birth_enhancements",legacy_enhancements)!=beta_enhancement_settings(rules)||
            projection.at("source_session_id")!=snapshot.at("source").value("session_id",json(nullptr))||
            !projection.at("routes").is_array()||projection.at("routes").empty()||projection.at("routes").size()>16)
            throw std::runtime_error("Joint MC needs conditional routes bound to the same source snapshot");
        std::set<std::string> ids;
        for(const auto& r:projection.at("routes")) {
            const auto a=r.at("initial_parent_a").get<std::string>(),b=r.at("initial_parent_b").get<std::string>();
            const auto room=r.at("initial_room_id").get<std::string>(),id=r.at("id").get<std::string>();
            if(a==b||!residents.contains(a)||!residents.contains(b)||!rooms.contains(room)||id.empty()||!ids.insert(id).second)
                throw std::runtime_error("Conditional route references an absent or duplicate actual source");
            const auto profile_id=r.at("profile_id").get<std::string>();
            const auto p=std::find_if(policy.profiles.begin(),policy.profiles.end(),[&](const Profile& p){return p.id==profile_id;});
            if(p==policy.profiles.end()||r.at("profile_definition")!=profile_to_json(*p))
                throw std::runtime_error("Conditional route target definition differs");
            unsigned components=!p->skills.empty()+!p->passives.empty();
            for(const auto& slot:p->allowed)components+=!slot.empty();
            const auto& generations=r.at("generations");
            if(!generations.is_array()||generations.size()<2||generations.size()>3||
                generations[0].at("room_id")!=room||generations.back().at("target_component_count")!=components)
                throw std::runtime_error("Conditional route generation schema differs");
            const auto& progress=generations.back().at("expected_target_component_fraction");
            double lower=progress.at("lower").get<double>(),upper=progress.at("upper").get<double>();
            const double coi=residents.at(a).raw->at("native_pair_kinship").at(b).get<double>();
            if(!std::isfinite(lower)||!std::isfinite(upper)||lower<0.||upper>1.||lower>upper||
                std::abs(generations[0].at("native_offspring_coi").get<double>()-coi)>1e-12)
                throw std::runtime_error("Conditional route progress or initial kinship differs");
            const bool fixed=residents.at(a).cat->sex_code!=residents.at(b).cat->sex_code;
            if(r.at("initial_native_source_order_fixed")!=fixed)throw std::runtime_error("Conditional route native source role differs");
            // Random initial source ordering can correlate native stat ranking
            // with inherited skills. Do not multiply unconditional marginals
            // by retention as if that correlation were already calibrated.
            if(!fixed){lower=0.;upper=1.;}
            if(!components){lower=0.;upper=0.;}
            routes.push_back({id,a<b?json::array({a,b}).dump():json::array({b,a}).dump(),room,lower,upper});
        }
    }

    std::map<std::string,std::vector<double>> samples_by_layout,upper_samples_by_layout;
    std::map<std::string,std::vector<double>> recovery_lower_samples,recovery_upper_samples;
    std::map<std::string,std::vector<OutcomeSet>> outcomes;
    std::uint64_t demands=0;
    for(size_t i=0;i<recovery_gaps.size();++i)if(recovery_gaps[i])demands|=std::uint64_t{1}<<i;
    using FinalValues=std::array<double,7>;
    std::map<std::string,std::vector<FinalValues>> final_lower_samples,final_upper_samples;
    std::map<std::string,std::map<std::string,std::string>> complete_assignments;
    std::map<std::string,std::vector<std::array<double,2>>> route_samples;
    std::map<std::string,std::vector<std::array<double,2>>> coverage_samples;
    json reports=json::object();
    for(auto layout=layouts.begin();layout!=layouts.end();++layout) {
        std::vector<CoverageWindow> windows;
        if(coverage.days) for(unsigned days:{7u,14u,30u,60u})if(days<=coverage.days)windows.emplace_back(days,goals);
        if(!layout.value().is_array())throw std::runtime_error("MC assignment must be an array");
        std::map<std::string,std::string> assignment;
        for(const auto& row:layout.value()) {
            const auto id=row.at("cat_id").get<std::string>(),room=row.at("room_id").get<std::string>();
            if(!residents.contains(id)||!rooms.contains(room)||!assignment.emplace(id,room).second)throw std::runtime_error("Invalid/duplicate MC assignment");
        }
        for(const auto& [id,c]:residents)complete_assignments[layout.key()][id]=assignment.contains(id)?assignment.at(id):c.cat->room_id;
        std::map<std::string,std::vector<Resident>> occupants;
        for(const auto& [id,c]:residents)occupants[assignment.contains(id)?assignment.at(id):c.cat->room_id].push_back(c);
        std::map<std::string,Room> projected;
        if(projected_rooms) {
            const auto& rows=projected_rooms->at(layout.key());
            if(!rows.is_array()||rows.size()!=rooms.size())throw std::runtime_error("Incomplete projected rooms");
            json view={{"rooms",rows},{"game_build_id",rules.game_build_id}};
            for(const char* key:{"house_type","birth_enhancements","native_initial_active_pool"})
                if(snapshot.contains(key))view[key]=snapshot.at(key);
            projected=night::read_rooms(view,rules);
            for(const auto& [id,room]:rooms)
                if(projected.at(id).observed_population!=room.observed_population)
                    throw std::runtime_error("Projection must preserve pre-move population");
        }
        const auto& model=projected_rooms?projected:rooms;
        std::vector<PlanningRoom> selection_rooms;
        for(const auto& [id,r]:model)selection_rooms.push_back(r.selection);
        const auto competitions=night::prepare(model,occupants);
        Moments generated,retained,policy_retained,birth_events,twin_events,all7,recovery_lower,recovery_upper,
            distinct_lower,distinct_upper,profile_lower,profile_upper,coi_risk;
        Moments donor_lower,donor_upper,mean_coi,mean_disorder;
        Moments route_progress_lower,route_progress_upper;
        std::vector<Moments> route_retained(routes.size());
        std::vector<Moments> lo(policy.profiles.size()),hi(policy.profiles.size()),any_lo(policy.profiles.size()),any_hi(policy.profiles.size());
        std::map<std::string,Moments> room_generated,room_retained,room_events,room_twins;
        std::map<std::pair<std::string,std::string>,Moments> retained_events;
        auto& paired=samples_by_layout[layout.key()];paired.reserve(samples);
        auto& paired_upper=upper_samples_by_layout[layout.key()];paired_upper.reserve(samples);
        const auto simulate=[&](unsigned sample) {
            return night::simulate(model,competitions,selection_rooms,rules,policy,assets,sample,seed,false);
        };
        const auto accumulate_night=[&](unsigned sample,Night& outcome) {
            auto& [children,selected,generated_count,event_count,twin_count,total_events,total_twins]=outcome;
            std::map<std::string,const Child*> index;
            for(const auto& c:children)index.emplace(c.candidate.id,&c);
            generated.add(static_cast<double>(children.size()));retained.add(static_cast<double>(selected.retained_ids.size()));
            birth_events.add(total_events);twin_events.add(total_twins);
            std::map<std::string,unsigned> retained_count;
            std::vector<unsigned> lower(policy.profiles.size()),upper(policy.profiles.size());double full7=0.;
            std::vector<const Child*> retained_children;unsigned unique_lower=0,unique_upper=0,skill_lower=0,skill_upper=0;
            double total_coi=0.,total_disorder=0.,policy_coi=0.,policy_disorder=0.;
            double progress_lower=0.,progress_upper=0.;std::vector<unsigned> retained_routes(routes.size());
            std::map<std::pair<std::string,std::string>,unsigned> retained_event_counts;
            for(const auto& id:selected.retained_ids) {
                const auto& c=*index.at(id);
                ++retained_count[c.candidate.room_id];
                ++retained_event_counts[{c.candidate.event_id,c.candidate.room_id}];
                total_coi+=c.native_coi;total_disorder+=c.disorder_attempt;
                if(!c.in_policy)continue;
                if(c.all7)++full7;
                retained_children.push_back(&c);
                policy_coi+=c.native_coi;policy_disorder+=c.disorder_attempt;
                skill_lower+=c.skill_donor_lower;skill_upper+=c.skill_donor_upper;
                unique_lower+=std::any_of(c.lower.begin(),c.lower.end(),[](bool v){return v;});
                unique_upper+=std::any_of(c.upper.begin(),c.upper.end(),[](bool v){return v;});
                double best_progress_lower=0.,best_progress_upper=0.;
                for(unsigned r=0;r<routes.size();++r)if(c.candidate.event_id==routes[r].event&&c.candidate.room_id==routes[r].room) {
                    ++retained_routes[r];best_progress_lower=std::max(best_progress_lower,routes[r].lower);
                    best_progress_upper=std::max(best_progress_upper,routes[r].upper);
                }
                progress_lower+=best_progress_lower;progress_upper+=best_progress_upper;
                for(unsigned i=0;i<lower.size();++i) {lower[i]+=c.lower[i];upper[i]+=c.upper[i];}
            }
            for(const auto& [room_id,room]:model) {
                room_generated[room_id].add(generated_count[room_id]);room_retained[room_id].add(retained_count[room_id]);
                room_events[room_id].add(event_count[room_id]);room_twins[room_id].add(twin_count[room_id]);
            }
            const auto recovered_lower=recovery_candidates(retained_children,recovery_gaps,false);
            const auto recovered_upper=recovery_candidates(retained_children,recovery_gaps,true);
            if(coverage.days) {
                auto& rows=outcomes[layout.key()].emplace_back();
                for(const auto* c:retained_children) {
                    SharedOutcome row{c->candidate.id,c->candidate.room_id,c->native_coi};
                    for(size_t i=0;i<c->upper.size();++i) {
                        if(c->lower[i])row.definite|=std::uint64_t{1}<<i;
                        if(c->upper[i])row.possible|=std::uint64_t{1}<<i;
                    }
                    if(row.possible)rows.push_back(std::move(row));
                }
            }
            recovery_lower.add(recovered_lower);recovery_upper.add(recovered_upper);
            recovery_lower_samples[layout.key()].push_back(recovered_lower);recovery_upper_samples[layout.key()].push_back(recovered_upper);
            distinct_lower.add(unique_lower);distinct_upper.add(unique_upper);coi_risk.add(total_coi);
            const auto raw_retained=selected.retained_ids.size(), eligible_retained=retained_children.size();
            const double average_coi=raw_retained?total_coi/raw_retained:1.;
            const double average_disorder=raw_retained?total_disorder/raw_retained:1.;
            donor_lower.add(skill_lower);donor_upper.add(skill_upper);mean_coi.add(average_coi);mean_disorder.add(average_disorder);
            policy_retained.add(static_cast<double>(eligible_retained));
            route_progress_lower.add(progress_lower);route_progress_upper.add(progress_upper);
            for(auto& window:windows) window.add(sample,lower,upper,full7>0.,
                std::any_of(retained_routes.begin(),retained_routes.end(),[](unsigned n){return n!=0;}));
            route_samples[layout.key()].push_back({progress_lower,progress_upper});
            for(unsigned r=0;r<routes.size();++r)route_retained[r].add(retained_routes[r]);
            // Sparse moments include zero samples through report(samples).
            for(const auto& [event,count]:retained_event_counts)retained_events[event].add(count);
            const FinalValues lower_values{double(recovered_lower),double(unique_lower),double(skill_lower),full7,
                eligible_retained?-policy_coi/eligible_retained:-1.,
                eligible_retained?-policy_disorder/eligible_retained:-1.,double(eligible_retained)};
            auto upper_values=lower_values;upper_values[0]=recovered_upper;upper_values[1]=unique_upper;upper_values[2]=skill_upper;
            final_lower_samples[layout.key()].push_back(lower_values);final_upper_samples[layout.key()].push_back(upper_values);
            all7.add(full7);double value=0.,upper_value=0.;
            for(unsigned i=0;i<lower.size();++i) {lo[i].add(lower[i]);hi[i].add(upper[i]);any_lo[i].add(lower[i]>0?1.:0.);any_hi[i].add(upper[i]>0?1.:0.);value+=lower[i];upper_value+=upper[i];}
            profile_lower.add(value);profile_upper.add(upper_value);
            if(policy.all7){value+=full7;upper_value+=full7;}
            paired.push_back(value);paired_upper.push_back(upper_value);
        };
        // Keep only one bounded batch of candidates, even at 100k samples.
        const unsigned batch=coverage.workers==1?1:std::min(128u,16*coverage.workers);
        std::vector<Night> nights(batch);
        for(unsigned start=0;start<samples;start+=batch) {
            const auto count=std::min(batch,samples-start);
            parallel_trials(count,coverage.workers,[&](unsigned i){nights[i]=simulate(start+i);});
            for(unsigned i=0;i<count;++i)accumulate_night(start+i,nights[i]);
        }
        json profiles=json::object();
        for(unsigned i=0;i<policy.profiles.size();++i)profiles[policy.profiles[i].id]={{"retained_lower",lo[i].report(samples)},{"retained_upper",hi[i].report(samples)},
            {"at_least_one_lower",any_lo[i].report(samples)},{"at_least_one_upper",any_hi[i].report(samples)}};
        json room_reports=json::object();
        for(const auto& [room_id,room]:model)room_reports[room_id]={{"potential_births",room_generated[room_id].report(samples)},
            {"retained_offspring",room_retained[room_id].report(samples)},{"birth_events",room_events[room_id].report(samples)},
            {"twin_events",room_twins[room_id].report(samples)}};
        json event_reports=json::array();
        for(const auto& [key,moments]:retained_events) {
            const auto parents=json::parse(key.first);
            event_reports.push_back({{"parent_a",parents.at(0)},{"parent_b",parents.at(1)},
                {"room_id",key.second},{"retained_offspring",moments.report(samples)}});
        }
        reports[layout.key()]={{"potential_births",generated.report(samples)},{"retained_offspring",retained.report(samples)},
            {"retained_policy_offspring",policy_retained.report(samples)},
            {"birth_events",birth_events.report(samples)},{"twin_events",twin_events.report(samples)},
            {"newborn_recovery_candidates",{{"lower",recovery_lower.report(samples)},{"upper",recovery_upper.report(samples)}}},
            {"distinct_retained_profile_candidates",{{"lower",distinct_lower.report(samples)},{"upper",distinct_upper.report(samples)}}},
            {"overlapping_retained_profile_matches",{{"lower",profile_lower.report(samples)},{"upper",profile_upper.report(samples)}}},
            {"retained_native_coi_sum",coi_risk.report(samples)},
            {"native_coi_risk",mean_coi.report(samples)},{"new_disorder_attempt_risk",mean_disorder.report(samples)},
            {"retained_target_skill_candidates",{{"lower",donor_lower.report(samples)},{"upper",donor_upper.report(samples)}}},
            {"retained_parent_events",event_reports},
            {"retained_all7",policy.all7?all7.report(samples):json(nullptr)},{"profiles",profiles},{"rooms",room_reports}};
        for(auto& window:windows) {
            reports[layout.key()]["coverage"][std::to_string(window.days)]=window.report(conditional_routes!=nullptr);
            if(window.days==coverage.days)coverage_samples[layout.key()]=std::move(window.counts);
        }
        if(conditional_routes) {
            json observed=json::object();
            for(unsigned r=0;r<routes.size();++r)observed[routes[r].id]={{"retained_first_intermediates",route_retained[r].report(samples)},
                {"conditional_future_target_component_fraction",Probability{routes[r].lower,routes[r].upper}.json()}};
            reports[layout.key()]["conditional_backcross_target_progress"]={{"lower",route_progress_lower.report(samples)},
                {"upper",route_progress_upper.report(samples)},{"routes",observed}};
        }
    }
    json paired_differences=json::array();
    for(auto a=samples_by_layout.begin();a!=samples_by_layout.end();++a)for(auto b=std::next(a);b!=samples_by_layout.end();++b) {
        Moments difference,upper_difference,bound_lower,bound_upper,recovery_bound_lower,recovery_bound_upper;
        const auto& upper_a=upper_samples_by_layout.at(a->first);const auto& upper_b=upper_samples_by_layout.at(b->first);
        // Identical parents and rooms can yield different outcomes when
        // furniture changes inheritance. Only cancel shared uncertainty
        // under identical room rules.
        const bool same_effects=!projected_rooms||projected_rooms->at(a->first)==projected_rooms->at(b->first);
        std::vector<unsigned> shared_unknown(samples);
        unsigned narrowed=0;
        for(unsigned i=0;i<samples;++i) {
            difference.add(b->second[i]-a->second[i]);upper_difference.add(upper_b[i]-upper_a[i]);
            bound_lower.add(b->second[i]-upper_a[i]);bound_upper.add(upper_b[i]-a->second[i]);
            double lo=recovery_lower_samples.at(b->first)[i]-recovery_upper_samples.at(a->first)[i];
            double hi=recovery_upper_samples.at(b->first)[i]-recovery_lower_samples.at(a->first)[i];
            if(coverage.days&&same_effects) {
                const auto& x=outcomes.at(a->first)[i];const auto& y=outcomes.at(b->first)[i];
                double lost=0.,added=0.;
                for(const auto& row:x) {
                    if(std::find(y.begin(),y.end(),row)!=y.end())shared_unknown[i]+=!row.definite;
                    else if(row.possible&demands)++lost;
                }
                for(const auto& row:y)if((row.possible&demands)&&std::find(x.begin(),x.end(),row)==x.end())++added;
                // Removing one eligible vertex can decrease maximum matching
                // by at most one. No assumption of independent trait hits.
                if(lo< -lost||hi>added)++narrowed;
                lo=std::max(lo,-lost);hi=std::min(hi,added);
            }
            recovery_bound_lower.add(lo);recovery_bound_upper.add(hi);
        }
        paired_differences.push_back({{"first",a->first},{"second",b->first},{"second_minus_first_lower_utility",difference.report(samples)}});
        paired_differences.back()["second_minus_first_upper_utility"]=upper_difference.report(samples);
        paired_differences.back()["second_minus_first_utility_bounds"]={{"lower",bound_lower.report(samples)},{"upper",bound_upper.report(samples)}};
        paired_differences.back()["second_minus_first_newborn_recovery_candidate_bounds"]={{"lower",recovery_bound_lower.report(samples)},
            {"upper",recovery_bound_upper.report(samples)}};
        json final=json::object();
        if(coverage.days)paired_differences.back()["shared_outcome_narrowed_trials"]=narrowed;
        for(unsigned metric=0;metric<final_metrics.size();++metric) {
            if(coverage.days&&metric==0) {
                final[final_metrics[metric]]=paired_differences.back().at("second_minus_first_newborn_recovery_candidate_bounds");
                continue;
            }
            Moments lower,upper;
            const bool identical=same_effects&&complete_assignments.at(a->first)==complete_assignments.at(b->first);
            for(unsigned sample=0;sample<samples;++sample) {
                const double cancel=metric==1?shared_unknown[sample]:0.;
                lower.add(identical?0.:final_lower_samples.at(b->first)[sample][metric]-final_upper_samples.at(a->first)[sample][metric]+cancel);
                upper.add(identical?0.:final_upper_samples.at(b->first)[sample][metric]-final_lower_samples.at(a->first)[sample][metric]-cancel);
            }
            final[final_metrics[metric]]={{"lower",lower.report(samples)},{"upper",upper.report(samples)}};
        }
        paired_differences.back()["second_minus_first_final_metrics"]=std::move(final);
        if(coverage.days) {
            const auto& x=coverage_samples.at(a->first);const auto& y=coverage_samples.at(b->first);
            const bool same=same_effects&&complete_assignments.at(a->first)==complete_assignments.at(b->first);
            Moments low,high;
            for(size_t i=0;i<x.size();++i) {
                low.add(same?0.:y[i][0]-x[i][1]);high.add(same?0.:y[i][1]-x[i][0]);
            }
            const unsigned n=samples/coverage.days;
            paired_differences.back()["second_minus_first_final_metrics"]["window_goal_coverage"]=
                {{"lower",low.report(n,true)},{"upper",high.report(n,true)}};
        }
        if(conditional_routes) {
            Moments lower,upper;
            const bool identical=same_effects&&complete_assignments.at(a->first)==complete_assignments.at(b->first);
            for(unsigned sample=0;sample<samples;++sample) {
                lower.add(identical?0.:route_samples.at(b->first)[sample][0]-route_samples.at(a->first)[sample][1]);
                upper.add(identical?0.:route_samples.at(b->first)[sample][1]-route_samples.at(a->first)[sample][0]);
            }
            paired_differences.back()["second_minus_first_final_metrics"]["conditional_backcross_target_progress"]=
                {{"lower",lower.report(samples)},{"upper",upper.report(samples)}};
        }
    }
    json result={{"schema_version",1},{"model","beta_joint_scenario_v1"},{"samples",samples},{"seed",seed},{"game_writes",false},{"calibrated",false},
        {"save_id",snapshot.at("save_id")},{"day",snapshot.at("day")},{"game_build_id",snapshot.at("game_build_id")},
        {"executable_sha256",snapshot.at("source").at("executable_sha256")},
        {"source_state_version",snapshot.value("state_version",json(nullptr))},
        {"source_session_id",snapshot.at("source").value("session_id",json(nullptr))},
        {"execution_eligible",false},{"changes_search_objective",false},{"prefer_higher_stats",prefer_higher_stats},
        {"birth_enhancements",beta_enhancement_settings(rules)},
        {"birth_selection_model",rules.game_build_id==beta_build_27561992?"population_limit_shuffle_then_room_exemption":two_pass?"three_by_stats_two_by_native_coi_then_room_exemption":"five_by_stats_then_room_exemption"},
        {"utility","Sum of overlapping retained Profile matches plus retained all7 when selected; not a birth count or conservation-priority objective"},
        {"crn","stable_event_uniform FNV-1a/SplitMix64 v1; event/child/channel keys, independent of traversal and room"},
        {"layouts",reports},{"paired_differences",paired_differences},
        {"recovery_candidate_demands",recovery_demands},
        {"risk_definition","Per-night mean native COI and new-disorder attempt among retained candidates. Paired final metrics use the retained candidates in the breeding policy. Empty sets receive a model penalty of 1."},
        {"simplify_breeding_types",policy.simplify_breeding_types},
        {"limitations",{"Ordered directional partner choice and bidirectional acceptance follow inspected native stages; pre-pair night changes and multi-night calibration remain pending.",
            "All residents compete, including non-target and special cats; same-sex nonproductive matches are not births.",
            "Physical donor and bilateral side probabilities use native resource presence when exported; legacy missing definitions, reset pools and physical COI overrides yield trait bounds, not fabricated IDs.",
            "BBFB0 creates one initial Colorless active; only a successful first inheritance attempt clears it. An exported native pool supplies its conditional distribution; legacy missing pool evidence bounds one unknown active instead.",
            "Recovery candidate matching assigns each retained newborn to at most one outstanding Profile slot. It is a replacement-candidate proxy, not proof of its future sex, maturity, compatibility or survival, and does not reduce actual breeder deficits or advance tasks.",
            "Scenario comparison does not authorize native execution or replace higher-priority conservation constraints."}}};
    if(!boxed.empty()){
        result["assumed_away_ids"]=boxed;
        result["limitations"].push_back("Boxed residents are assumed absent for the forecast. No departure or return inferred.");
    }
    if(projected_rooms)result["uses_projected_rooms"]=true;
    if(coverage.days) {
        result["coverage_days"]=coverage.days;result["move_cost"]=coverage.move_cost;
        result["coverage_scope"]="Disjoint fixed-roster night blocks. One goal per profile plus optional all7. Different retained cats may cover different goals. No population turnover, maturation or resource consumption. Incomplete trailing blocks excluded.";
    }
    if(conditional_routes)result["conditional_backcross_routes"]={{"route_count",routes.size()},
        {"progress_definition","For each retained first intermediate, take the maximum conditional future target-component fraction across supplied matching routes; count that intermediate once."},
        {"scope","Future births, survival, source roles and the current native initial pool are route conditions, not realized future forecasts. Random initial source-order correlations retain bounds. No task is advanced."}};
    return result;
}
}
