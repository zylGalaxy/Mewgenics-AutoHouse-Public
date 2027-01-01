#pragma once
#include "autohouse/domain.h"
#include <algorithm>

namespace autohouse {
// A route may combine complementary donors. A slot needs any listed alternative,
// while each named skill is required. Unknown slots never prove availability.
inline std::vector<std::string> missing_donor_targets(const Profile& profile,const std::vector<const Cat*>& donors) {
    std::vector<std::string> missing;
    for(size_t i=0;i<profile.allowed.size();++i)if(!profile.allowed[i].empty()&&
        std::none_of(donors.begin(),donors.end(),[&](const Cat* c){
            for(const auto& [part,mass]:c->parts[i])if(mass>0&&profile.allowed[i].contains(part))return true;
            return false;
        }))missing.push_back(std::string("slot:")+slot_names[i]);
    for(const auto& skill:profile.skills)
        if(std::none_of(donors.begin(),donors.end(),[&](const Cat* c){return c->skills_known&&c->skills.contains(skill);}))
            missing.push_back("active:"+skill);
    for(const auto& skill:profile.passives)
        if(std::none_of(donors.begin(),donors.end(),[&](const Cat* c){return c->passives_known&&c->passives.contains(skill);}))
            missing.push_back("passive:"+skill);
    return missing;
}
}
