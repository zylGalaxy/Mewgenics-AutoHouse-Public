#include "autohouse/genetics.h"
#include "autohouse/beta_target.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
namespace {
double target_probability(const PartDistribution& distribution, const std::set<std::string>& targets) {
    if (targets.empty()) return 1.;
    double result=0.;
    for (const auto& [id,p] : distribution) if (targets.contains(id)) result += p;
    return std::clamp(result,0.,1.);
}
bool includes(const std::set<std::string>& have, const std::set<std::string>& want) {
    return std::includes(have.begin(),have.end(),want.begin(),want.end());
}
bool alive(const Cat& cat) { return cat.alive == true; }
bool eligible(const Cat& cat) { return alive(cat) && cat.breeding_eligible == true; }
bool intersects(const std::set<std::string>& a, const std::set<std::string>& b) {
    return std::any_of(a.begin(),a.end(),[&](const auto& id){return b.contains(id);});
}
}
static unsigned matching(const std::vector<const Cat*>& breeders,std::size_t limit,
    const std::function<bool(const Cat&,const Cat&)>& allowed) {
    if(!limit)return 0;
    std::vector<const Cat*> males,females;
    for(const auto* cat:breeders) if(cat->breeding_type==BreedingType::ordinary) {
        if(cat->sex==Sex::male) males.push_back(cat);
        if(cat->sex==Sex::female) females.push_back(cat);
    }
    std::vector<int> assigned(females.size(),-1);
    std::function<bool(int,std::vector<bool>&)> augment=[&](int male,std::vector<bool>& visited) {
        for(std::size_t j=0;j<females.size();++j) {
            if(visited[j]||!allowed(*males[male],*females[j])) continue;
            visited[j]=true;
            if(assigned[j]<0||augment(assigned[j],visited)) {assigned[j]=male;return true;}
        }
        return false;
    };
    unsigned count=0;
    for(std::size_t i=0;i<males.size()&&count<limit;++i) {std::vector<bool> visited(females.size());if(augment(static_cast<int>(i),visited)) ++count;}
    return count;
}
unsigned maximum_ordinary_pairs(const std::vector<const Cat*>& breeders,std::size_t limit) {
    return matching(breeders,limit,[](const Cat& a,const Cat& b){return ordinary_pair(a,b,true)==true;});
}

bool available_donor(const Cat& c){
    // Retirement limits disposal and adventure, not native parent eligibility.
    return c.managed&&c.housed()&&!c.stray&&eligible(c)&&!c.needs_care()&&
        c.skills_known&&c.passives_known;
}
// Each route is a counterfactual. Only the union matching may be used as a
// simultaneous capacity. Both observed directions are required for live pairs.
// A hypothetical removal must leave the full pedigree and all other pair
// observations intact. Avoid copying every cat's pair maps for each candidate.
static json donor_stock_except(const House& h,const Policy& policy,const std::string* omitted) {
    using IDs=std::set<std::string>;
    json rows=json::object();
    std::vector<const Cat*> breeders;
    for(const auto& c:h.cats)if((!omitted||c.id!=*omitted)&&available_donor(c))breeders.push_back(&c);
    const auto pair=[&](const Cat& a,const Cat& b){
        return (!h.live||(a.compatibility.contains(b.id)&&b.compatibility.contains(a.id)))&&
            ordinary_pair(a,b,true)==true;
    };
    IDs any;
    for(const auto& p:policy.profiles) {
        auto component=[&](const std::string& key,auto matches) {
            IDs held,managed,available,paired,young;
            for(const auto& c:h.cats)if((!omitted||c.id!=*omitted)&&alive(c)&&!c.stray&&matches(c)){
                held.insert(c.id);
                if(c.housed()&&c.managed)managed.insert(c.id);
            }
            for(auto* c:breeders)if(managed.contains(c->id)){
                any.insert(c->id);
                available.insert(c->id);
                if(c->age&&*c->age<=p.young_max_age)young.insert(c->id);
                for(auto* mate:breeders)if(pair(*c,*mate)){paired.insert(c->id);break;}
            }
            const auto count=matching(breeders,available.size(),[&](const Cat& a,const Cat& b){
                return (available.contains(a.id)||available.contains(b.id))&&pair(a,b);
            });
            // Profile quotas apply to the whole combination. Individual
            // alternatives retain a viable copy even before it is assembled.
            const bool full=key=="complete";
            const auto copies=full?std::max(1u,p.minimum_carriers):1u;
            const auto donors=full?std::max(1u,p.minimum_breeders):1u;
            rows[p.id][key]={{"holders",held},{"managed",managed},{"breeders",available},{"paired",paired},
                {"young",young},{"pairs",count},{"floors",{{"managed",copies},
                {"breeders",donors},{"young",full?p.minimum_young:std::min(1u,p.minimum_young)},
                {"paired",donors},{"pairs",(donors+1)/2}}}};
        };
        for(unsigned i=0;i<10;++i)for(const auto& id:p.allowed[i])
            component(std::string(slot_names[i])+":"+id,[&](const Cat& c){
                return c.parts[i].contains(id)&&c.parts[i].at(id)>0.;
            });
        for(const auto& id:p.skills)component("active:"+id,[&](const Cat& c){return c.skills.contains(id);});
        for(const auto& id:p.passives)component("passive:"+id,[&](const Cat& c){return c.passives.contains(id);});
        component("complete",[&](const Cat& c){auto m=match_profile(c,p);return m.carries_combination&&m.skills_match;});
    }
    auto simultaneous=matching(breeders,any.size(),[&](const Cat& a,const Cat& b){
        return (any.contains(a.id)||any.contains(b.id))&&pair(a,b);
    });
    return {{"routes",rows},{"simultaneous_pairs",simultaneous}};
}
json donor_stock(const House& h,const Policy& policy) {
    return donor_stock_except(h,policy,nullptr);
}
std::string stock_loss(const json& before,const json& after) {
    for(const auto& [profile,targets]:before.at("routes").items())
        for(const auto& [key,old]:targets.items()){
            const auto& now=after.at("routes").at(profile).at(key);
            for(const auto& [field,floor]:old.at("floors").items()){
                auto count=[&](const json& x)->size_t{
                    return field=="pairs"?x.at(field).get<size_t>():x.at(field).size();
                };
                if(count(now)<std::min(count(old),floor.get<size_t>()))
                    return "donor_floor:"+profile+":"+key+":"+field;
            }
        }
    return {};
}
bool Probability::exact() const { return std::abs(upper-lower)<1e-12; }
json Probability::json() const { return {{"lower",lower},{"upper",upper},{"value",exact()?nlohmann::json(lower):nlohmann::json(nullptr)}}; }
ProfileMatch match_profile(const Cat& cat, const Profile& profile) {
    ProfileMatch result{true,true,includes(cat.skills,profile.skills)&&includes(cat.passives,profile.passives),0.};
    unsigned required=0;
    for (int i=0;i<10;++i) {
        if (profile.allowed[i].empty()) continue;
        ++required;
        const double p=target_probability(cat.parts[i],profile.allowed[i]);
        result.slot_match += p;
        result.carries_combination = result.carries_combination && p>0.;
        result.stable_combination = result.stable_combination && p>1.-1e-12;
    }
    result.slot_match = required ? result.slot_match/required : 1.;
    return result;
}
Kinship::Kinship(const std::vector<Ancestor>& pedigree,bool native_fallback):native_fallback_(native_fallback) {
    for(const auto& entry:pedigree) {
        if(entry.id.empty()||!entries_.emplace(entry.id,entry).second) throw std::runtime_error("Duplicate/empty pedigree ID");
        if(entry.confirmed_founder&&(entry.parent_a||entry.parent_b)) throw std::runtime_error("Founder has parents");
        for(const auto v:{entry.own_coi,entry.native_coi}) if(v&&(!std::isfinite(*v)||*v<0.||*v>1.)) throw std::runtime_error("Invalid COI");
    }
    // Explicit traversal also handles archived pedigrees deeper than the C++ stack.
    std::set<std::string> visiting;
    for(const auto& [root,unused]:entries_) {
        std::vector<std::pair<std::string,bool>> stack{{root,false}};
        while(!stack.empty()) {
            const auto [id,expanded]=stack.back();stack.pop_back();
            if(depth_.contains(id)) continue;
            const auto it=entries_.find(id);
            if(it==entries_.end()) {depth_[id]=0;continue;}
            const auto& e=it->second;
            if(expanded) {
                unsigned d=0;
                for(const auto& parent:{e.parent_a,e.parent_b}) if(parent) d=std::max(d,depth_.at(*parent)+1);
                depth_[id]=d;visiting.erase(id);continue;
            }
            if(!visiting.insert(id).second) throw std::runtime_error("Pedigree has a cycle");
            stack.push_back({id,true});
            for(const auto& parent:{e.parent_a,e.parent_b}) if(parent) stack.push_back({*parent,false});
        }
    }
}
std::optional<double> Kinship::between(const std::string& a,const std::string& b) {
    using Key=std::pair<std::string,std::string>;
    auto key=[](const std::string& x,const std::string& y)->Key {return x<y?Key{x,y}:Key{y,x};};
    const Key root=key(a,b);
    std::vector<Key> stack{root};
    while(!stack.empty()) {
        const auto current=stack.back();
        if(cache_.contains(current)) {stack.pop_back();continue;}
        const auto& [x,y]=current;
        const auto ix=entries_.find(x),iy=entries_.find(y);
        auto finish=[&](std::optional<double> result){cache_[current]=result;stack.pop_back();};
        if(ix==entries_.end()||iy==entries_.end()) {
            finish(native_fallback_&&x!=y?std::optional<double>(0.):std::nullopt);continue;
        }
        if(x==y) {
            const auto& e=ix->second;
            const auto coi=native_fallback_?e.native_coi:e.own_coi;
            if(coi) {finish(.5*(1.+*coi));continue;}
            if(e.confirmed_founder) {finish(.5);continue;}
            if(!e.parent_a||!e.parent_b) {finish(std::nullopt);continue;}
            auto dep=key(*e.parent_a,*e.parent_b);
            if(!cache_.contains(dep)) {stack.push_back(dep);continue;}
            const auto value=cache_.at(dep);finish(value?std::optional<double>(.5*(1.+*value)):std::nullopt);continue;
        }
        if(ix->second.confirmed_founder&&iy->second.confirmed_founder) {finish(0.);continue;}
        const auto& e=depth_.at(x)>=depth_.at(y)?ix->second:iy->second;
        const auto& other=e.id==x?y:x;
        if(!native_fallback_&&(!e.parent_a||!e.parent_b)) {finish(std::nullopt);continue;}
        const auto first=key(e.parent_a.value_or(""),other),second=key(e.parent_b.value_or(""),other);
        if(!cache_.contains(first)) {stack.push_back(first);continue;}
        if(!cache_.contains(second)) {stack.push_back(second);continue;}
        const auto p=cache_.at(first),q=cache_.at(second);
        finish(p&&q?std::optional<double>(.5*(*p+*q)):std::nullopt);
    }
    return cache_.at(root);
}
Probability predict_profile(const Cat& a, const Cat& b, const Profile& profile, const RuleSet& rules) {
    std::array<Probability,10> inherited{}, reset{};
    for (int i=0;i<10;++i) {
        if (profile.allowed[i].empty()) { inherited[i]=reset[i]={1.,1.}; continue; }
        PartDistribution distribution;
        double unknown=0.;
        for (const auto& [cat,weight] : {std::pair{&a,rules.parent_a_probability}, std::pair{&b,1.-rules.parent_a_probability}}) {
            double known=0.;
            for(const auto& [id,p]:cat->parts[i]) known+=p;
            unknown+=weight*std::max(0.,1.-known);
            for (const auto& [id,p]:cat->parts[i]) distribution[id]+=weight*p;
        }
        // Optional selection multipliers are supplied by the build's RuleSet,
        // never derived from ID ranges or an invented stimulation formula.
        if (!rules.part_selection_weights[i].empty() && unknown==0.) {
            double sum=0.;
            for (auto& [id,p]:distribution) {
                const auto it=rules.part_selection_weights[i].find(id);
                p*=it==rules.part_selection_weights[i].end()?1.:it->second; sum+=p;
            }
            if (sum<=0.) throw std::runtime_error("Part weights eliminate the entire inheritance pool");
            for (auto& [id,p]:distribution) p/=sum;
        }
        const bool native_beta=!beta_executable_sha256(rules.game_build_id).empty();
        const bool protected_slot=rules.protect_parental_target_mutations &&
            (!native_beta || !rules.target_mutation_ids[i].empty());
        if (protected_slot && unknown==0.) {
            std::set<std::string> configured;
            const auto& wanted_ids=native_beta?configured:profile.allowed[i];
            for (const auto id:rules.target_mutation_ids[i]) configured.insert(std::string(slot_names[i])+":"+std::to_string(id));
            const double wanted=target_probability(distribution,wanted_ids);
            if (wanted>0.) {
                for (auto& [id,p]:distribution) p=wanted_ids.contains(id)?p/wanted:0.;
            }
        }
        const double p=target_probability(distribution,profile.allowed[i]);
        inherited[i]={p,std::min(1.,p+unknown)};
        if(unknown>0.&&(!rules.part_selection_weights[i].empty()||protected_slot)) inherited[i]={0.,1.};
        if (rules.reset_pools[i].empty()) reset[i]={0.,1.};
        else { const auto rp=target_probability(rules.reset_pools[i],profile.allowed[i]); reset[i]={rp,rp}; }
    }
    auto product = [&](bool upper, int reset_slot) {
        double result=1.;
        for (int i=0;i<10;++i) {
            const auto& p=i==reset_slot?reset[i]:inherited[i];
            result*=upper?p.upper:p.lower;
        }
        return result;
    };
    Probability result;
    const double r=rules.birth_reset_probability;
    result.lower=(1.-r+r/11.)*product(false,-1); // no reset, or palette only
    result.upper=(1.-r+r/11.)*product(true,-1);
    for (int i=0;i<10;++i) { result.lower+=r/11.*product(false,i); result.upper+=r/11.*product(true,i); }
    return {std::clamp(result.lower,0.,1.),std::clamp(result.upper,0.,1.)};
}
static json assets_except(const House& house, const Policy& policy,const std::string* omitted) {
    json protected_cats=json::object(), profiles=json::array();
    Kinship kinship(house.pedigree);
    auto protect=[&](const std::string& id,const std::string& reason){
        if (!protected_cats.contains(id)) protected_cats[id]=json::array();
        auto& reasons=protected_cats[id];
        if (std::find(reasons.begin(),reasons.end(),reason)==reasons.end()) reasons.push_back(reason);
    };
    for (const auto& cat:house.cats) {
        if (omitted && cat.id==*omitted) continue;
        if (cat.locked||policy.protected_ids.contains(cat.id)) protect(cat.id,"manual_lock");
        if (!policy.asset_library_initialized) protect(cat.id,"asset_library_not_initialized");
        if (!cat.alive.has_value()) protect(cat.id,"unknown_liveness");
        if (!cat.skills_known||!cat.passives_known) protect(cat.id,"unknown_skill_assets");
        if (!alive(cat)) continue;
        if (!cat.stray&&!cat.housed()) protect(cat.id,"outside_resident_stock");
        if (intersects(cat.skills,policy.valuable_skills)||intersects(cat.passives,policy.valuable_passives)||
            intersects(cat.displayed_skills,policy.valuable_skills)||intersects(cat.displayed_passives,policy.valuable_passives)) protect(cat.id,"target_skill_donor");
        for (int i=0;i<10;++i) if (target_probability(cat.parts[i],policy.valuable_parts[i])>0.&&!policy.valuable_parts[i].empty())
            protect(cat.id,"valuable_part:"+std::string(slot_names[i]));
    }
    for (const auto& profile:policy.profiles) {
        std::vector<const Cat*> carriers,breeders,young;
        json donors=json::object();
        json stray_carriers=json::array();
        unsigned unknown_eligibility=0,unknown_age=0,stable=0;
        json ages={{"young",0},{"older",0},{"unknown",0}};
        for (const auto& cat:house.cats) {
            if ((omitted && cat.id==*omitted)||!alive(cat)) continue;
            auto match=match_profile(cat,profile);
            if (cat.stray) {
                if (match.carries_combination && match.skills_match) stray_carriers.push_back(cat.id);
                // A visitor cannot replace the last resident donor before adoption.
                continue;
            }
            // A boxed, pending or unassigned cat cannot replace a housed donor.
            if (!cat.housed()||!cat.managed) continue;
            if (match.carries_combination&&match.skills_match) {
                carriers.push_back(&cat);
                if(match.stable_combination) ++stable;
                const auto band=!cat.age?"unknown":*cat.age<=profile.young_max_age?"young":"older";
                ages[band]=ages[band].get<unsigned>()+1;
                protect(cat.id,"profile_carrier:"+profile.id);
                if (!cat.breeding_eligible) ++unknown_eligibility;
                if (available_donor(cat)) {
                    breeders.push_back(&cat);
                    if (!cat.age) ++unknown_age;
                    else if (*cat.age<=profile.young_max_age) young.push_back(&cat);
                }
            }
            for (int i=0;i<10;++i) for (const auto& target:profile.allowed[i])
                if (const auto it=cat.parts[i].find(target);it!=cat.parts[i].end()&&it->second>0.) {
                    const auto key=std::string(slot_names[i])+":"+target;
                    if (!donors.contains(key)) donors[key]=json::array();
                    donors[key].push_back(cat.id);
                    protect(cat.id,"profile_trait_donor:"+profile.id+":"+key);
                }
            if (intersects(cat.skills,profile.skills)||intersects(cat.passives,profile.passives)||
                intersects(cat.displayed_skills,profile.skills)||intersects(cat.displayed_passives,profile.passives)) protect(cat.id,"profile_skill_donor:"+profile.id);
        }
        // Maximum number of disjoint ordinary pairs. One shared cat cannot
        // satisfy two simultaneous pair slots; totals remain per Profile.
        json pairs=json::array();
        for (auto* a:breeders) {
            for (auto* b:breeders) if (a->id<b->id && ordinary_pair(*a,*b,true)==true) pairs.push_back({a->id,b->id});
        }
        json unrelated=json::array();unsigned unknown_lineage_pairs=0;
        for(std::size_t i=0;i<breeders.size();++i) for(std::size_t j=i+1;j<breeders.size();++j) {
            const auto k=kinship.between(breeders[i]->id,breeders[j]->id);
            if(!k) ++unknown_lineage_pairs;
            else if(*k==0.) unrelated.push_back({breeders[i]->id,breeders[j]->id});
        }
        for(auto it=donors.begin();it!=donors.end();++it) if(it.value().size()==1) protect(it.value()[0].get<std::string>(),"unique_profile_trait:"+profile.id+":"+it.key());
        auto deficit=[](unsigned target,std::size_t n){return target>n?target-static_cast<unsigned>(n):0u;};
        profiles.push_back({{"id",profile.id},{"carriers",carriers.size()},{"stable_carriers",stable},{"age_groups",ages},
            {"pedigree_supported_unrelated_breeder_pairs",unrelated},{"unknown_lineage_pair_count",unknown_lineage_pairs},{"confirmed_breeders",breeders.size()},
            {"young_breeders",young.size()},{"unknown_eligibility",unknown_eligibility},{"unknown_age",unknown_age},
            {"carrier_deficit",deficit(profile.minimum_carriers,carriers.size())},
            {"breeder_deficit",deficit(profile.minimum_breeders,breeders.size())},
            {"young_deficit",deficit(profile.minimum_young,young.size())},{"ordinary_pairs",pairs},
            {"maximum_disjoint_ordinary_pairs",maximum_ordinary_pairs(breeders,breeders.size()/2)},{"trait_donors",donors},{"stray_candidate_ids",stray_carriers}});
    }
    return {{"profiles",profiles},{"protected_cats",protected_cats},{"donor_stock",donor_stock_except(house,policy,omitted)},
        {"allocation_note","Per-profile asset statistics overlap; no room quota has been allocated."}};
}
json analyze_assets(const House& house,const Policy& policy) {
    return assets_except(house,policy,nullptr);
}
std::string asset_removal_blocker(const House& house,const Policy& policy,const std::string& cat_id,const json* current_assets) {
    const auto owned=current_assets?json():analyze_assets(house,policy);
    const auto& before=current_assets?*current_assets:owned;
    if(!before.at("protected_cats").contains(cat_id)) {
        // A non-carrier can still be the only suitable mate.
        if(before.at("donor_stock").at("simultaneous_pairs")==0)return {};
        return stock_loss(before.at("donor_stock"),donor_stock_except(house,policy,&cat_id));
    }
    for(const auto& value:before.at("protected_cats").at(cat_id)) {
        const auto reason=value.get<std::string>();
        if(!reason.starts_with("profile_carrier:")&&!reason.starts_with("profile_trait_donor:"))return reason;
    }
    const auto after=assets_except(house,policy,&cat_id);
    if(auto loss=stock_loss(before.at("donor_stock"),after.at("donor_stock"));!loss.empty())return loss;
    for(const auto& p:policy.profiles) {
        const auto find=[&](const json& a)->const json& {
            for(const auto& row:a.at("profiles"))if(row.at("id")==p.id)return row;
            throw std::runtime_error("Asset report is missing its Profile");
        };
        const auto& old=find(before);const auto& now=find(after);
        for(const auto* field:{"carrier_deficit","breeder_deficit","young_deficit"})
            if(now.at(field).get<unsigned>()>old.at(field).get<unsigned>())return std::string("profile_stock_floor:")+p.id+":"+field;
        if(now.at("stable_carriers").get<unsigned>()<std::min(p.minimum_carriers,old.at("stable_carriers").get<unsigned>()))
            return "stable_profile_stock_floor:"+p.id;
        if(now.at("maximum_disjoint_ordinary_pairs").get<unsigned>()<
            std::min((p.minimum_breeders+1)/2,old.at("maximum_disjoint_ordinary_pairs").get<unsigned>()))return "disjoint_pair_stock_floor:"+p.id;
        for(auto it=old.at("trait_donors").begin();it!=old.at("trait_donors").end();++it)
            if(!now.at("trait_donors").contains(it.key())||now.at("trait_donors").at(it.key()).empty())return "last_profile_trait_donor:"+p.id;
    }
    return {};
}
std::optional<bool> ordinary_pair(const Cat& a,const Cat& b,bool simplify) {
    if(a.id==b.id||a.alive==false||b.alive==false||a.breeding_eligible==false||b.breeding_eligible==false) return false;
    // D7900 rejects a nonpositive directional score before drawing RNG. Do not
    // mirror one direction or infer acceptance solely from orientation labels.
    const auto first_score=a.compatibility.find(b.id),second_score=b.compatibility.find(a.id);
    if((first_score!=a.compatibility.end()&&first_score->second<=0.)||
       (second_score!=b.compatibility.end()&&second_score->second<=0.)) return false;
    if(simplify&&(a.breeding_type==BreedingType::special||b.breeding_type==BreedingType::special)) return false;
    if(a.alive!=true||b.alive!=true||a.breeding_eligible!=true||b.breeding_eligible!=true) return std::nullopt;
    auto sire=[](const Cat& c)->std::optional<bool> {
        if(c.can_sire) return c.can_sire;
        if(c.breeding_type==BreedingType::ordinary&&c.sex!=Sex::unknown) return c.sex==Sex::male;
        return std::nullopt;
    };
    auto bear=[](const Cat& c)->std::optional<bool> {
        if(c.can_bear) return c.can_bear;
        if(c.breeding_type==BreedingType::ordinary&&c.sex!=Sex::unknown) return c.sex==Sex::female;
        return std::nullopt;
    };
    auto attraction=[](const Cat& c,const Cat& other)->std::optional<bool> {
        if(other.sex==Sex::unknown) return std::nullopt;
        if(c.attracted_to) return c.attracted_to->contains(other.sex);
        if(c.breeding_type==BreedingType::ordinary&&c.sex!=Sex::unknown)
            return (c.sex==Sex::male&&other.sex==Sex::female)||(c.sex==Sex::female&&other.sex==Sex::male);
        return std::nullopt;
    };
    auto both=[](std::optional<bool> x,std::optional<bool> y)->std::optional<bool> {
        if(x==false||y==false) return false;
        if(x==true&&y==true) return true;
        return std::nullopt;
    };
    const auto first=both(sire(a),bear(b)),second=both(sire(b),bear(a));
    const auto roles=first==true||second==true?std::optional<bool>(true):first==false&&second==false?std::optional<bool>(false):std::nullopt;
    return both(roles,both(attraction(a,b),attraction(b,a)));
}
}
