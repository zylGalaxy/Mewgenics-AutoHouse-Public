#include "autohouse/genetics.h"
#include "autohouse/breeding.h"
#include "autohouse/beta_inheritance.h"
#include <limits>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace autohouse;
using nlohmann::json;
namespace {
unsigned checks=0;
void check(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
void near(double a,double b,const char* message){check(std::abs(a-b)<1e-10,message);}
Cat cat(std::string id,Sex sex=Sex::male) {
    Cat c;c.id=std::move(id);c.name=c.id;c.room_id="R";c.alive=true;c.breeding_eligible=true;c.sex=sex;c.breeding_type=BreedingType::ordinary;c.age=2;
    for(auto& slot:c.parts)slot={{"A",1.}};
    for(auto& stat:c.base_stats)stat=7;
    return c;
}
void removable_stock() {
    House h;auto old=cat("old");old.age=20;
    h.cats={old,cat("m"),cat("f",Sex::female)};
    Policy p;p.asset_library_initialized=true;
    auto target=profile_from_cat(old,"stock");target.minimum_carriers=2;target.minimum_breeders=2;target.minimum_young=2;p.profiles={target};
    check(asset_removal_blocker(h,p,"old").empty(),"old redundant carrier can leave when two young breeders and a disjoint pair remain");
    for(const auto* room:{"AdventureBox","HousePipe","","R"}) {
        auto away=h;
        away.cats[1].room_id=room;
        away.cats[1].in_adventure_box=away.cats[1].room_id=="R";
        const auto assets=analyze_assets(away,p);
        const auto& profile=assets.at("profiles").at(0);
        check(profile.at("carriers")==2&&profile.at("young_breeders")==1&&profile.at("confirmed_breeders")==2,
              "absent donor cannot fill any stock quota");
        check(!asset_removal_blocker(away,p,"old",&assets).empty(),"absent donor cannot release the last housed backup");
        check(!asset_removal_blocker(away,p,"m",&assets).empty(),"absent donor remains protected");
    }
    check(!asset_removal_blocker(h,p,"m").empty(),"young stock floor protects a young carrier despite surplus total carriers");
    p.profiles[0].minimum_young=0;
    check(!asset_removal_blocker(h,p,"f").empty(),"last female is protected by disjoint pair floor despite enough male breeders");
    h.cats.erase(h.cats.begin());
    check(!asset_removal_blocker(h,p,"m").empty(),"sequential removal rechecks the carrier and breeder floor");
    h.cats={old,cat("m"),cat("f",Sex::female)};p.protected_ids.insert("old");
    check(asset_removal_blocker(h,p,"old")=="manual_lock","manual protection overrides redundant stock");p.protected_ids.clear();
    h.cats[0].skills.insert("Rare");p.valuable_skills.insert("Rare");
    check(asset_removal_blocker(h,p,"old")=="target_skill_donor","valuable skill protection survives stock surplus");p.valuable_skills.clear();
    p.profiles[0].skills.insert("Rare");
    check(!asset_removal_blocker(h,p,"old").empty(),"target skill donor cannot be disposed as a duplicate body");p.profiles[0].skills.clear();
    h.cats[0].parts[0]={{"B",1.}};p.profiles[0].allowed[0].insert("B");
    check(!asset_removal_blocker(h,p,"old").empty(),"sole alternative trait donor is protected even with a complete alternative stock");
    auto visitor=h.cats[0];visitor.id="visitor";visitor.stray=true;
    h.cats.push_back(visitor);
    check(!asset_removal_blocker(h,p,"old").empty(),"A stray cannot replace the last resident donor of an alternative trait");
    h.cats.back().stray=false;
    check(asset_removal_blocker(h,p,"old").empty(),"An adopted duplicate counts toward resident trait stock");
    h.cats.pop_back();
    h.cats[0].parts[0]={{"A",1.}};h.cats[1].parts[0]={{"A",.5},{"C",.5}};h.cats[2].parts[0]={{"A",.5},{"C",.5}};
    check(!asset_removal_blocker(h,p,"old").empty(),"last stable complete carrier is preserved when alternatives are asymmetric");
}
void profiles_and_joint_reset() {
    auto a=cat("a"),b=cat("b");Profile p;p.id="p";p.allowed[0]={"A"};
    a.parts[0]={{"A",.5},{"B",.5}};b.parts[0]={{"C",1.}};
    RuleSet r;r.birth_reset_probability=0.;
    near(predict_profile(a,b,p,r).lower,.25,"asymmetric slots fold into probabilities");
    p.allowed[0]={"A","B"};near(predict_profile(a,b,p,r).lower,.5,"same-slot OR, not AND");
    check(match_profile(a,p).stable_combination,"OR set can cover both sides");
    p.allowed[0]={"A"};check(!match_profile(a,p).stable_combination,"asymmetric carrier is not stable homozygous combination");
    p=profile_from_cat(a,"import");check(p.allowed[0].size()==2,"import preserves both donor alternatives");
    a=cat("a");b=cat("b");p=profile_from_cat(a,"full");r.birth_reset_probability=.2;
    for(auto& pool:r.reset_pools)pool={{"B",1.}};
    auto prediction=predict_profile(a,b,p,r);
    near(prediction.lower,.8+.2/11.,"complete Profile uses one shared reset event");
    check(prediction.exact(),"explicit reset pools give exact model probability");
    r.reset_pools={};prediction=predict_profile(a,b,p,r);
    near(prediction.lower,.8+.2/11.,"unknown reset pool lower bound");near(prediction.upper,1.,"unknown reset pool upper bound");
    r.birth_reset_probability=0.;b.parts[0].clear();prediction=predict_profile(a,b,p,r);
    near(prediction.lower,.5,"unknown parental slot is not silently filled");near(prediction.upper,1.,"unknown slot retains upper bound");
}
void pedigree() {
    std::vector<Ancestor> entries{{"a",{},{},true,{}},{"b",{},{},true,{}},{"c",{},{},true,{}},{"d",{},{},true,{}},
        {"ab1","a","b",false,{}},{"ab2","a","b",false,{}},{"cd","c","d",false,{}},
        {"x","ab1","c",false,{}},{"y","ab2","d",false,{}},{"inbred","ab1","ab2",false,{}}};
    Kinship k(entries);near(*k.between("a","b"),0.,"confirmed unrelated founders");
    near(*k.between("a","ab1"),.25,"parent-child kinship");near(*k.between("ab1","ab2"),.25,"siblings");
    near(*k.between("x","y"),.0625,"first cousins");near(*k.between("inbred","inbred"),.625,"self kinship includes own COI");
    check(!k.between("missing","ab1"),"missing ancestor stays unknown");
    Kinship missing({{"unknown",{},{},false,{}}});check(!missing.between("unknown","unknown"),"unknown founder is not assumed unrelated");
    bool cycle=false;try{Kinship invalid({{"a","b",{},false,{}},{"b","a",{},false,{}}});}catch(const std::runtime_error&){cycle=true;}
    check(cycle,"pedigree cycles rejected");
}
void skills_stats_and_thresholds() {
    RuleSet r;near(r.active_attempt_1(32),1.,"first skill saturation");near(r.active_attempt_2(196),1.,"second skill saturation");near(r.passive_attempt(95),1.,"passive saturation");
    const auto p=predict_skills({"X"},{"Y"},{1.,1.},4);near(p.at("X"),.75,"duplicate draws do not create extra skill copies");
    const auto capped=predict_skills({"X"},{"Y"},{1.,1.},1);near(capped.at("X"),.5,"capacity suppresses further attempts");
    auto a=cat("a"),b=cat("b");b.base_stats[0]=6;near(*predict_all7(a,b,r),.5,"all7 parental stat prediction");
    r.prefer_higher_stats=true;near(*predict_all7(a,b,r),1.,"all7 enhancement is independent");
    a.base_stats[0].reset();check(!predict_all7(a,b,r),"missing stat stays unknown");
}
void protection_and_pairs() {
    auto a=cat("a"),b=cat("b",Sex::female);check(ordinary_pair(a,b,true)==true,"ordinary pair");
    b.retired=true;check(ordinary_pair(a,b,true)==true,"retirement does not imply infertility");
    b.breeding_type=BreedingType::special;check(ordinary_pair(a,b,true)==false,"simplification excludes special type");
    check(!ordinary_pair(a,b,false).has_value(),"unmapped special roles remain unknown when enabled");
    b.breeding_type=BreedingType::unknown;check(!ordinary_pair(a,b,true).has_value(),"unknown is not sterile");
    b=cat("b",Sex::female);auto c=cat("c");c.age=20;
    House h;h.game_build_id="test";h.cats={a,b,c};Policy policy;policy.asset_library_initialized=true;
    Profile p=profile_from_cat(a,"p");policy.profiles={p,profile_from_cat(a,"p2")};
    auto assets=analyze_assets(h,policy);
    check(assets["protected_cats"].contains("a"),"complete carrier protected");
    check(assets["profiles"][0]["maximum_disjoint_ordinary_pairs"]==1,"one female cannot fill two simultaneous pair slots");
    check(assets["profiles"][0]["young_breeders"]==2,"young replacement stock counted separately");
    policy.asset_library_initialized=false;check(analyze_assets(h,policy)["protected_cats"]["a"][0]=="asset_library_not_initialized","uninitialized asset library blocks disposal");
    a.compatibility["b"]=.2;b.compatibility["a"]=.8;h.cats={a,b};RuleSet r;r.game_build_id="test";
    auto report=analyze_breeding(h,Policy{},r,10.);
    near(report["candidates"][0]["compatibility_a_to_b"].get<double>(),.2,"forward compatibility");
    near(report["candidates"][0]["compatibility_b_to_a"].get<double>(),.8,"reverse compatibility is independent");
    check(!report["candidates"][0].contains("all7_inheritance_probability"),"all7 toggle controls output");
}

template<class F> void rejects(F action,const char* message) {
    bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}check(rejected,message);
}
void domain_and_rules() {
    json input={{"snapshot_kind","live_house"},{"game_build_id","test"},{"day",545},{"save_id","save"},{"state_version",12},
        {"source",{{"live_memory",true},{"executable_sha256","fingerprint"}}},
        {"pedigree_metadata",{{"coefficient_semantics_verified",true}}},
        {"pedigree",json::array({{{"id","large"},{"parent_a",nullptr},{"parent_b",nullptr},{"native_inbreeding_coefficient",.2},{"stored_coefficient_raw",.9}}})},
        {"cats",json::array({{{"id","9007199254740993"},{"room_id",nullptr},{"alive",true},{"user_protected",true},
            {"sex_code",44},{"personality",{{"libido_raw",.8},{"sexuality_raw",.33},{"fertility_raw",1.2}}},
            {"relationships",{{"aggression_raw",.4}}},{"lifecycle",{{"age_days",8}}},
            {"physical_parts",json::array({{{"slot","arm_left"},{"part_id",333},{"birth_defect",true}}})}}})}};
    auto h=house_from_json(input);const auto& c=h.cats[0];
    check(c.id=="9007199254740993"&&h.version=="12","snapshot IDs/version retain full integer precision");
    check(c.room_id.empty()&&c.locked&&c.age==8,"actual M0 outside/protection/lifecycle fields import");
    near(*c.libido,.8,"actual libido raw imports");near(*c.fertility,1.2,"actual fertility raw imports");near(*c.aggression,.4,"actual aggression raw imports");
    near(c.parts[5].at("arms:333"),.5,"a missing paired side stays missing");
    check(c.physical_parts.size()==1&&c.defect_parts[5].contains("arms:333"),"physical evidence and defect mass retained");
    check(!h.pedigree[0].own_coi&&h.pedigree[0].native_coi==.2,"native and conservative COI are distinct");
    RuleSet r=rules_from_json({{"game_build_id","test"},{"executable_sha256","fingerprint"},{"sex_codes",{{"44","male"}}}});
    apply_rules(h,r);check(h.cats[0].sex==Sex::male&&h.cats[0].breeding_type==BreedingType::unknown,"explicit sex mapping never guesses orientation");
    auto wrong=r;wrong.game_build_id="other";rejects([&]{apply_rules(h,wrong);},"build mismatch rejected");
    wrong=r;wrong.executable_sha256="other";rejects([&]{apply_rules(h,wrong);},"fingerprint mismatch rejected");
    h.game_build_id.clear();rejects([&]{apply_rules(h,r);},"missing saved build cannot be inferred");
    input["snapshot_kind"]="saved_house_partial";check(!house_from_json(input).pedigree[0].native_coi,"saved raw data cannot activate live coefficient semantics");
    input["cats"][0]["physical_parts"].push_back(input["cats"][0]["physical_parts"][0]);
    rejects([&]{house_from_json(input);},"duplicate actual physical slot rejected");
    rejects([]{policy_from_json({{"profiles",json::array({{{"id","p"},{"minimum_young",-1}}})}});},"negative quotas rejected");
    rejects([]{policy_from_json({{"profiles",json::array({{{"id","p"}},{{"id","p"}}})}});},"duplicate Profile identity rejected");
    rejects([]{policy_from_json({{"valuable_parts",{{"wrong",json::array({"A"})}}}});},"unknown logical slot rejected");
    rejects([]{rules_from_json({{"game_build_id","test"},{"birth_reset_probability",1.1}});},"invalid reset probability rejected");
    rejects([]{rules_from_json({{"game_build_id","test"},{"stat_delta_pool",json::object()}});},"empty stat delta pool rejected");
    rejects([]{rules_from_json({{"game_build_id","test"},{"reset_pools",{{"head",{{"A",-1.}}}}}});},"negative reset weight rejected");
}
void pedigree_native_and_deep() {
    std::vector<Ancestor> entries{{"a",{},{},false,{},0.},{"b",{},{},false,{},0.},
        {"child","a","b",false,{},0.},{"sib","a","b",false,{},0.},{"half","a","outside",false,{},0.}};
    Kinship conservative(entries),native(entries,true);
    check(!conservative.between("child","sib"),"unknown founders do not prove sibling COI");
    near(*native.between("child","sib"),.25,"verified native model can reproduce sibling coefficient");
    near(*native.between("child","half"),.125,"native partial pedigree half siblings");
    check(!conservative.between("a","b"),"raw/native zero does not prove unrelated founders");
    near(*native.between("child","a"),.25,"backcross recomputes parental kinship");
    near(*native.between("a","child"),.25,"kinship symmetric caching");
    std::vector<Ancestor> deep{{"root",{},{},true,{}},{"other",{},{},true,{}}};
    std::string previous="root";
    for(unsigned i=0;i<2200;++i) {const auto id="n"+std::to_string(i);deep.push_back({id,previous,"other",false,{}});previous=id;}
    Kinship k(deep);check(k.between(previous,"other").has_value(),"2200 generation pedigree uses explicit work stacks");
    rejects([]{Kinship k({{"a",{},{},true,{}},{"a",{},{},true,{}}});},"duplicate pedigree node rejected");
}
void joint_skills_disorders_and_selection() {
    auto a=cat("a"),b=cat("b",Sex::female);a.skills={"X"};b.skills={"Y"};
    House h;h.game_build_id="test";h.cats={a,b};
    RuleSet r;r.game_build_id="test";r.birth_reset_probability=0.;
    Profile profile;profile.id="skills";profile.skills={"X","Y"};Policy policy;policy.profiles={profile};
    auto report=analyze_breeding(h,policy,r,196.);
    near(report["candidates"][0]["profile_with_skills_probabilities_given_birth"]["skills"]["value"].get<double>(),.5,"two target skills use joint draws, not product of marginals");
    policy.profiles[0].passives={"P","Q"};h.cats[0].passives={"P"};h.cats[1].passives={"Q"};
    report=analyze_breeding(h,policy,r,196.);
    near(report["candidates"][0]["profile_with_skills_probabilities_given_birth"]["skills"]["value"].get<double>(),0.,"single passive attempt cannot meet two targets");
    near(predict_skills({"X","None"},{"X"},{1.,1.},4).at("X"),1.,"shared parental skill de-duplicated");
    check(predict_skills({},{},{1.},4).empty(),"empty skill pools have no phantom IDs");
    near(predict_skills({"X"},{},{1.},0).at("X"),0.,"zero capacity retains zero probability");
    near(predict_skills({"X"},{"Y"},{1.},4,{"X"},true).at("X"),1.,"target-skill scenario is independently switchable");
    a.disorders={"D"};b.disorders={"E"};r.disorder_inherit_attempt=1.;
    auto disorders=predict_disorders(a,b,0.,r);
    near(disorders["new_disorder_probability"]["value"].get<double>(),0.,"two inherited disorders fill capacity");
    b.disorders={"D"};disorders=predict_disorders(a,b,0.,r);
    near(disorders["inherited_probabilities"]["D"].get<double>(),1.,"duplicate disorders collapse to one slot");
    near(disorders["new_disorder_probability"]["value"].get<double>(),.02,"low COI still has novel disorder risk");
    auto unknown=predict_disorders(a,b,std::nullopt,r);
    near(unknown["new_disorder_probability"]["lower"].get<double>(),.02,"unknown COI lower bound");
    near(unknown["new_disorder_probability"]["upper"].get<double>(),.34,"unknown COI upper bound");
    a.disorders.clear();b.disorders.clear();r.disorder_inherit_attempt=.15;
    near(predict_disorders(a,b,.5,r)["new_disorder_probability"]["value"].get<double>(),.14,"COI affects novel disorders independently");
    auto c=cat("c",Sex::female);c.base_stats.fill(6);h.cats={cat("a"),cat("b",Sex::female),c};policy.profiles.clear();policy.all7=true;
    report=analyze_breeding(h,policy,r,0.);
    check(report["all7_natural_selection"].size()==2&&report["all7_natural_selection"][0]["parent_b"]=="b","natural all7 selection ranks candidates with enhancements off");
    near(report["all7_natural_selection"][1]["conditional_all7_probability"].get<double>(),std::pow(.5,7),"all7 uses seven base stats");
    policy.all7=false;report=analyze_breeding(h,policy,r,0.);check(report["all7_natural_selection"].empty(),"all7 off removes selection pressure");
    r.stat_delta_pool={{-1,.5},{0,.5}};near(*predict_all7(h.cats[0],h.cats[1],r),std::pow(.5,7),"explicit stat-change scenario changes all7 probability");
}
void multiple_profiles_and_special_donors() {
    auto a=cat("a"),b=cat("b",Sex::female);a.parts[0]={{"A",.5},{"B",.5}};b.parts[0]={{"C",1.}};
    Profile pa;pa.id="A";pa.allowed[0]={"A"};Profile pb=pa;pb.id="B";pb.allowed[0]={"B"};
    House h;h.game_build_id="test";h.cats={a,b};Policy p;p.asset_library_initialized=true;p.profiles={pa,pb};
    const auto assets=analyze_assets(h,p);
    check(assets["profiles"][0]["carriers"]==1&&assets["profiles"][1]["carriers"]==1,"conflicting Profiles share a donor as alternatives");
    check(assets["profiles"][0]["stable_carriers"]==0,"asymmetric donor does not claim stable complete Profile");
    check(assets["profiles"][0]["breeder_deficit"]==1&&assets["profiles"][0]["maximum_disjoint_ordinary_pairs"]==0,"counts do not invent a compatible partner");
    check(assets["protected_cats"]["a"].size()>=4,"unique target carrier protected in both Profiles");
    a.sex=Sex::neutral;a.breeding_type=BreedingType::special;a.can_sire=true;a.can_bear=false;a.attracted_to=std::set<Sex>{Sex::female};
    b.breeding_type=BreedingType::special;b.can_sire=false;b.can_bear=true;b.attracted_to=std::set<Sex>{Sex::neutral};
    check(ordinary_pair(a,b,false)==true,"explicit special roles support a reproductive pair");
    b.attracted_to=std::set<Sex>{Sex::male};check(ordinary_pair(a,b,false)==false,"one-way rejection prevents pair");
    b.attracted_to=std::set<Sex>{Sex::neutral};h.cats={a,b};RuleSet r;r.game_build_id="test";
    auto report=analyze_breeding(h,p,r,0.);
    check(report["candidate_count"]==1&&report["candidates"][0]["protected_donor_exception"]==true,"valuable special donors survive simplification in analysis");
    p.profiles.clear();report=analyze_breeding(h,p,r,0.);check(report["candidate_count"]==0,"unprotected special pair filtered when simplification on");
    p.simplify_breeding_types=false;report=analyze_breeding(h,p,r,0.);check(report["candidate_count"]==1,"simplification off restores all-type evaluation");
    a.breeding_eligible.reset();check(!ordinary_pair(a,b,false).has_value(),"unknown eligibility is not false sterility");
    h.cats={cat("male"),cat("female",Sex::female)};p.profiles={profile_from_cat(h.cats[0],"p")};
    h.cats[1].attracted_to=std::set<Sex>{};
    check(analyze_assets(h,p)["profiles"][0]["maximum_disjoint_ordinary_pairs"]==0,"pair stock uses compatible matching, not sex totals");
    h.cats[1].attracted_to.reset();h.cats[1].stray=true;
    const auto stock=analyze_assets(h,p);
    check(stock["profiles"][0]["carriers"]==1&&stock["profiles"][0]["stray_candidate_ids"].size()==1,"unaccepted stray does not fill resident safety stock");
}

void reset_enumeration_and_independent_switches() {
    auto a=cat("a"),b=cat("b");b.parts[0]={{"B",1.}};b.parts[1]={{"B",1.}};
    Profile p;p.id="two";p.allowed[0]={"A"};p.allowed[1]={"A"};RuleSet r;
    for(auto& pool:r.reset_pools) pool={{"B",1.}};
    // Independent oracle: enumerate parental draws and the single shared reset event.
    double enumerated=0.;
    for(int head=0;head<2;++head) for(int body=0;body<2;++body) for(int event=-1;event<11;++event) {
        const bool match_head=head==0&&event!=0,match_body=body==0&&event!=1;
        if(match_head&&match_body) enumerated+=.25*(event==-1?.8:.2/11.);
    }
    near(predict_profile(a,b,p,r).lower,enumerated,"joint reset probability matches exhaustive outcome enumeration");
    r.birth_reset_probability=0.;r.protect_parental_target_mutations=true;
    near(predict_profile(a,b,p,r).lower,1.,"parental target protection scenario is independently switchable");
    p.allowed[0]={"unowned"};near(predict_profile(a,b,p,r).lower,0.,"target scenario never invents an unowned inherited mutation");
    p.allowed[0]={"A"};a.parts[0].clear();
    auto uncertain=predict_profile(a,b,p,r);near(uncertain.lower,0.,"target weighting with missing side stays conservative");near(uncertain.upper,1.,"missing side retains uncertainty under target scenario");
    r.protect_parental_target_mutations=false;r.prefer_higher_stats=true;a.base_stats[0]=6;b.base_stats[0]=6;
    near(*predict_all7(a,b,r),0.,"higher-stat scenario cannot invent seven from both sixes");
    near(r.active_attempt_1(-100.),0.,"negative stimulation clamps first attempt");near(r.passive_attempt(1000.),1.,"passive high stimulation saturates");
    const auto skills=predict_skills({"X"},{},{1.},4,{"unowned"},true);near(skills.at("X"),1.,"target-skill scenario cannot invent an unavailable skill");
}

void native_directional_rejection() {
    auto a=cat("a"),b=cat("b",Sex::female);
    a.compatibility["b"]=.4;b.compatibility["a"]=0.;
    check(ordinary_pair(a,b,true)==false,"native rejection in the reverse direction is not mirrored away");
    b.compatibility["a"]=.2;
    check(ordinary_pair(a,b,true)==true,"positive bidirectional native scores preserve compatible ordinary roles");
    a.compatibility["b"]=-.1;
    check(ordinary_pair(a,b,true)==false,"negative native score has zero Bernoulli acceptance");
}

void beta_weighted_inheritance() {
    BetaInheritance e;
    near(beta_stat_maternal_probability(7,6,e),.5,"beta default stat inheritance is equal");
    e.prefer_higher_stats=true;
    near(beta_stat_maternal_probability(7,6,e),1.,"beta enhancement chooses greater maternal value");
    near(beta_stat_maternal_probability(6,7,e),0.,"beta enhancement chooses greater paternal value");
    check(apply_prefer_higher_stat(-4,-4,-2,true)==-2,"beta enhancement handles signed stats");
    check(apply_prefer_higher_stat(6,6,7,false)==6,"beta default preserves native choice");
    e.prefer_higher_stats=false;
    e.parameters[6]=2.;e.parameters[7]=1.;e.parameters[8]=1.;
    near(beta_stat_maternal_probability(7,6,e),.75,"higher maternal value adds the positive native bias");
    near(beta_stat_maternal_probability(6,7,e),.5,"higher paternal value adds to paternal weight");
    near(beta_stat_maternal_probability(7,7,e),2./3.,"equal stats retain unequal parental weights");
    e.parameters[8]=-1.;
    near(beta_stat_maternal_probability(7,6,e),.5,"negative best bias increases the other weight");
    near(beta_stat_maternal_probability(6,7,e),.75,"negative best bias favors lower maternal value");
    near(beta_parent_probability(0.,0.),.5,"zero total weight uses native fallback");
    near(beta_parent_probability(2.,-1.),.5,"out of range ratio uses native fallback");
    near(beta_parent_probability(std::numeric_limits<double>::infinity(),1.),.5,"NaN ratio uses native fallback");
    near(beta_parent_probability(-1.,-3.),.25,"native normalization does not clip negative weights independently");
    e=BetaInheritance{};
    auto draw=beta_skill_draw({"A","B","C"},{"D"},false,false,e,false);
    near(draw.at("A"),1./6.,"native active draw picks parent before the parent skill");
    near(draw.at("D"),.5,"one-skill donor is not diluted by the other donor pool size");
    draw=beta_skill_draw({"BatteryNuke2","BatteryNuke"},{"Blizzard3"},false,false,e,false);
    near(draw.at("BatteryNuke"),.5,"active upgraded IDs are reduced to their base before donor sampling");
    near(draw.at("Blizzard"),.5,"all trailing active upgrade digits are removed");
    draw=beta_skill_draw({"P2"},{"Q3"},false,false,e,true);
    near(draw.at("P2"),.5,"passive identity is not parsed as an active upgrade string");
    draw=beta_skill_draw({}, {"D"},false,false,e,false);
    near(draw.at(""),.5,"empty parent pool consumes its selection without reroll");
    near(draw.at("D"),.5,"empty donor does not double the other donor chance");
    e.parameters[11]=.4;
    draw=beta_skill_draw({"A"},{"D"},true,false,e,false);
    near(draw.at("A"),.7,"class favor is a separate mixture over parent selection");
    draw=beta_skill_draw({"A"},{"D"},true,true,e,false);
    near(draw.at("A"),.5,"two class donors retain original weights");
    e.parameters[12]=3.;e.parameters[13]=1.;e.parameters[14]=0.;
    draw=beta_skill_draw({"P"},{"Q"},false,false,e,true);
    near(draw.at("P"),.75,"passive selection uses its independent donor weights");
    e.parameters[15]=2.;e.parameters[16]=0.;
    near(beta_part_maternal_probability(false,false,false,false,0.,e),.5,"absent resource definitions receive no mutation bias");
    near(beta_part_maternal_probability(true,false,false,false,0.,e),.75,"maternal non-null mutation definition receives positive bias");
    near(beta_part_maternal_probability(false,false,true,false,0.,e),.25,"paternal mutation bias is symmetric");
    near(beta_part_maternal_probability(true,true,false,false,.5,e),2./3.,"defect bias starts from twice native COI");
    e.parameters[15]=-2.;e.parameters[16]=-1.;
    near(beta_part_maternal_probability(true,false,false,false,0.,e),.25,"negative mutation bias increases opposite parent weight");
    near(beta_part_maternal_probability(false,false,true,true,0.,e),2./3.,"negative paternal defect bias favors maternal part");
    near(beta_part_maternal_probability(true,true,true,false,.5,e),.75,"defect and mutation branches combine before normalization");
    rejects([&]{beta_part_maternal_probability(true,true,true,false,-.1,e);},"invalid physical COI rejected");
    near(beta_new_disorder_attempt(.1,e),.02,"native new disorder floor");
    near(beta_new_disorder_attempt(.5,e),.14,"native COI disorder slope");
    e.suppress_new_disorder=true;
    near(beta_new_disorder_attempt(.5,e),0.,"NoBirthDefects suppresses the new disorder attempt only");
}

void beta_birth_enhancements() {
    const auto rules=rules_from_json({{"game_build_id","27136843"},{"enhancements",{
        {"prefer_target_skills",true},{"target_active_ids",{"A","B"}},{"target_passive_ids",{"P3"}},
        {"protect_parental_target_mutations",true},{"target_mutation_ids",{{"arms",{331,332}}}}}}});
    BetaInheritance environment;
    environment.enhancements=&rules;
    const auto active=beta_skill_draw({"B4","X"},{"A2"},false,false,environment,false);
    near(active.at("A"),.75,"Native non-target draw uses a deterministic normalized parental target");
    near(active.at("B"),.25,"Original target draws keep their native probability");
    const auto foreign=beta_skill_draw({"C"},{"D"},false,false,environment,false);
    near(foreign.at("C"),.5,"Unowned skills are never injected");
    const auto passive=beta_skill_draw({"SkillShare"},{"P3"},false,false,environment,true);
    near(passive.at("P3"),1.,"Target passive preserves the full ID and replaces an empty draw");
    const auto regular=beta_skill_draw({"SkillShare"},{"P3"},false,false,BetaInheritance{},true);
    near(regular.at(""),.5,"Native ordinary passive pool excludes SkillShare");
    const auto parent=json::array({
        {{"slot","arm_left"},{"part_id",331},{"native_index_enabled",true},{"native_definition_type",3},{"birth_defect",false}},
        {{"slot","arm_right"},{"part_id",332},{"native_index_enabled",false},{"native_definition_type",3},{"birth_defect",false}},
        {{"slot","head"},{"part_id",332},{"native_definition_type",3},{"birth_defect",false}}});
    const auto donors=beta_parental_mutation_ids(parent,json::array(),5,rules.target_mutation_ids[5]);
    check(donors==std::set<std::uint32_t>{331},"Protection requires an enabled parental variant on the requested logical slot");
    check(beta_protected_mutation_id({331,332},{332})==332,"Protection retains an original qualifying child target");
    check(beta_protected_mutation_id(donors,{332})==331,"Protection replaces an unowned child target with a parent's valid variant");
    for(unsigned mask=0;mask<8;++mask){
        auto variant=rules;
        variant.game_build_id="27561992";
        variant.prefer_higher_stats=(mask&1)!=0;
        variant.prefer_target_skills=(mask&2)!=0;
        variant.protect_parental_target_mutations=(mask&4)!=0;
        BetaInheritance mode;
        mode.prefer_higher_stats=variant.prefer_higher_stats;
        mode.enhancements=&variant;
        const auto observed_mode=beta_enhancement_settings(variant);
        check(require_beta_enhancement_match({{"birth_enhancements",observed_mode}},variant)==variant.prefer_higher_stats,
            "F3 independent enhancement mask");
        const auto skills=beta_skill_draw({"B4","X"},{"A2"},false,false,mode,false);
        check(skills.contains("A")&&skills.contains("B")&&!skills.contains("Missing"),"F3 parental skill set only");
        check(beta_parental_mutation_ids(parent,json::array(),5,{9999}).empty(),"F3 absent mutation never inserted");
        check(apply_prefer_higher_stat(5,5,7,mode.prefer_higher_stats)==((mask&1)?7:5),"F3 independent base stats");
    }
    const auto observed=beta_enhancement_settings(rules);
    const auto ignored=require_beta_enhancement_match({{"birth_enhancements",observed}},rules);
    check(!ignored,"Target skill and mutation protection work with higher stats disabled");
    auto different=observed;different["target_mutation_ids"]["arms"]={331};
    rejects([&]{require_beta_enhancement_match({{"birth_enhancements",different}},rules);},"Runtime and predicted target lists must match");
}

}
int main(){try{removable_stock();profiles_and_joint_reset();pedigree();skills_stats_and_thresholds();protection_and_pairs();domain_and_rules();pedigree_native_and_deep();joint_skills_disorders_and_selection();multiple_profiles_and_special_donors();reset_enumeration_and_independent_switches();native_directional_rejection();beta_weighted_inheritance();beta_birth_enhancements();
    std::cout<<checks<<" genetics and breeding checks passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
