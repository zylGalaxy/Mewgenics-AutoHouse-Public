#include "autohouse/night_observer.h"
#include "autohouse/live_house.h"
#include "autohouse/diagnostics.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/beta_target.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <intrin.h>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <atomic>
#include <mutex>
#include <utility>

namespace autohouse {
namespace {
using CandidateOp=std::uintptr_t (__fastcall*)(std::uintptr_t,std::uintptr_t);
using Generate=std::uintptr_t (__fastcall*)(std::uintptr_t,std::uintptr_t,std::uintptr_t,double,std::uintptr_t);
using Starter=std::uintptr_t (__fastcall*)(std::uintptr_t,std::uintptr_t,std::uintptr_t,std::uintptr_t,std::uintptr_t);
using ChooseStat=int (__fastcall*)(int*,const int*,const int*,double,double,double);
using ActiveDraw=std::uintptr_t (__fastcall*)(std::uintptr_t,std::uintptr_t,std::uintptr_t,double,double,double);
using PassiveDraw=std::uintptr_t (__fastcall*)(std::uintptr_t,std::uintptr_t);
using RefreshAppearance=std::uintptr_t (__fastcall*)(std::uintptr_t);
CandidateOp next_keep{},next_finish{};
Generate next_generate{};
Starter next_starter{};
ChooseStat next_stat{};
ActiveDraw next_active{};
PassiveDraw next_passive{};
RefreshAppearance next_appearance{};
static_assert(baseline_steam_build == beta_build_27561992);

struct SortSite {
    std::uintptr_t rva, return_rva;
    unsigned stolen_bytes;
};
constexpr SortSite keep_site{0x1fada0,0x1f4123,17};
constexpr SortSite finish_site{0x8bbb0,0x1f41e6,15};
constexpr auto refresh_appearance_rva = 0x753690;
bool verified_sort_site(const SortSite& site) {
    const auto& checks = target::native_observation_checks;
    const auto prologue = checks.find(site.rva);
    constexpr std::uintptr_t call_length = 5;
    const auto call = checks.find(site.return_rva - call_length);
    if (prologue == checks.end() || prologue->second.size() != site.stolen_bytes ||
        call == checks.end() || call->second.size() != call_length || call->second.front() != 0xe8)
        return false;
    std::int32_t displacement{};
    std::memcpy(&displacement, call->second.data() + 1, sizeof(displacement));
    return static_cast<std::int64_t>(site.return_rva) + displacement == static_cast<std::int64_t>(site.rva);
}
constexpr std::array<std::uintptr_t,7> stat_return_rvas{0xad88f,0xad8cb,0xad907,0xad943,0xad97f,0xad9bb,0xad9f7};
struct BirthStatScope {
    std::uintptr_t child, parent_a, parent_b;
    std::array<int,7> native_stats{};
    unsigned observed_mask = 0;
};
thread_local BirthStatScope* current_stats{};
struct BirthParentScope {
    std::uintptr_t parent_a, parent_b;
    const std::string* active{};
    const std::string* passive{};
    bool includes(std::uintptr_t parent) const { return parent == parent_a || parent == parent_b; }
};
thread_local BirthParentScope* current_skills{};
thread_local BirthParentScope* current_mutation_parents{};
thread_local nlohmann::json* current_generation{};
thread_local std::uintptr_t current_child{};
thread_local std::optional<nlohmann::json> quota_sample;
thread_local std::uintptr_t observed_list{};
thread_local unsigned kept_prefix{};
std::map<std::uintptr_t,nlohmann::json> generation_inputs;
std::mutex generation_mutex;
MewjectorAPI api{};
std::filesystem::path logs;
std::atomic<unsigned> sequence{0};
std::atomic<bool> observation_ready{false};
std::atomic<bool> enhancement_ready{false};
std::string enhancement_save;
std::string observation_session;
RuleSet enhancements;
std::uintptr_t game_base{};

void publish(nlohmann::json sample) noexcept {
    try {
        const bool enabled = enhancement_ready.load() && sample.at("save_id") == enhancement_save;
        const auto candidate_count = sample.at("candidates").size();
        sample["birth_enhancements"] = beta_enhancement_settings(enhancements,enabled);
        if(enabled && enhancements.prefer_higher_stats) {
            unsigned changed = 0, verified = 0;
            for(const auto& candidate : sample.at("candidates")) {
                const auto& input = candidate.at("native_generation_inputs");
                if(!input.contains("native_stat_inheritance") || input.at("native_stat_inheritance").at("observed_mask") != 0x7f) continue;
                ++verified;
                changed += input.at("native_stat_inheritance").at("original_base_stats") != candidate.at("base_stats");
            }
            sample["stat_enhancement_readback"] = {{"verified_candidates",verified},{"changed_candidates",changed}};
            sample["observer_changed_gameplay"] = changed > 0 ? nlohmann::json(true) :
                (verified == candidate_count ? nlohmann::json(false) : nlohmann::json(nullptr));
        }
        if (enabled && enhancements.prefer_target_skills) {
            unsigned changed = 0;
            for (const auto& candidate : sample.at("candidates"))
                changed += candidate.at("native_generation_inputs").contains("target_skill_replacements");
            sample["skill_enhancement_readback"] = {{"candidates_with_replacements", changed}};
            if (changed) sample["observer_changed_gameplay"] = true;
        }
        if (enabled && enhancements.protect_parental_target_mutations) {
            unsigned changed = 0;
            for (const auto& candidate : sample.at("candidates"))
                changed += candidate.at("native_generation_inputs").contains("target_mutation_replacements");
            sample["mutation_enhancement_readback"] = {{"candidates_with_replacements", changed}};
            if (changed) sample["observer_changed_gameplay"] = true;
        }
        const auto number = ++sequence;
        sample["session_id"] = observation_session;
        sample["observation_sequence"] = number;
        auto filename = "night-candidates-" + observation_session + "-" + std::to_string(number) + ".json";
        std::replace(filename.begin(), filename.end(), ':', '-');
        write_json(logs / filename, sample);
        api.Log("AutoHouse", "Observed native kitten quota: %llu candidates, observation %u.",
            static_cast<unsigned long long>(candidate_count), number);
    } catch (const std::exception& error) { api.Log("AutoHouse", "Night observation unavailable: %s", error.what()); }
    catch (...) { api.Log("AutoHouse", "Night observation unavailable: unknown observation failure."); }
}
__declspec(noinline) std::uintptr_t __fastcall generate(std::uintptr_t child,std::uintptr_t parent_a,
    std::uintptr_t parent_b,double native_coi,std::uintptr_t effect_vector) {
    const bool birth_site = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == game_base + 0xdd4ec;
    const bool observe = birth_site && observation_ready.load();
    bool enhance = false;
    if(birth_site && enhancement_ready.load()) try {
        enhance = read_active_save_id(game_base) == enhancement_save;
    } catch(...) {
        api.Log("AutoHouse","Birth enhancements skipped because the active save identity was unavailable.");
    }
    nlohmann::json input=nullptr;
    if(observe)try {
        bool within_budget;
        {std::lock_guard guard(generation_mutex);within_budget=generation_inputs.size()<1024;}
        if(within_budget)input=read_birth_generation_inputs(game_base,parent_a,parent_b,native_coi,effect_vector);
    } catch(const std::exception& error){api.Log("AutoHouse","Birth input observation unavailable: %s",error.what());}
      catch(...){api.Log("AutoHouse","Birth input observation unavailable.");}
    // Preserve the native return register as well as invoking the original
    // exactly once. The verified DD470 caller does not consume RAX here.
    std::uintptr_t result;
    BirthStatScope stats{child,parent_a,parent_b};
    BirthParentScope skills{parent_a,parent_b};
    if (enhance && enhancements.prefer_target_skills) try {
        if (!enhancements.target_active_ids.empty())
            skills.active = beta_preferred_parental_skill(read_birth_active_slots(parent_a).get<std::vector<std::string>>(),
                read_birth_active_slots(parent_b).get<std::vector<std::string>>(),enhancements.target_active_ids,false);
        if (!enhancements.target_passive_ids.empty())
            skills.passive = beta_preferred_parental_skill(read_birth_passive_ids(parent_a),read_birth_passive_ids(parent_b),
                enhancements.target_passive_ids,true);
    } catch (...) {
        skills.active=nullptr;skills.passive=nullptr;
        api.Log("AutoHouse","Cannot read parental skill enhancement inputs.");
    }
    {
        struct RestoreContext {
            nlohmann::json* previous;std::uintptr_t child;BirthStatScope* stats;BirthParentScope* skills;BirthParentScope* mutations;
            ~RestoreContext(){current_generation=previous;current_child=child;current_stats=stats;current_skills=skills;current_mutation_parents=mutations;}
        } restore{current_generation,current_child,current_stats,current_skills,current_mutation_parents};
        current_generation=input.is_null()?nullptr:&input;current_child=child;
        current_stats=enhance&&enhancements.prefer_higher_stats?&stats:nullptr;
        current_skills=skills.active||skills.passive?&skills:nullptr;
        current_mutation_parents=enhance&&enhancements.protect_parental_target_mutations?&skills:nullptr;
        result=next_generate(child,parent_a,parent_b,native_coi,effect_vector);
    }
    if(observe&&!input.is_null())try{
        if(enhance&&enhancements.prefer_higher_stats)input["native_stat_inheritance"]={{"observed_mask",stats.observed_mask},{"original_base_stats",stats.native_stats}};
        std::lock_guard guard(generation_mutex);generation_inputs.insert_or_assign(child,std::move(input));}
        catch(...){api.Log("AutoHouse","Cannot retain native birth input observation.");}
    return result;
}
__declspec(noinline) int __fastcall choose_stat(int* output,const int* first,const int* second,
    double first_weight,double second_weight,double higher_bias) {
    const auto site = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - game_base;
    const auto original = next_stat(output, first, second, first_weight, second_weight, higher_bias);
    auto* scope = current_stats;
    if(!scope) return original;
    const auto index = std::find(stat_return_rvas.begin(), stat_return_rvas.end(), site);
    if(index == stat_return_rvas.end()) return original;
    const auto slot = static_cast<unsigned>(index - stat_return_rvas.begin());
    const auto offset = 0x6f0 + 4 * slot;
    const auto a = reinterpret_cast<const int*>(scope->parent_a + offset);
    const auto b = reinterpret_cast<const int*>(scope->parent_b + offset);
    if(output != reinterpret_cast<int*>(scope->child + offset) ||
        !((first == a && second == b) || (first == b && second == a))) return original;
    scope->observed_mask |= 1u << slot;
    scope->native_stats[slot] = original;
    *output = apply_prefer_higher_stat(original, *first, *second, true);
    return *output;
}
void prefer_skill(std::uintptr_t output, const std::string* preferred, const std::set<std::string>& targets, bool passive) noexcept {
    if (!preferred) return;
    try {
        const auto selected = read_birth_skill_id(output);
        if (targets.contains(selected)) return;
        using Assign = std::uintptr_t (__fastcall*)(std::uintptr_t,const char*,std::size_t);
        reinterpret_cast<Assign>(game_base+0x52ae0)(output,preferred->data(),preferred->size());
        if (current_generation) (*current_generation)["target_skill_replacements"].push_back(
            {{"passive",passive},{"original_id",selected},{"preferred_id",*preferred}});
    } catch (...) { api.Log("AutoHouse","Cannot apply or observe the inherited target skill."); }
}
__declspec(noinline) std::uintptr_t __fastcall active_draw(std::uintptr_t output,std::uintptr_t first,
    std::uintptr_t second,double first_weight,double second_weight,double class_preference) {
    const auto site = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - game_base;
    const auto result = next_active(output,first,second,first_weight,second_weight,class_preference);
    if ((site==0xadd38||site==0xadd99) && current_skills && result==output && first!=second &&
        current_skills->includes(first) && current_skills->includes(second))
        prefer_skill(output,current_skills->active,enhancements.target_active_ids,false);
    return result;
}
__declspec(noinline) std::uintptr_t __fastcall passive_draw(std::uintptr_t output,std::uintptr_t parent) {
    const auto site = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - game_base;
    const auto result = next_passive(output,parent);
    if (site==0xade9e && current_skills && result==output && current_skills->includes(parent))
        prefer_skill(output,current_skills->passive,enhancements.target_passive_ids,true);
    return result;
}
__declspec(noinline) std::uintptr_t __fastcall refresh_appearance(std::uintptr_t appearance) {
    const auto site = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - game_base;
    if (site==0xaeaa6 && current_mutation_parents && appearance==current_child+0x60) try {
        auto changes=apply_birth_target_mutations(game_base,current_child,
            current_mutation_parents->parent_a,current_mutation_parents->parent_b,enhancements);
        if (current_generation && !changes.empty()) (*current_generation)["target_mutation_replacements"]=std::move(changes);
    } catch (...) { api.Log("AutoHouse","Cannot apply or observe parental mutation protection."); }
    return next_appearance(appearance);
}
__declspec(noinline) std::uintptr_t __fastcall starter(std::uintptr_t output,std::uintptr_t unused,
    std::uintptr_t pool,std::uintptr_t child,std::uintptr_t rng) {
    const bool observe=observation_ready.load()&&current_generation&&current_child==child&&
        reinterpret_cast<std::uintptr_t>(_ReturnAddress())==game_base+0xc7da8;
    nlohmann::json sample=nullptr;
    if(observe)try {
        sample={{"source","C7BE0 post-unlock candidate vector, D8820 uniform index selection"},
            {"candidate_ids",read_birth_skill_vector(pool)},{"existing_active_slots",read_birth_active_slots(child)}};
    }catch(...){api.Log("AutoHouse","Cannot read native initial active pool.");}
    const auto result=next_starter(output,unused,pool,child,rng);
    if(!sample.is_null())try {
        sample["selected_ids"]=read_birth_skill_vector(output);
        (*current_generation)["initial_active_observation"]=std::move(sample);
    }catch(...){api.Log("AutoHouse","Cannot retain native initial active selection.");}
    return result;
}
// The first erase removes the first guaranteed survivor from the shuffled
// rejection list. Capture the intact list before native pruning nulls CatData.
__declspec(noinline) std::uintptr_t __fastcall keep(std::uintptr_t list,std::uintptr_t first) {
    if(observation_ready.load()&&reinterpret_cast<std::uintptr_t>(_ReturnAddress())==game_base+keep_site.return_rva) {
        if(!kept_prefix||observed_list!=list) {
            observed_list=list;kept_prefix=0;quota_sample.reset();
            try {
                std::map<std::uintptr_t,nlohmann::json> inputs;
                {std::lock_guard guard(generation_mutex);inputs.swap(generation_inputs);}
                quota_sample=read_quota_sample(game_base,list,false,inputs);
            }catch(...){api.Log("AutoHouse","Cannot observe shuffled kitten quota");}
        }
        ++kept_prefix;
    }
    return next_keep(list,first);
}
// The separate childless-event shuffle is always reached, including
// below-threshold nights on which the rejection list was cleared.
__declspec(noinline) std::uintptr_t __fastcall finish_candidates(std::uintptr_t events,std::uintptr_t rng) {
    if(observation_ready.load()&&reinterpret_cast<std::uintptr_t>(_ReturnAddress())==game_base+finish_site.return_rva) {
        try {
            const auto list=events-0xf0;
            if(!kept_prefix) {
                std::map<std::uintptr_t,nlohmann::json> inputs;
                {std::lock_guard guard(generation_mutex);inputs.swap(generation_inputs);}
                quota_sample=read_quota_sample(game_base,list,true,inputs);
            } else if(observed_list!=list)quota_sample.reset();
            if(quota_sample) {
                auto& sample=*quota_sample;
                sample["native_kept_prefix"]=kept_prefix?kept_prefix:sample.at("candidates").size();
                publish(std::move(sample));
            }
        } catch(...){api.Log("AutoHouse","Incomplete kitten limit observation");}
        quota_sample.reset();observed_list=0;kept_prefix=0;
    }
    return next_finish(events,rng);
}
}

bool start_night_observer(const MewjectorAPI& loader, const std::filesystem::path& directory,
    const std::filesystem::path& log_directory, const std::string& session_id,
    const std::string& save_id, const RuleSet& configured) {
    const auto config_path = directory / L"night-observation.json";
    bool observe = false;
    if (std::filesystem::exists(config_path)) {
        std::ifstream stream(config_path);
        const auto config = nlohmann::json::parse(stream);
        if (config.at("schema_version") != 1 || !config.at("enabled").is_boolean())
            throw std::runtime_error("Invalid night observation configuration");
        observe = config.at("enabled").get<bool>();
    }
    const bool stats = !save_id.empty() && configured.prefer_higher_stats;
    const bool active = !save_id.empty() && configured.prefer_target_skills && !configured.target_active_ids.empty();
    const bool passive = !save_id.empty() && configured.prefer_target_skills && !configured.target_passive_ids.empty();
    const bool mutations = !save_id.empty() && configured.protect_parental_target_mutations;
    const bool enhance = stats || active || passive || mutations;
    if(!observe && !enhance) return false;
    if (!verify_birth_observation_layout(loader.GetGameBase()))
        throw std::runtime_error("Night observation instructions do not match the target");
    if(observe&&(!verified_sort_site(keep_site)||!verified_sort_site(finish_site)))
        throw std::runtime_error("Unverified native kitten limit calls");
    if (loader.QueryHook(0xad3d0) || (stats && loader.QueryHook(0xac430)) ||
        (active && loader.QueryHook(0xad280)) || (passive && loader.QueryHook(0xac840)) || (mutations && loader.QueryHook(refresh_appearance_rva)) ||
        (observe && (loader.QueryHook(keep_site.rva) || loader.QueryHook(finish_site.rva) || loader.QueryHook(0xd87f0))) ||
        !loader.RegisterName("runtime_observer", "AutoHouseNativeKittenLimit", "AutoHouse"))
        throw std::runtime_error("Duplicate/conflicting native birth hook");
    api = loader;game_base = loader.GetGameBase();logs = log_directory;enhancement_save = save_id;enhancements = configured;
    observation_session = session_id;
    // Whole x64 instructions without RIP-relative operands at the hook entries.
    if (!loader.InstallHook(0xad3d0,15,reinterpret_cast<void*>(generate),reinterpret_cast<void**>(&next_generate),100,"AutoHouseBirthInputObserver"))
        throw std::runtime_error("Cannot install shared native generation hook");
    if(observe&&(!loader.InstallHook(keep_site.rva,keep_site.stolen_bytes,reinterpret_cast<void*>(keep),reinterpret_cast<void**>(&next_keep),100,"AutoHouseNightObserver")||
        !loader.InstallHook(finish_site.rva,finish_site.stolen_bytes,reinterpret_cast<void*>(finish_candidates),reinterpret_cast<void**>(&next_finish),100,"AutoHouseNightObserver")||
        !loader.InstallHook(0xd87f0,15,reinterpret_cast<void*>(starter),reinterpret_cast<void**>(&next_starter),100,"AutoHouseBirthInputObserver")))
        throw std::runtime_error("Cannot install candidate observation");
    if (stats && !loader.InstallHook(0xac430,15,reinterpret_cast<void*>(choose_stat),reinterpret_cast<void**>(&next_stat),100,"AutoHouseBirthStats"))
        throw std::runtime_error("Cannot install native base-stat inheritance hook");
    if (active && !loader.InstallHook(0xad280,15,reinterpret_cast<void*>(active_draw),reinterpret_cast<void**>(&next_active),100,"AutoHouseBirthActive"))
        throw std::runtime_error("Cannot install native active inheritance hook");
    if (passive && !loader.InstallHook(0xac840,15,reinterpret_cast<void*>(passive_draw),reinterpret_cast<void**>(&next_passive),100,"AutoHouseBirthPassive"))
        throw std::runtime_error("Cannot install native passive inheritance hook");
    if (mutations && !loader.InstallHook(refresh_appearance_rva,15,reinterpret_cast<void*>(refresh_appearance),reinterpret_cast<void**>(&next_appearance),100,"AutoHouseBirthMutations"))
        throw std::runtime_error("Cannot install native appearance inheritance hook");
    observation_ready.store(observe);
    enhancement_ready.store(enhance);
    loader.Log("AutoHouse", "Native birth observation=%d, higher stats=%d, target active=%d, target passive=%d, target mutations=%d.",
        observe, stats, active, passive, mutations);
    return observe;
}
}
