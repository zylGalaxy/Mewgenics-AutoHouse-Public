#include "autohouse/actions.h"

namespace autohouse {
ActionPlan plan_cleanup(const House& house, bool cleanup_dead,const Policy& policy,bool cleanup_poop,
    const std::optional<std::set<std::string>>& managed_rooms) {
    ActionPlan plan{house.save_id,house.version,house.day,true,{}};
    plan.game_build_id=house.game_build_id;plan.executable_sha256=house.executable_sha256;
    if (cleanup_dead) for (const auto& cat:house.cats) {
        if (managed_rooms && !managed_rooms->contains(cat.room_id)) continue;
        if (cat.alive==false && !cat.stray && cat.housed() && !cat.disposal_blocked && !cat.locked && !policy.protected_ids.contains(cat.id))
            plan.actions.push_back({"trash:"+cat.id,ActionKind::trash_dead_cat,cat.id,{},{},cat.room_id});
    }
    if (cleanup_poop) for (const auto& [id, pickup] : house.poop_pickups) {
        if (managed_rooms && !managed_rooms->contains(pickup.room_id)) continue;
        if (!pickup.room_id.empty() && !pickup.locked)
            plan.actions.push_back({"poop:"+id,ActionKind::clean_poop,id,{}, {},pickup.room_id});
    }
    return plan;
}
}
