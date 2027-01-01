#pragma once
#include "autohouse/domain.h"
namespace autohouse::test {
using nlohmann::json;
inline json population_fixture(const RuleSet& rules) {
    json s={{"game_build_id",rules.game_build_id},{"source",{{"executable_sha256",rules.executable_sha256}}},
        {"snapshot_kind","live_house"},{"complete",true},{"save_id","synthetic"},{"day",10},
        {"native_breeding_inputs",{{"complete",true}}},{"food",500},{"food_capacity",500},
        {"native_initial_active_pool",{{"schema",1},{"known",true},{"candidate_ids",{"Flash"}},
          {"selection","D8820 uniform index after excluding existing active IDs"}}},
        {"pedigree_metadata",{{"coefficient_semantics_verified",true}}}};
    for(const std::string id:{"A","B"}) {
        s["rooms"].push_back({{"id",id},{"resident_count",2},{"base_attributes",{{"Stimulation",0.}}},
            {"native_birth_rules",{{"kinship_aversion_effect_enum",39},{"kinship_aversion",0.},{"comfort_multiplier",1.},
                {"comfort_effect_enum",28},{"comfort_multiplier_for_population",1.},{"breed_suppression",false},
                {"prevent_kittens",false},{"allow_gay_kittens",false},{"remove_kitten_limit",false}}},
            {"native_inheritance_rules",{{"schema",1},{"suppress_new_disorder",false},
                {"parameters_at_zero_coi",std::array<double,17>{0.,0.,0.,.15,.15,.02,1.,1.,0.,1.,1.,0.,1.,1.,0.,0.,0.}}}}});
        for(int sex=0;sex<2;++sex) {
            const auto name=id+std::to_string(sex);
            json c={{"id",name},{"room_id",id},{"alive",true},{"breeding_eligible",true},{"age_days",6},
                {"is_kitten",false},{"stray",false},{"parents",{{"parent_a",nullptr},{"parent_b",nullptr}}},
                {"sex_code",sex},{"sex",sex?"female":"male"},{"breeding_type","ordinary"},
                {"fertility",1.},{"base_stats",{7,7,7,7,7,7,7}},{"active_skill_slots",{"Flash"}},
                {"passive_slots",json::array()},{"native_has_class_active",false},{"native_has_class_passive",false}};
            for(const auto* slot:{"head","body","tail","mouth","fur","arm_left","arm_right","leg_left","leg_right",
                                 "eye_left","eye_right","brow_left","brow_right","ear_left","ear_right"})
                c["physical_parts"].push_back({{"slot",slot},{"part_id",1},{"native_definition_type",0},{"birth_defect",false}});
            s["cats"].push_back(c);
            s["pedigree"].push_back({{"id",name},{"native_inbreeding_coefficient",0.},{"confirmed_founder",true}});
        }
    }
    for(auto& x:s["cats"])for(const auto& y:s["cats"])if(x["id"]!=y["id"]) {
        const auto id=y["id"].get<std::string>();
        x["compatibility"][id]=x["sex"]==y["sex"]?0.:1.;
        x["native_pair_kinship"][id]=0.;
    }
    return s;
}
}
