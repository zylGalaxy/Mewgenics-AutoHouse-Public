#include "autohouse/planner.h"
#include "autohouse/beta_target.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace autohouse {
namespace {
using Ranked = std::vector<const BirthCandidate*>;

Ranked in_shuffle_order(const Ranked& candidates, const std::vector<std::string>& shuffled_ids) {
    std::map<std::string, const BirthCandidate*> remaining;
    for (const auto* candidate : candidates)
        if (candidate->id.empty() || !remaining.emplace(candidate->id, candidate).second)
            throw std::runtime_error("Duplicate/empty birth candidate");
    if (shuffled_ids.size() != candidates.size())
        throw std::runtime_error("Birth tie permutation does not cover the complete candidate sample");
    Ranked ranked;
    for (const auto& id : shuffled_ids) {
        const auto entry = remaining.find(id);
        if (entry == remaining.end())
            throw std::runtime_error("Birth tie permutation has duplicate/absent candidates");
        ranked.push_back(entry->second);
        remaining.erase(entry);
    }
    return ranked;
}

BirthSelection apply_exemptions(const Ranked& ranked, const std::vector<PlanningRoom>& rooms,
    const char* evidence,unsigned limit=5) {
    std::map<std::string, const PlanningRoom*> room_index;
    for (const auto& room : rooms) {
        if (room.id.empty() || !room_index.emplace(room.id, &room).second)
            throw std::runtime_error("Duplicate/empty selection room");
        if (room.exemption != "limited" && room.exemption != "exempt" && room.exemption != "unknown")
            throw std::runtime_error("Invalid selection exemption state");
        if (room.exemption != "unknown" && room.evidence.empty())
            throw std::runtime_error("Selection exemption lacks evidence or an explicit scenario assumption");
    }
    for (const auto* candidate : ranked)
        if (!room_index.contains(candidate->room_id))
            throw std::runtime_error("Birth candidate references an absent room");
    BirthSelection result{true, {}, evidence};
    for (std::size_t i = 0; i < ranked.size(); ++i) {
        const auto& exemption = room_index.at(ranked[i]->room_id)->exemption;
        if (i >= limit && exemption == "unknown")
            return {false, {}, "A candidate outside the guaranteed places has unknown room exemption"};
        if (i < limit || exemption == "exempt")
            result.retained_ids.push_back(ranked[i]->id);
    }
    return result;
}

Ranked rank_stats(const std::vector<BirthCandidate>& candidates,
    const std::vector<std::string>& shuffled_ids) {
    Ranked all;
    for (const auto& candidate : candidates)
        all.push_back(&candidate);
    auto ranked = in_shuffle_order(all, shuffled_ids);
    const auto sum = [](const BirthCandidate& candidate) {
        // The owning x64 comparator sums seven i32 fields with wrapping ADD,
        // then uses a signed comparison. Avoid undefined signed C++ overflow.
        std::uint32_t value = 0;
        for (const auto stat : candidate.base_stats) value += static_cast<std::uint32_t>(stat);
        return std::bit_cast<std::int32_t>(value);
    };
    std::stable_sort(ranked.begin(), ranked.end(), [&](const auto* a, const auto* b) { return sum(*a) > sum(*b); });
    return ranked;
}
}

unsigned kitten_limit_27561992(std::string_view house,unsigned residents,unsigned count) {
    // house.gon, 1F3F32..1F3F7E. A litter crossing the threshold
    // always fills the remaining places before the declining limit applies.
    unsigned threshold,maximum,minimum;
    if(house=="House1"){threshold=20;maximum=4;minimum=2;}
    else if(house=="House2"){threshold=30;maximum=6;minimum=3;}
    else if(house=="House3"){threshold=50;maximum=10;minimum=5;}
    else throw std::runtime_error("Unknown kitten limit house");
    if(residents>100000||count>100000)throw std::runtime_error("Invalid house population");
    if(residents+count<=threshold)return count;
    const unsigned reduction=(residents+count-threshold)/10;
    const unsigned limit=maximum-std::min(maximum-minimum,reduction);
    return std::min(count,std::max(limit,threshold-std::min(residents,threshold)));
}

BirthSelection select_births_27561992(const std::vector<BirthCandidate>& candidates,
    const std::vector<PlanningRoom>& rooms,const RuleSet& rules,const std::vector<std::string>& shuffled,
    std::string_view house,unsigned residents) {
    if(rules.game_build_id!=beta_build_27561992||rules.executable_sha256!=beta_executable_sha256(beta_build_27561992))
        throw std::runtime_error("Kitten limit requires the matching 27561992 executable");
    Ranked all;
    for(const auto& c:candidates)all.push_back(&c);
    return apply_exemptions(in_shuffle_order(all,shuffled),rooms,"27561992 shuffled quota and room exemption",
        kitten_limit_27561992(house,residents,static_cast<unsigned>(all.size())));
}

BirthSelection select_births_27136843(const std::vector<BirthCandidate>& candidates,
    const std::vector<PlanningRoom>& rooms, const RuleSet& rules,
    const std::vector<std::string>& shuffled_ids) {
    if (rules.game_build_id != beta_build_27136843 || rules.executable_sha256 != beta_executable_sha256(beta_build_27136843))
        throw std::runtime_error("Beta birth selector requires the exact verified executable identity");
    return apply_exemptions(rank_stats(candidates, shuffled_ids), rooms,
        "27136843 static candidate pruning: post-shuffle stable descending base-stat sum; global top five plus exempt lower ranks; night calibration pending");
}

BirthSelection select_births_27215874(const std::vector<BirthCandidate>& candidates,
    const std::vector<PlanningRoom>& rooms, const RuleSet& rules,
    const std::vector<std::string>& stat_shuffled_ids, const std::vector<std::string>& coi_shuffled_ids,
    BirthCoiOrder coi_order) {
    if (!uses_two_pass_selection(rules.game_build_id) || rules.executable_sha256 != beta_executable_sha256(rules.game_build_id))
        throw std::runtime_error("Beta birth selector requires the exact verified executable identity");
    auto ranked = rank_stats(candidates, stat_shuffled_ids);
    const auto remainder_start = ranked.begin() + std::min<std::size_t>(3, ranked.size());
    Ranked remainder;
    if (coi_order == BirthCoiOrder::simulated_complete_sample) {
        // Generating one tie key per child gives both stages stable draws across
        // layouts. Restricting the independent second order gives a uniform
        // permutation of the children that remain after the first stage.
        remainder = in_shuffle_order(ranked, coi_shuffled_ids);
        std::erase_if(remainder, [&](const auto* c) {
            return std::find(ranked.begin(), remainder_start, c) != remainder_start;
        });
    } else {
        remainder = in_shuffle_order(Ranked(remainder_start, ranked.end()), coi_shuffled_ids);
    }
    for (const auto* candidate : remainder) {
        const auto coi = candidate->native_inbreeding_coefficient;
        if (!coi || !std::isfinite(*coi) || *coi < 0. || *coi > 1.)
            return {false, {}, "Missing or invalid native inbreeding coefficient in the second selection pass"};
    }
    std::stable_sort(remainder.begin(), remainder.end(), [](const auto* a, const auto* b) {
        return a->native_inbreeding_coefficient < b->native_inbreeding_coefficient;
    });
    ranked.erase(remainder_start, ranked.end());
    ranked.insert(ranked.end(), remainder.begin(), remainder.end());
    return apply_exemptions(ranked, rooms,
        "Two-pass static candidate pruning: three by descending base-stat sum, then two of the remainder by ascending native COI, then room exemptions; night calibration pending");
}
}
