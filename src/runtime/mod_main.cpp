#include "autohouse/diagnostics.h"
#include "autohouse/live_house.h"
#include "autohouse/collection.h"
#include "autohouse/evolution.h"
#include "expedition_controller.h"
#include "house_panel.h"
#include "autohouse/planning_slot.h"
#include "autohouse/night_observer.h"
#include "autohouse/save_observer.h"
#include "autohouse/catalog.h"
#include "autohouse/snapshot.h"
#include "autohouse/management.h"
#include "autohouse/daily_cleanup.h"
#include "autohouse/test_food.h"
#include "autohouse/daily_plan.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/reviewed_plan.h"
#include "autohouse/reviewed_furniture.h"
#include "autohouse/disposition.h"
#include "autohouse/husbandry.h"
#include "autohouse/edition.h"
#include "autohouse/runtime_book.h"
#include "autohouse/runtime_tasks.h"
#include "autohouse/version.h"
#include "mewjector.h"
#include "mew_ui_api.h"
#include <atomic>
#include <string>
#include <memory>
#include <optional>
#include <future>
#include <utility>
#include <fstream>
#include <set>
#include <algorithm>

namespace {
#ifdef AUTOHOUSE_USER_EDITION
constexpr auto edition=autohouse::Edition::user;
constexpr auto log_folder=L"autohouse-user";
#else
constexpr auto edition=autohouse::Edition::developer;
#ifdef AUTOHOUSE_QA_RUNTIME
constexpr auto log_folder=L"autohouse-qa";
#else
constexpr auto log_folder=L"autohouse";
#endif
#endif
constexpr bool developer=edition==autohouse::Edition::developer;
constinit std::atomic<const char*> startup_status{"starting"};

enum class ManagementOrigin { manual, daily_cleanup, daily_moves, daily_disposal, daily_adoption };
struct DailyStockStage {
    ManagementOrigin origin;
    autohouse::DailyStockAction action;
    std::filesystem::path path;
    nlohmann::json journal;
};

struct SceneObserver {
    MewjectorAPI loader;
    std::filesystem::path output;
    bool initialized = false;
    bool house_ready = false;
    void* house_identity = nullptr;
    std::uint64_t generation = 0;
    std::uintptr_t game_base = 0;
    ULONGLONG next_snapshot_tick = 0;
    autohouse::RuntimeSchedule schedule;
    std::vector<std::uint64_t> activity;
    std::filesystem::path plan_record;
    bool strip_management=false;
    bool manual_job=false;
    HWND plan_banner=nullptr;
    std::wstring banner_text;
    std::uint64_t samples=0,probes=0,plans=0,last_capture_ms=0,last_probe_us=0,placement_checks=0;
    nlohmann::json last_snapshot;
    std::unique_ptr<autohouse::Catalog> catalog;
    std::uint64_t snapshot_version = 0;
    bool fields_available = false;
    std::set<std::string> protected_cats, locked_furniture;
    bool explicit_policy = false;
    std::string policy_save_id;
    std::string session_id;
    std::string birth_enhancement_save;
    autohouse::RuleSet birth_enhancements;
    autohouse::TestFood test_food;
    bool published_food_ready=false;
    nlohmann::json player_preview;
    bool management_enabled = false;
    bool expedition_probe = false;
    std::unique_ptr<autohouse::PoolController> expedition_pool;
    autohouse::panel::HousePanel panel;
    autohouse::panel::Highlights highlights;
    nlohmann::json panel_plan;
    nlohmann::json previous_pool;
    nlohmann::json recovery;
    bool recovery_dirty=false;
    nlohmann::json selection;
    bool selection_dirty=false;
    std::string management_save_id;
    bool planner_coordination_enabled = false;
    std::set<std::string> furniture_rooms;
    nlohmann::json furniture_preview,pending_furniture;
    autohouse::RuntimeBook book;
    std::optional<autohouse::ReviewedDiscardBatch> discard_batch;
    nlohmann::json review_request;
    void* review_house=nullptr;
    bool review_invalid=false;
    bool reviewed_batches=false;
    ULONGLONG review_expires=0;
    bool live_disposition_enabled = false;
    bool disposition_preview_only = false;
    DWORD game_thread_id = 0;
    std::set<std::string> handled_requests;
    bool game_writes = false;
    nlohmann::json pending_save_result;
    std::optional<autohouse::PickupBatch> pickups;
    std::optional<autohouse::ReviewedMoveBatch> move_batch;
    std::optional<autohouse::ManagementBatch> stock_batch;
    ULONGLONG next_batch_tick = 0;
    std::string pending_save_id;
    long long pending_save_day = 0;
    ULONGLONG pending_save_after = 0;
    void* pending_save_house = nullptr; // identity comparison only; never dereferenced across ticks
    bool persistence_attempted = false;
    bool discard_refresh=false;
    std::future<nlohmann::json> discard_publication;
    bool discard_food_ready=false;
    ManagementOrigin pending_origin = ManagementOrigin::manual;
    nlohmann::json pending_move_baseline, pending_move_actions;
    nlohmann::json task_config, task_state;
    std::set<std::string> runtime_task_ids;
    bool task_tracking_ready=false;
    autohouse::TaskRosterCache task_cache;
    std::string task_tracking_error;
    std::optional<autohouse::DailyCleanupConfig> daily_cleanup;
    std::filesystem::path daily_cleanup_path;
    nlohmann::json daily_cleanup_journal;
    std::optional<autohouse::DailyPlanConfig> daily_plan;
    std::filesystem::path daily_plan_path;
    std::filesystem::path daily_moves_path;
    nlohmann::json daily_moves_journal;
    std::vector<DailyStockStage> daily_stock_stages;
    ULONGLONG retry_plan_after=0;
    std::future<nlohmann::json> daily_plan_job;
    std::uint64_t daily_plan_version = 0;
    nlohmann::json daily_plan_finished;
};

nlohmann::json read_task_json(const std::filesystem::path& path) {
    if(std::filesystem::file_size(path)>64ull*1024*1024)throw std::runtime_error("Task JSON exceeds 64 MiB");
    std::ifstream stream(path);return nlohmann::json::parse(stream);
}

void observe_runtime_tasks(SceneObserver& observer,nlohmann::json& snapshot) {
    if(observer.task_config.is_null())return;
    const bool scoped=snapshot.at("save_id")==observer.task_config.at("save_id");
    // Partial observations are normal while the scene loads. Keep the durable
    // protections but wait for a complete observation before reporting ready.
    const bool complete=scoped && snapshot.at("complete")==true;
    if(complete && observer.task_tracking_error.empty() &&
        observer.task_cache.needs_refresh(observer.last_snapshot,snapshot))try {
        const auto next=autohouse::observe_runtime_tasks(autohouse::house_from_json(snapshot),observer.task_config,observer.task_state);
        if(next!=observer.task_state)autohouse::write_json(observer.output.parent_path()/L"task-state.json",next);
        // Publish protections only after the complete envelope is on disk.
        observer.task_state=next;observer.runtime_task_ids=autohouse::task_protection(next.at("tasks"));
        observer.task_tracking_ready=true;
    }catch(const std::exception& error) {
        observer.task_tracking_ready=false;observer.task_tracking_error=error.what();
        observer.loader.Log("AutoHouse","Runtime task tracking stopped; live discard for its save is blocked: %s",error.what());
    }
    snapshot["runtime_task_tracking"]={{"in_scope",scoped},{"ready",complete&&observer.task_tracking_ready&&observer.task_tracking_error.empty()},
        {"protected_ids",scoped?observer.runtime_task_ids:std::set<std::string>{}},{"error",observer.task_tracking_error}};
    if(snapshot["runtime_task_tracking"]["ready"]==true)
        snapshot["runtime_task_tracking"]["frontiers"]=autohouse::task_frontiers(observer.task_state.at("tasks"));
}

bool stamp_snapshot(SceneObserver& observer,nlohmann::json& snapshot) {
    snapshot["state_version"] = observer.snapshot_version + 1;
    snapshot["producer"] = {{"version", AUTOHOUSE_VERSION}, {"revision", AUTOHOUSE_REVISION}};
    snapshot["observed_uptime_ms"] = GetTickCount64();
    snapshot["source"]["session_id"] = observer.session_id;
    snapshot["source"]["process_id"] = GetCurrentProcessId();
    snapshot["source"]["freshness_schema"] = 1;
    snapshot["management_ready"] = snapshot.value("management_ready",false)&&observer.management_enabled && snapshot.value("complete", false) &&
        snapshot.value("house_scene_ready", false) &&
        autohouse::management_save_allowed(observer.management_save_id, snapshot.value("save_id", nlohmann::json(nullptr)));
    const bool food_ready=observer.test_food.ready(snapshot);
    if(observer.test_food.enabled&&!food_ready)snapshot["management_ready"]=false;
    snapshot["game_writes"] = observer.game_writes;
    return food_ready;
}

void publish_snapshot(SceneObserver& observer,nlohmann::json snapshot) {
    const bool food_ready=stamp_snapshot(observer,snapshot);
    autohouse::write_json(observer.output.parent_path() / L"live-house.json", snapshot);
    observer.published_food_ready=food_ready;
    ++observer.snapshot_version;
}

void publish_house_heartbeat(const SceneObserver& observer, bool ready) {
    autohouse::write_json(observer.output.parent_path() / L"live-house-heartbeat.json",
        {{"schema_version", 1}, {"session_id", observer.session_id},
         {"state_version", observer.snapshot_version}, {"house_ready", ready},
         {"full_captures",observer.samples},{"activity_checks",observer.probes},{"last_capture_ms",observer.last_capture_ms},
         {"last_probe_us",observer.last_probe_us},{"placement_checks",observer.placement_checks},{"planning_runs",observer.plans},
         {"planning",observer.daily_plan_job.valid()},{"snapshot_policy","on_change"},
         {"test_food_ready",ready && observer.test_food.ready(observer.last_snapshot)}});
}

nlohmann::json capture_house(SceneObserver& observer, void* house) {
    if (GetCurrentThreadId() != observer.game_thread_id || MewUI_GetSceneByName("House") != house || !MewUI_IsSceneReadyForUITick(house))
        throw std::runtime_error("Ready House game thread required");
    const auto started=GetTickCount64();
    ++observer.samples;
    auto snapshot = autohouse::read_live_house_cats(observer.game_base, reinterpret_cast<std::uintptr_t>(house));
    snapshot["house_scene_ready"] = true;
    if (observer.catalog) autohouse::annotate_live_house(snapshot, *observer.catalog);
    const bool matching = observer.explicit_policy && snapshot.at("save_id") == observer.policy_save_id;
    for (auto& cat : snapshot.at("cats")) cat["user_protected"] = matching && observer.protected_cats.contains(cat.at("id").get<std::string>());
    for (auto& item : snapshot.at("furniture")) item["locked"] = matching && observer.locked_furniture.contains(item.at("instance_id").get<std::string>());
    snapshot["protection_source"] = matching ? "AutoHouse snapshot-policy.json for this save" : "AutoHouse default empty policy for this save";
    snapshot["missing_fields"] = autohouse::missing_live_house_fields(snapshot);
    snapshot["complete"] = snapshot["missing_fields"].empty();
    if (snapshot["complete"] == true) snapshot["snapshot_kind"] = "live_house";
    snapshot["planning_ready"] = false;
    snapshot["planning_readiness_reason"] = "Beta candidate generation/competition calibration and M3 native execution policy remain unverified; M1 manual management is independent";
    snapshot["management_ready"] = observer.management_enabled && snapshot.at("complete") == true &&
        autohouse::management_save_allowed(observer.management_save_id, snapshot.at("save_id"));
    snapshot["birth_enhancements"] = autohouse::beta_enhancement_settings(observer.birth_enhancements,
        !observer.birth_enhancement_save.empty() && snapshot.at("save_id") == observer.birth_enhancement_save);
    snapshot["source"]["session_id"] = observer.session_id;
#ifdef AUTOHOUSE_QA_RUNTIME
    if(snapshot.at("save_id")!="autohouseqa03.sav")
        throw std::runtime_error("QA build blocked a different campaign");
#endif
    if(snapshot.at("complete")==true) {
        wchar_t local[32768];
        const auto length=GetEnvironmentVariableW(L"LOCALAPPDATA",local,32768);
        try {
            if(!length||length>=32768)throw std::runtime_error("Missing household ledger directory");
            observer.book.check(std::filesystem::path(local)/L"AutoHouse"/L"verified",edition,snapshot);
        }catch(const std::exception& e){
            snapshot["house_record"]={{"ready",false},{"error",e.what()}};
            snapshot["collection"]={{"ready",false},{"error","Verify household identity first"}};
            snapshot["management_ready"]=false;
            for(auto& c:snapshot.at("cats"))c["disposal_blocked"]=c["user_protected"]=true;
            return snapshot;
        }
        autohouse::observe_collection(snapshot,length && length<32768 ?
            std::filesystem::path(local)/L"AutoHouse"/L"collections" : std::filesystem::path{},
            observer.output.parent_path(), GetTickCount64());
        if(observer.daily_plan)
            autohouse::persist_evolution(snapshot,*observer.daily_plan,length&&length<32768?
                std::filesystem::path(local)/L"AutoHouse"/L"evolution":std::filesystem::path{});
    }
    observe_runtime_tasks(observer,snapshot);
    if((observer.previous_pool.is_object()||observer.recovery.is_object())&&snapshot.at("complete")==true){
        auto next=autohouse::panel::reconcile_interruption(snapshot,observer.previous_pool,observer.recovery);
        if(next.is_object()){
            if(next!=observer.recovery||observer.recovery_dirty){
                try{
                    autohouse::write_json(observer.output.parent_path()/L"expedition-recovery.json",next);
                    observer.recovery_dirty=false;
                }catch(const std::exception& e){
                    if(!observer.recovery_dirty)observer.loader.Log("AutoHouse","Pool reminder write failed: %s",e.what());
                    observer.recovery_dirty=true;
                }
                observer.recovery=next;
            }
            if(!next.at("members").empty()){
                for(const auto& c:next.at("members"))snapshot["pending_returns"].push_back(
                    {{"id",c.at("id")},{"native_id64",c.at("native_id64")},{"room_id",c.at("origin")}});
                snapshot["expedition_recovery"]=std::move(next.at("members"));
            }
        }
    }
    if(observer.selection.is_object()&&snapshot.at("complete")==true){
        auto next=autohouse::panel::follow_selection(snapshot,observer.selection);
        if(next.is_object()){
            if(next!=observer.selection||observer.selection_dirty){
                try{
                    autohouse::write_json(observer.output.parent_path()/L"expedition-selection.json",next);
                    observer.selection_dirty=false;
                }catch(const std::exception& e){
                    if(!observer.selection_dirty)observer.loader.Log("AutoHouse","Selection history write failed: %s",e.what());
                    observer.selection_dirty=true;
                }
                observer.selection=next;
            }
            snapshot["expedition_selection"]=std::move(next);
        }
    }
    if((observer.expedition_probe||(observer.expedition_pool&&observer.expedition_pool->box_transfers()))&&snapshot.at("complete")==true&&snapshot.at("save_id")==autohouse::test_food_save) {
        try {
            auto geometry=autohouse::expedition_geometry(observer.game_base,reinterpret_cast<std::uintptr_t>(house),true);
            snapshot["expedition_box"]=geometry.at("expedition_box");
            snapshot["expedition_box"]["transfer_enabled"]=!observer.expedition_probe;
            geometry["expedition_box"]=snapshot.at("expedition_box");
            geometry["session_id"]=observer.session_id;
            geometry["save_id"]=snapshot.at("save_id");
            geometry["day"]=snapshot.at("day");
            autohouse::write_json(observer.output.parent_path()/L"expedition-geometry.json",geometry);
        }catch(const std::exception& e){observer.loader.Log("AutoHouse","Expedition geometry unavailable: %s",e.what());}
    }
    if(snapshot.at("complete")==true)try{
        const bool scoped=observer.daily_cleanup&&snapshot.at("save_id")==observer.daily_cleanup->save_id;
        const auto day=snapshot.at("day").get<long long>();
        if constexpr(!developer){
            // A user install has no task generator. Carry an existing ledger only
            // when every protected identity can be verified, and pin those cats.
            if(observer.book.ready()&&!observer.book.record().at("tasks").empty()&&observer.task_config.is_null()){
                std::set<std::string> protected_ids;
                for(const auto& row:observer.book.record().at("tasks")){
                    const auto id=row.at("id").get<std::string>();
                    auto& cats=snapshot.at("cats");
                    auto cat=std::find_if(cats.begin(),cats.end(),[&](const auto& c){
                        return c.at("id")==id&&c.at("native_id64")==row.at("native_id64")&&c.at("stray")==false;
                    });
                    if(cat==cats.end())throw std::runtime_error("Cannot verify inherited task identity");
                    (*cat)["user_protected"]=true;
                    protected_ids.insert(id);
                }
                snapshot["runtime_task_tracking"]={{"in_scope",true},{"ready",true},{"protected_ids",protected_ids},
                    {"frontiers",nlohmann::json::array()},{"source","verified_identity_locks"}};
            }
        }
        observer.book.observe(snapshot,scoped&&observer.daily_plan?&*observer.daily_plan:nullptr,
            scoped&&observer.schedule.last_auto==day);
        if(scoped&&observer.book.planned())observer.schedule.last_auto=day;
        snapshot["reviewed_population_enabled"]=observer.reviewed_batches&&scoped;
    }catch(const std::exception& e){
        snapshot["house_record"]={{"ready",false},{"error",e.what()}};
        snapshot["management_ready"]=false;
        for(auto& c:snapshot.at("cats"))c["disposal_blocked"]=c["user_protected"]=true;
    }
    observer.last_capture_ms=GetTickCount64()-started;
    return snapshot;
}

void persist_cleanup_journal(SceneObserver& observer, nlohmann::json journal) {
    autohouse::write_json(observer.daily_cleanup_path, journal);
    observer.daily_cleanup_journal = std::move(journal);
}

void publish_recovered_run(const std::filesystem::path& path, nlohmann::json& journal, nlohmann::json run) {
    if (run.is_null()) return;
    auto updated = journal;
    updated.at("runs").back() = std::move(run);
    autohouse::write_json(path, updated);
    journal = std::move(updated);
}

void publish_management_result(SceneObserver& observer, const nlohmann::json& result, ManagementOrigin origin) {
    if(observer.book.pending())observer.book.finish(result);
    if (origin == ManagementOrigin::daily_cleanup) {
        auto journal = observer.daily_cleanup_journal;
        autohouse::finish_daily_cleanup(journal.at("runs").back(), result, observer.last_snapshot);
        persist_cleanup_journal(observer, std::move(journal));
        return;
    }
    if (origin == ManagementOrigin::daily_moves) {
        auto journal = observer.daily_moves_journal;
        autohouse::finish_daily_moves(journal.at("runs").back(), result);
        autohouse::write_json(observer.daily_moves_path, journal);
        observer.daily_moves_journal = std::move(journal);
        return;
    }
    for (auto& stage : observer.daily_stock_stages) if (stage.origin==origin) {
        auto journal=stage.journal;
        autohouse::finish_daily_stock(journal.at("runs").back(),result,observer.last_snapshot);
        autohouse::write_json(stage.path,journal);
        stage.journal=std::move(journal);
        return;
    }
    const auto directory = observer.output.parent_path();
    // Retain the claim until both the history and the receipt are durable.
    // Never derive file names from a request supplied through the mailbox.
    if (result.contains("request_id") && !observer.management_save_id.empty()) {
        const auto request=read_task_json(directory / L"management-processing.json");
        if (request.value("execute",false) && request.at("request_id")==result.at("request_id") &&
            request.at("save_id")==observer.management_save_id && request.at("actions").is_array() &&
            !request.at("actions").empty()) {
            const auto path=directory/("operations-"+observer.management_save_id+".json");
            auto history=std::filesystem::exists(path) ? read_task_json(path) :
                nlohmann::json{{"save_id",observer.management_save_id},{"runs",nlohmann::json::array()}};
            if(history.at("save_id")!=observer.management_save_id || !history.at("runs").is_array())
                throw std::runtime_error("Review mismatched manual operation history");
            auto& runs=history.at("runs");
            runs.push_back({{"day",request.at("day")},{"request_id",result.at("request_id")},
                {"request",{{"actions",request.at("actions")}}},{"result",result},
                {"status",result.value("success",false)?"completed":"failed"}});
            if(runs.size()>256)runs.erase(runs.begin(),runs.end()-256);
            autohouse::write_json(path,history);
        }
    }
    autohouse::write_json(directory / L"management-result.json", result);
    std::filesystem::remove(directory / L"management-processing.json");
}

void process_management(SceneObserver& observer, void* house, const nlohmann::json* daily_request = nullptr,
    ManagementOrigin origin = ManagementOrigin::manual) {
    if (!observer.pending_save_result.is_null()) return;
    const auto directory = observer.output.parent_path();
    const auto processing = directory / L"management-processing.json";
    if (!daily_request) {
        const auto pending = directory / L"management-request.json";
        if (!std::filesystem::exists(pending) || std::filesystem::exists(processing)) return;
        // Claim before any native call. An interrupted processing file is never replayed.
        std::filesystem::rename(pending, processing);
    }
    nlohmann::json result = {{"success", false}, {"game_writes", false}, {"results", nlohmann::json::array()}};
    bool wrote = false;
    bool explicit_save_requested = false;
    std::string save_id;
    long long day = 0;
    observer.pending_move_baseline=nullptr;observer.pending_move_actions=nullptr;
    nlohmann::json pending_preview;
    try {
        auto request = daily_request ? *daily_request : read_task_json(processing);

        result["request_id"] = request.at("request_id");
        if(request.value("save_house",false)&&(request.contains("selection_context")||request.contains("planner_context")||!request.at("actions").empty()))
            throw std::runtime_error("Save-only request cannot contain gameplay actions or planner contexts");
        save_id = request.at("save_id").get<std::string>();day = request.at("day").get<long long>();
        if (!observer.management_enabled&&!observer.disposition_preview_only) throw std::runtime_error("Management disabled; deploy with EnableManagement");
        if (!autohouse::management_save_allowed(observer.management_save_id, request.at("save_id")))
            throw std::runtime_error("Management deployment is scoped to a different save");
        if (!observer.handled_requests.insert(request.at("request_id").get<std::string>()).second)
            throw std::runtime_error("Request ID already handled in this session");
        if constexpr(!developer) {
            auto previous=std::exchange(observer.player_preview,nlohmann::json(nullptr));
            if(daily_request||request.contains("selection_context")||request.contains("population")||
               request.value("save_house",false)||request.at("actions").empty()||
               !request.at("actions").is_array()||request.at("actions").size()>512||
               request.at("session_id")!=observer.session_id||request.at("state_version")!=observer.snapshot_version)
                throw std::runtime_error("Invalid player request or stale observation");
            const bool rooms=request.contains("planner_context"),furniture=request.contains("furniture_context");
            if(rooms&&furniture)throw std::runtime_error("Mixed player operation");
            for(const auto& action:request.at("actions")){
                const auto kind=action.at("kind").get<std::string>();
                if(rooms?kind!="MoveCat":furniture?(kind!="StoreFurniture"&&kind!="PlaceFurniture"):
                    (kind!="CleanPoop"&&kind!="TrashDeadCat"))
                    throw std::runtime_error("Unsupported player operation");
            }
            auto ticket=request;
            ticket["execute"]=false;
            if(request.at("execute").get<bool>()){
                ticket["request_id"]=ticket.at("player_preview_id");
                ticket.erase("player_preview_id");
                if(furniture)ticket.at("furniture_context").erase("preview_id");
                if(previous!=ticket)throw std::runtime_error("Refresh player preview before confirming");
            }else pending_preview=std::move(ticket);
        }
        // A batch is bound to the exact in-memory publication. The worker
        // sees a value copy. collect() still compares a fresh native capture.
        if(observer.strip_management){
            if(!observer.expedition_pool||!observer.expedition_pool->management_idle()||request.contains("selection_context")||
               request.contains("population")||request.value("save_house",false))
                throw std::runtime_error("Finish selection before management");
            for(const auto& step:request.at("actions")){
                const auto kind=step.at("kind").get<std::string>();
                if(kind!="CleanPoop"&&kind!="TrashDeadCat"&&!(kind=="MoveCat"&&request.contains("planner_context"))&&
                   !((kind=="StoreFurniture"||kind=="PlaceFurniture")&&request.contains("furniture_context")))
                    throw std::runtime_error("Not a menu operation");
            }
            if(request.at("execute")==true)observer.expedition_pool->invalidate_preview();
        }
        const bool population=request.contains("population");
        auto published = (daily_request||population) ? observer.last_snapshot : read_task_json(directory / L"live-house.json");
        if(population)published["state_version"]=observer.snapshot_version;
        if(observer.daily_cleanup&&observer.daily_cleanup->save_id==save_id&&request.at("execute")==true){
            const auto donation=autohouse::donation_review(published,observer.daily_cleanup->donations);
            for(const auto& action:request.at("actions"))
                if((action.at("kind")=="TrashDeadCat"||action.at("kind")=="DiscardLiveCat")&&
                    donation.at("holds").contains(action.at("subject_id").get<std::string>()))
                    throw std::runtime_error("Donation hold requires review");
        }
        if(observer.test_food.enabled&&(!observer.published_food_ready||!observer.test_food.ready(published)))
            throw std::runtime_error("Third-slot test food has not been verified");
        if (daily_request) published["state_version"] = observer.snapshot_version;
        const autohouse::ManagementRead read=[&] {
            auto snapshot = capture_house(observer, house);
            if (!autohouse::management_save_allowed(observer.management_save_id, snapshot.at("save_id")))
                throw std::runtime_error("The active save is outside the management deployment scope");
            return snapshot;
        };
        if(request.contains("population")){
            if(!observer.reviewed_batches||!observer.daily_plan||daily_request||
               !autohouse::permits(edition,"reviewed_batch",autohouse::baseline_steam_build,save_id,"House",true))
                throw std::runtime_error("No reviewed population capability");
            const auto& options=request.at("population");
            if(options.value("cancel",false)){
                observer.book.cancel();observer.review_expires=0;
                result["success"]=true;result["cancelled"]=true;
                publish_management_result(observer,result,origin);return;
            }
            if(!published.value("management_ready",false)||!observer.task_tracking_ready||
               published.contains("expedition_recovery")||!published.value("pending_returns",nlohmann::json::array()).empty())
                throw std::runtime_error("Review current House and outstanding tasks first");
            if(request.at("execute")==true&&(!observer.review_expires||
               GetTickCount64()>std::exchange(observer.review_expires,0ULL)))
                throw std::runtime_error("Population confirmation expired");
            observer.review_expires=0;
            observer.review_invalid=false;
            observer.review_request=request;
            observer.review_house=house;
            observer.book.start(std::move(published),*observer.daily_plan,request);
            return;
        }
        if(observer.disposition_preview_only){
            result=autohouse::preview_single_resident(request,published,read);
            publish_management_result(observer,result,origin);
            return;
        }
        const autohouse::ManagementApply apply=[&](const nlohmann::json& action) {
                if(action.at("kind")=="DiscardLiveCat"&&!observer.task_config.is_null()&&request.at("save_id")==observer.task_config.at("save_id")) {
                    if(!observer.task_tracking_ready||!observer.task_tracking_error.empty())throw std::runtime_error("Runtime task protection is unavailable; live discard is blocked");
                    if(observer.runtime_task_ids.contains(action.at("subject_id").get<std::string>()))throw std::runtime_error("Actual runtime task participant is protected independently of request context");
                }
                if (!wrote) {
                    const auto blocker = autohouse::native_save_blocker(autohouse::read_save_on_quit_observation(observer.game_base));
                    if (!blocker.empty()) throw std::runtime_error("Management cannot persist in the current native context: " + blocker);
                }
                wrote = true;
                observer.game_writes = true;
                autohouse::apply_live_house_action(observer.game_base, reinterpret_cast<std::uintptr_t>(house), action);
            };
        const auto run_stock_or_manual=[&](autohouse::ManagementRunner runner) {
            if(request.at("execute")!=true || request.at("actions").size()<2) {
                result=runner(request,published,read,apply);
                return false;
            }
            auto preview=request;
            preview["execute"]=false;
            result=runner(preview,published,read,apply);
            if(result.at("success")!=true) return false;
            result["success"]=false;
            result["preview_only"]=false;
            observer.stock_batch.emplace(autohouse::ManagementBatch{request,published,runner});
            observer.next_batch_tick=GetTickCount64()+200;
            observer.pending_save_result=std::move(result);
            observer.pending_save_id=std::move(save_id);
            observer.pending_save_day=day;
            observer.pending_save_house=house;
            observer.pending_origin=origin;
            observer.persistence_attempted=false;
            return true;
        };
        if(request.contains("furniture_context")) {
            if(request.at("schema_version")!=1||daily_request||request.contains("planner_context")||request.contains("selection_context")||
                request.value("save_house",false)||observer.furniture_rooms.empty()||request.at("actions").size()!=1||
                !request.at("actions").is_array()||!request.at("execute").is_boolean()||
                request.at("session_id")!=observer.session_id||request.at("state_version")!=observer.snapshot_version||
                published.at("state_version")!=observer.snapshot_version||published.at("save_id")!=save_id||
                published.at("day")!=day||published.at("management_ready")!=true)
                throw std::runtime_error("Invalid or stale reviewed furniture request");
            const auto actual=read();
            if(!autohouse::same_gameplay_observation(published,actual)||actual.at("management_ready")!=true)
                throw std::runtime_error("Furniture snapshot changed");
            const auto& action=request.at("actions").at(0);
            const auto expected=autohouse::review_furniture_step(actual,action,observer.furniture_rooms);
            const bool execute=request.at("execute").get<bool>();
            result["preview_only"]=!execute;
            result["action"]=action;
            result["food_capacity_after"]=expected.at("food_capacity");
            if(!execute) {
                observer.furniture_preview={{"action",action},{"version",observer.snapshot_version},{"id",request.at("request_id")}};
                result["success"]=true;
            } else {
                const auto preview=std::exchange(observer.furniture_preview,nlohmann::json(nullptr));
                if(preview.is_null()||preview.at("version")!=observer.snapshot_version||preview.at("action")!=action||
                    preview.at("id")!=request.at("furniture_context").at("preview_id"))
                    throw std::runtime_error("Furniture execution requires a fresh matching preview");
                const auto blocker=autohouse::native_save_blocker(autohouse::read_save_on_quit_observation(observer.game_base));
                if(!blocker.empty())throw std::runtime_error("Furniture save blocked: "+blocker);
                observer.pending_furniture=expected;
                wrote=observer.game_writes=true;
                autohouse::apply_furniture_action(observer.game_base,reinterpret_cast<std::uintptr_t>(house),actual,action);
                result["success"]=true;
                result["requires_furniture_readback"]=true;
            }
        }else if(request.contains("selection_context")) {
            if(request.at("execute")==true){
                if(request.at("actions").size()!=1||!request.at("selection_context").contains("managed_rooms"))
                    throw std::runtime_error("Only individually reviewed live dispositions are enabled");
            }
            if(!observer.live_disposition_enabled)throw std::runtime_error("Live disposition is independently disabled");
            if(request.contains("planner_context"))throw std::runtime_error("Mixed disposition/movement request is not supported");
            if(run_stock_or_manual(autohouse::run_disposition_request)) return;
        }else if(request.contains("planner_context")) {
            if(!observer.planner_coordination_enabled)throw std::runtime_error("Reviewed planner coordination is disabled");
            const bool batch=request.at("execute")==true && request.at("actions").size()>1;
            auto checked=request;
            if(batch) checked["execute"]=false;
            result=autohouse::run_reviewed_move_plan(checked,published,read,apply);
            if (origin == ManagementOrigin::daily_moves) result["scope"] = "save-scoped daily resident moves";
            if(batch && result.at("success")==true) {
                result["preview_only"]=false;
                result["success"]=false;
                result["execution"]={{"success",false},{"results",nlohmann::json::array()}};
                observer.pending_move_baseline=published;
                observer.pending_move_actions=nlohmann::json::array();
                observer.pending_save_result=std::move(result);
                observer.pending_save_id=std::move(save_id);
                observer.pending_save_day=day;
                observer.pending_save_house=house;
                observer.pending_origin=origin;
                observer.persistence_attempted=false;
                observer.move_batch.emplace(autohouse::ReviewedMoveBatch{request});
                observer.next_batch_tick=GetTickCount64()+200;
                return;
            }
            if(wrote) {
                observer.pending_move_baseline=published;
                observer.pending_move_actions=nlohmann::json::array();
                if(result.contains("execution"))for(const auto& step:result["execution"]["results"])if(step.value("success",false))
                    for(const auto& action:request.at("actions"))if(action.at("id")==step.at("action_id"))observer.pending_move_actions.push_back(action);
            }
        }else if((origin == ManagementOrigin::daily_cleanup || origin == ManagementOrigin::manual) && request.at("execute") == true &&
            request.at("actions").size() > 1 && std::all_of(request.at("actions").begin(),
                request.at("actions").end(), [](const auto& a){return a.at("kind") == "CleanPoop" || a.at("kind")=="TrashDeadCat";})) {
            auto preview = request;
            preview["execute"] = false;
            result = autohouse::run_management_request(preview,published,read,apply);
            if (result.at("success") == true) {
                result["success"] = false;
                result["preview_only"] = false;
                observer.pickups.emplace(published,request.at("actions"));
                observer.next_batch_tick=GetTickCount64()+200;
                result["cleanup_batch"]=true;
                observer.pending_save_result = std::move(result);
                observer.pending_save_id = std::move(save_id);
                observer.pending_save_day = day;
                observer.pending_save_house = house;
                observer.pending_origin = origin;
                observer.persistence_attempted = false;
                return;
            }
        }else if(run_stock_or_manual(autohouse::run_management_request)) return;
        if(request.value("save_house",false)) {
            result["save_only_request"]=true;
            if(result.value("success",false)&&request.at("execute")==true) {
                const auto blocker=autohouse::native_save_blocker(autohouse::read_save_on_quit_observation(observer.game_base));
                if(!blocker.empty())throw std::runtime_error("Native save-only request is blocked: "+blocker);
                explicit_save_requested=true;
            }
        }
        if (result.value("game_writes", false)) {
            // Publish before acknowledging: even a no-op or partial failure must
            // invalidate its preview and expose the observed state to callers.
            auto refreshed = capture_house(observer, house);
            publish_snapshot(observer, refreshed);
            observer.last_snapshot = std::move(refreshed);
            result["published_state_version"] = observer.snapshot_version;
        }
    } catch (const std::exception& error) { result["success"] = false; result["error"] = error.what(); }
    result["game_writes"] = wrote; // Guard preflight can reject before a native action is attempted.
    if (wrote||explicit_save_requested) {
        observer.pending_save_result = std::move(result);
        observer.pending_save_id = std::move(save_id);observer.pending_save_day = day;
        observer.pending_save_house = house;observer.pending_save_after = GetTickCount64() + 250;
        observer.persistence_attempted = false;
        observer.pending_origin = origin;
        return; // Keep the claim until deferred removals and guarded save complete.
    }
    if constexpr(!developer)if(result.value("success",false)&&!pending_preview.is_null())
        observer.player_preview=std::move(pending_preview);
    publish_management_result(observer, result, origin);
    observer.next_snapshot_tick = 0; // publish refreshed state after both success and partial failure
}

void process_daily_cleanup(SceneObserver& observer, void* house) {
    if (!observer.daily_cleanup || !observer.pending_save_result.is_null()) return;
    publish_recovered_run(observer.daily_cleanup_path, observer.daily_cleanup_journal,
        autohouse::recover_daily_cleanup(observer.daily_cleanup_journal, observer.last_snapshot));
    const auto directory = observer.output.parent_path();
    if (std::filesystem::exists(directory / L"management-request.json") ||
        std::filesystem::exists(directory / L"management-processing.json")) return;
    const auto run = autohouse::prepare_daily_cleanup(*observer.daily_cleanup, observer.daily_cleanup_journal,
        observer.last_snapshot, observer.snapshot_version, observer.daily_plan ? &*observer.daily_plan : nullptr);
    if (run.is_null() || (!run.at("request").at("actions").empty() &&
        !autohouse::native_save_blocker(autohouse::read_save_on_quit_observation(observer.game_base)).empty()))
        return;
    auto journal = observer.daily_cleanup_journal;
    journal.at("runs").push_back(run);
    if(run.at("request").at("actions").empty()){
        // Empty cleanup has no native call or save to validate. Use the same
        // stable observation and normal journal verifier, without recapturing it.
        const auto& request=run.at("request");
        autohouse::finish_daily_cleanup(journal.at("runs").back(),
            {{"request_id",request.at("request_id")},{"success",true},{"preview_only",false},
             {"game_writes",false},{"actions",nlohmann::json::array()},{"results",nlohmann::json::array()}},
            observer.last_snapshot);
        persist_cleanup_journal(observer,std::move(journal));
        return;
    }
    persist_cleanup_journal(observer, std::move(journal));
    process_management(observer, house, &run.at("request"), ManagementOrigin::daily_cleanup);
}

bool process_daily_stock(SceneObserver& observer,void* house) {
    if (observer.daily_stock_stages.empty()) return true;
    if (!observer.pending_save_result.is_null() ||
        !autohouse::daily_plan_after_cleanup(observer.last_snapshot,observer.daily_cleanup_journal)) return false;
    const auto directory=observer.output.parent_path();
    if (std::filesystem::exists(directory/L"management-request.json") ||
        std::filesystem::exists(directory/L"management-processing.json")) return false;
    for (auto& stage : observer.daily_stock_stages) {
        publish_recovered_run(stage.path, stage.journal, autohouse::recover_daily_stock(stage.journal, observer.last_snapshot));
        if (autohouse::daily_stock_ready(stage.journal, observer.last_snapshot)) continue;
        auto observed=observer.last_snapshot;
        observed["state_version"]=observer.snapshot_version;
        const auto run=autohouse::prepare_daily_stock(*observer.daily_plan,stage.journal,observed,stage.action);
        if (run.is_null() || (!run.at("request").at("actions").empty() &&
            !autohouse::native_save_blocker(autohouse::read_save_on_quit_observation(observer.game_base)).empty())) return false;
        auto journal=stage.journal;
        journal.at("runs").push_back(run);
        autohouse::write_json(stage.path,journal);
        stage.journal=std::move(journal);
        process_management(observer,house,&run.at("request"),stage.origin);
        return false; // Re-observe after this stage before selecting dependent actions.
    }
    return true;
}

void plan_notice(SceneObserver& observer,bool active,std::wstring message={}) {
    if(message.empty())message=observer.manual_job?L"分房预览中…":L"今日分房中…";
    HWND owner=GetForegroundWindow();
    DWORD pid=0;
    if(owner)GetWindowThreadProcessId(owner,&pid);
    auto& banner=observer.plan_banner;
    if(banner&&(!active||pid!=GetCurrentProcessId()||GetWindow(banner,GW_OWNER)!=owner)){
        DestroyWindow(banner);banner=nullptr;
    }
    if(!active||pid!=GetCurrentProcessId()||(banner&&message==observer.banner_text))return;
    RECT client{};POINT anchor{};
    if(!GetClientRect(owner,&client)||client.right<480)return;
    const bool compact=client.right==1280&&client.bottom==720;
    anchor.x=compact?919:(client.right-autohouse::panel::width)/2;anchor.y=compact?106:8;
    if(!ClientToScreen(owner,&anchor))return;
    if(!banner)banner=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_LAYERED|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT,
        L"STATIC",L"AutoHouse",WS_POPUP,anchor.x,anchor.y,autohouse::panel::width,
        autohouse::panel::banner_height,owner,nullptr,GetModuleHandleW(nullptr),nullptr);
    observer.banner_text=message;
    if(banner&&!autohouse::panel::show_banner(banner,anchor,message,compact)){
        DestroyWindow(banner);banner=nullptr;
    }
}
void process_daily_plan(SceneObserver& observer, void* house) {
    if (!observer.daily_plan || !observer.pending_save_result.is_null()) return;
    if(observer.daily_plan_job.valid())return;
    const auto& snapshot = observer.last_snapshot;
    if (!observer.daily_plan_finished.is_null()) {
        if (observer.daily_plan_version == observer.snapshot_version &&
            autohouse::daily_plan_after_cleanup(snapshot, observer.daily_cleanup_journal)) {
            observer.daily_plan_finished["daily_context"]["trigger"]=observer.manual_job?"manual":"daily";
            observer.daily_plan_finished["daily_context"]["cleanup_verified_day"]=snapshot.at("day");
            observer.daily_plan_finished["daily_context"]["cleanup_status"]=observer.daily_cleanup_journal.at("runs").back().at("status");
            auto observed = snapshot;
            observed["state_version"] = observer.snapshot_version;
            const auto run = observer.manual_job?nlohmann::json(nullptr):autohouse::prepare_daily_moves(*observer.daily_plan, observer.daily_moves_journal,
                observed, observer.daily_plan_finished);
            if (!run.is_null()) {
                const auto directory = observer.output.parent_path();
                if (std::filesystem::exists(directory / L"management-request.json") ||
                    std::filesystem::exists(directory / L"management-processing.json") ||
                    (!run.at("request").at("actions").empty() &&
                        !autohouse::native_save_blocker(autohouse::read_save_on_quit_observation(observer.game_base)).empty()))
                    return;
                observer.daily_plan_finished["daily_context"]["execution_authorized"] = true;
            }
            autohouse::write_json(observer.daily_plan_path, observer.daily_plan_finished);
            try {
                const auto& preview=observer.daily_plan_finished.at("action_preview");
                observer.panel_plan={{"session_id",observer.session_id},{"save_id",snapshot.at("save_id")},
                    {"day",snapshot.at("day")},{"state_version",observer.snapshot_version},{"moves",preview.at("actions")}};
            } catch(...) {observer.panel_plan=nullptr;}
            if (!run.is_null()) {
                auto journal = observer.daily_moves_journal;
                journal.at("runs").push_back(run);
                autohouse::write_json(observer.daily_moves_path, journal);
                observer.daily_moves_journal = std::move(journal);
                observer.daily_plan_finished = nullptr;
                process_management(observer, house, &run.at("request"), ManagementOrigin::daily_moves);
                return;
            }
        }
        observer.daily_plan_finished = nullptr;
    }
    const auto day=snapshot.at("day").get<std::int64_t>();
    auto& cadence=observer.schedule;
    if (!cadence.should_plan(day,observer.daily_plan->auto_plan_once_per_day)||
        !autohouse::daily_plan_after_cleanup(snapshot, observer.daily_cleanup_journal)) return;
    if(!cadence.manual&&GetTickCount64()<observer.retry_plan_after){
        observer.next_snapshot_tick=std::min<ULONGLONG>(observer.next_snapshot_tick,observer.retry_plan_after);
        return;
    }
    observer.manual_job=cadence.manual;
    cadence.manual=false;
    plan_notice(observer,true);

    // The async job owns the input snapshot and reads only immutable settings
    // and catalog. It never calls the game adapter or waits on the game tick.
    auto observed = snapshot;
    observed["state_version"] = observer.snapshot_version;
    observer.daily_plan_job = std::async(std::launch::async, [observed = std::move(observed),
        settings = &*observer.daily_plan, catalog = observer.catalog.get(),manual=observer.manual_job,record=observer.plan_record] {
        nlohmann::json result;
        bool started=false;
        try {
            autohouse::PlanningSlot slot;
            if(!manual)autohouse::write_json(record,{{"schema_version",1},{"save_id",observed.at("save_id")},
                {"game_build_id",observed.at("game_build_id")},{"day",observed.at("day")}});
            started=true;
            result=autohouse::build_daily_plan(observed, *settings, *catalog);
            if(result.contains("final_selection")&&result.at("final_selection").value("selected_layout","")=="original")
                result["planning_outcome"]="keep_original";
        } catch (const autohouse::PlanningBusy&) {
            result={{"status","planning_busy"}};
        } catch (const std::exception& error) {
            result={{"status","daily_planning_failed"},{"error",error.what()}};
        }
        result["search_started"]=started;
        result["observation_day"]=observed.at("day");
        if(!result.contains("save_id")){
            result["schema_version"]=1;result["save_id"]=observed.at("save_id");
            result["day"]=observed.at("day");result["state_version"]=observed.at("state_version");
            result["source_session_id"]=observed.at("source").at("session_id");result["game_writes"]=false;
        }
        return result;
    });
    observer.daily_plan_version = observer.snapshot_version;
}

void collect_review(SceneObserver& observer,void* house,bool ready){
    if(!ready||house!=observer.review_house)observer.review_invalid=true;
    if(!observer.book.finished())return;
    const auto& request=observer.review_request;
    using nlohmann::json;
    json result={{"schema_version",1},{"request_id",request.at("request_id")},{"success",false},
        {"game_writes",false},{"results",json::array()},{"preview_only",request.at("execute")==false}};
    try{
        json live;
        if(!observer.review_invalid){
            live=capture_house(observer,house);
            live["state_version"]=observer.snapshot_version;
            if(!live.value("management_ready",false)||!observer.task_tracking_ready||
               live.contains("expedition_recovery")||!live.value("pending_returns",json::array()).empty())
                throw std::runtime_error("Population protection changed during review");
        }
        auto prepared=observer.book.collect(live);
        if(request.at("execute")==true){
            result["actions"]=prepared.at("actions");
            observer.discard_batch.emplace(autohouse::ReviewedDiscardBatch{std::move(prepared),std::move(live)});
            observer.pending_save_result=std::move(result);
            observer.pending_save_id=request.at("save_id").get<std::string>();
            observer.pending_save_day=request.at("day").get<long long>();
            observer.pending_save_house=house;
            observer.pending_origin=ManagementOrigin::manual;
            observer.persistence_attempted=false;
            observer.next_batch_tick=GetTickCount64()+50;
            return;
        }
        result["actions"]=prepared.at("actions");
        result["population_preview"]=std::move(prepared);
        result["success"]=true;
        observer.review_expires=GetTickCount64()+60000;
    }catch(const std::exception& e){
        if(observer.book.computing()){
            try{observer.book.collect(nullptr);}catch(...){}
        }
        observer.book.cancel();
        result["error"]=e.what();
    }
    publish_management_result(observer,result,ManagementOrigin::manual);
}
void advance_batch(SceneObserver& observer, void* house, bool ready) {
    auto& result = observer.pending_save_result;
    try {
        if (!ready || house != observer.pending_save_house || GetCurrentThreadId() != observer.game_thread_id)
            throw std::runtime_error("Lost ready House during batch");
        const auto base = observer.game_base;
        const auto scene = reinterpret_cast<std::uintptr_t>(house);
        const auto apply=[&](const nlohmann::json& action) {
            if(action.at("kind")=="DiscardLiveCat" && !observer.task_config.is_null() &&
                observer.pending_save_id==observer.task_config.at("save_id").get<std::string>() &&
                (!observer.task_tracking_ready || !observer.task_tracking_error.empty() ||
                 observer.runtime_task_ids.contains(action.at("subject_id").get<std::string>())))
                throw std::runtime_error("Runtime task protection blocks disposition");
            const auto blocker = autohouse::native_save_blocker(autohouse::read_save_on_quit_observation(base));
            if (!blocker.empty()) throw std::runtime_error("Batch blocked: " + blocker);
            observer.game_writes = true;
            autohouse::apply_live_house_action(base,scene,action);
        };
        const auto read=[&] {
            auto current = capture_house(observer,house);
            if (current.at("save_id")!=observer.pending_save_id || current.at("day")!=observer.pending_save_day ||
                current.at("source").at("session_id")!=observer.session_id)
                throw std::runtime_error("Batch identity changed");
            return current;
        };
        if(observer.discard_batch){
            if(!observer.discard_batch->tick(result,read(),apply))return;
        } else if(observer.stock_batch) {
            if(!observer.stock_batch->tick(result,read,apply)) return;
        } else if(observer.move_batch) {
            if(!observer.move_batch->tick(observer.pending_move_baseline,observer.pending_move_actions,
                result,read,apply)) return;
        } else {
            const auto placed=autohouse::read_placed_pickups(base,scene,observer.pending_save_id,observer.pending_save_day);
            nlohmann::json current;
            if(observer.pickups->needs_cats(result.at("actions"))) current=read();
            if(!observer.pickups->tick(placed,result,apply,current.is_null()?nullptr:&current)) return;
        }
        result["success"] = true;
    } catch (const std::exception& error) {
        result["success"] = false;
        result["error"] = error.what();
        observer.persistence_attempted = true; // No save on an interrupted batch.
    }
    observer.pickups.reset();
    observer.move_batch.reset();
    observer.stock_batch.reset();
    observer.discard_batch.reset();
    observer.pending_save_after = GetTickCount64() + 250;
}

void process_pending_save(SceneObserver& observer, void* house, bool ready) {
    if (observer.pending_save_result.is_null()) return;
    if (ready && GetTickCount64() < observer.pending_save_after) return;
    auto& result = observer.pending_save_result;
    if (!observer.persistence_attempted) {
        observer.persistence_attempted = true; // Never repeat the native save if result publication fails.
        try {
            if (!ready || house != observer.pending_save_house)
                throw std::runtime_error("House left before pending persistence");
            const auto current = capture_house(observer, house);
            if (current.at("save_id") != observer.pending_save_id || current.at("day") != observer.pending_save_day)
                throw std::runtime_error("Save/day changed before pending persistence");
            if (!observer.pending_move_baseline.is_null() &&
                autohouse::verify_reviewed_move_transition(observer.pending_move_baseline,current,observer.pending_move_actions,true).at("success")!=true)
                throw std::runtime_error("Move transition changed before save");
            if ((observer.pending_origin == ManagementOrigin::daily_cleanup || result.value("cleanup_batch",false)) &&
                (!current.value("complete",false) || !autohouse::cleanup_postconditions(current,result.at("actions"))))
                throw std::runtime_error("Cleanup not confirmed before save");
            if(!observer.pending_furniture.is_null()) {
                if(result.at("success")!=true)throw std::runtime_error("Unconfirmed native furniture call");
                autohouse::verify_furniture_step(observer.pending_furniture,current);
                result["requires_furniture_readback"]=false;
                result["furniture_verified"]=true;
            }
            result["persistence"] = autohouse::request_native_house_save(observer.game_base);
            if(observer.book.pending()){
                observer.discard_refresh=true;
                observer.pending_save_after=GetTickCount64()+120;
                return;
            }
            auto refreshed = capture_house(observer, house);
            publish_snapshot(observer, refreshed);observer.last_snapshot = std::move(refreshed);
            result["published_state_version"] = observer.snapshot_version;
        } catch (const std::exception& error) {
            result["success"] = false;result["error"] = std::string("Management changed memory; persistence failed: ") + error.what();
            result["persistence"] = {{"status", "failed_or_not_requested"}, {"error", error.what()}, {"disk_readback_verified", false}};
        }
    }
    if(std::exchange(observer.discard_refresh,false)){
        try {
            if(!ready||house!=observer.pending_save_house)throw std::runtime_error("House left after discard save");
            auto refreshed=capture_house(observer,house);
            if(refreshed.at("save_id")!=observer.pending_save_id||refreshed.at("day")!=observer.pending_save_day||
               refreshed.at("management_ready")!=true)throw std::runtime_error("Wrong discard save after persistence");
            observer.discard_food_ready=stamp_snapshot(observer,refreshed);
            observer.discard_publication=std::async(std::launch::async,
                [snapshot=std::move(refreshed),path=observer.output.parent_path()/L"live-house.json"]() mutable {
                    autohouse::write_json(path,snapshot);
                    return std::move(snapshot);
                });
            return;
        }catch(const std::exception& e){result["success"]=false;result["error"]=e.what();}
    }
    // The original claim stays in place until the complete publication is visible.
    if(observer.discard_publication.valid()){
        if(observer.discard_publication.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
        try {
            observer.last_snapshot=observer.discard_publication.get();
            observer.published_food_ready=observer.discard_food_ready;
            result["published_state_version"]=++observer.snapshot_version;
            if(!ready||house!=observer.pending_save_house)throw std::runtime_error("Scene changed during publication");
        }catch(const std::exception& e){result["success"]=false;result["error"]=e.what();}
    }
    if(!observer.pending_move_baseline.is_null()) {
        try {
            if(!ready||house!=observer.pending_save_house)throw std::runtime_error("House left before final reviewed-move readback");
            const auto current=capture_house(observer,house);
            const auto verification=autohouse::verify_reviewed_move_transition(observer.pending_move_baseline,current,observer.pending_move_actions,true);
            // Native Comfort invalidation can occur after request completion.
            // For this explicitly manual move scope, old-or-derived is a
            // verified state, not permission to plan with stale room inputs.
            // Automatic readiness remains false; never write cache internals.
            result["transition_readback"]=verification;
            result["native_comfort_cache_pending"]=verification.value("cache_settling",false);
            if(verification.at("success")!=true) {
                result["success"]=false;result["error"]="Reviewed move changed memory; final transition validation failed: "+verification.at("reason").get<std::string>();
            }else result["requires_settled_transition"]=false;
            publish_snapshot(observer,current);observer.last_snapshot=current;result["published_state_version"]=observer.snapshot_version;
        }catch(const std::exception& error){result["success"]=false;result["error"]=error.what();}
    }
    publish_management_result(observer, result, observer.pending_origin);
    observer.pending_furniture=nullptr;
    observer.pending_save_result = nullptr;observer.pending_save_house = nullptr;
    observer.pending_origin = ManagementOrigin::manual;
    observer.pending_move_baseline=nullptr;observer.pending_move_actions=nullptr;
    observer.next_snapshot_tick = 0;
}

void __cdecl observe_scene(void* user_data) noexcept {
    auto& observer = *static_cast<SceneObserver*>(user_data);
    try {
        auto* house = MewUI_GetSceneByName("House");
        const bool ready = house && MewUI_IsSceneReadyForUITick(house);
        const auto now=GetTickCount64();
        auto& cadence=observer.schedule;
        if(observer.book.computing()){
            plan_notice(observer,ready,L"减员名单核对中");
            collect_review(observer,house,ready);
            if(!observer.book.pending()&&!observer.book.computing())plan_notice(observer,false);
            return;
        }
        if(!ready||observer.house_identity!=house){
            observer.activity.clear();
            observer.next_snapshot_tick=0;
            cadence.manual=false;
            observer.daily_plan_finished=nullptr;
            if(observer.plan_banner)plan_notice(observer,false);
        }
        const bool daily=observer.daily_cleanup&&observer.last_snapshot.is_object()&&
            observer.last_snapshot.contains("save_id")&&observer.last_snapshot.at("save_id")==observer.daily_cleanup->save_id;
        const bool planning=daily&&observer.daily_plan.has_value();
        if(ready&&observer.book.pending()){
            const auto& receipt=observer.pending_save_result;
            std::wstring label=L"保存核对中…";
            if(observer.discard_batch)label=L"已核对 "+std::to_wstring(receipt.at("results").size())+
                L"/"+std::to_wstring(receipt.at("actions").size());
            else if(!receipt.value("success",false))label=L"已停止，待核对";
            plan_notice(observer,true,label);
        }else if(ready&&planning&&(observer.daily_plan_job.valid()||observer.plan_banner))
            plan_notice(observer,observer.daily_plan_job.valid());
        const autohouse::panel::View view{observer.last_snapshot,observer.session_id,observer.snapshot_version,observer.catalog.get(),
            observer.expedition_pool?&observer.expedition_pool->panel_status():nullptr,&observer.panel_plan,
            daily&&(observer.daily_cleanup->dead||observer.daily_cleanup->poop),planning,
            planning&&observer.daily_plan->execute_moves,false,
            planning&&observer.daily_plan->max_daily_adoptions>0};
        const bool visible=ready&&observer.house_identity==house&&!observer.pickups&&!observer.move_batch&&!observer.stock_batch&&!observer.discard_batch;
        if(observer.expedition_pool)observer.highlights.tick(view,visible&&!observer.expedition_pool->right_strip(),[&]{
            return autohouse::expedition_geometry(observer.game_base,reinterpret_cast<std::uintptr_t>(house));
        });
        observer.panel.tick(view,visible);
        if(!ready||observer.house_identity!=house){
            observer.task_tracking_ready=false;
            observer.task_cache.invalidate();
        }
        if (observer.pickups || observer.move_batch || observer.stock_batch || observer.discard_batch) {
            // A single render loop can run multiple catch-up UI ticks. Leave real
            // time for input/painting after each expensive House observation.
            if(ready && GetTickCount64()<observer.next_batch_tick) return;
            const bool heavy=observer.move_batch || observer.stock_batch || observer.discard_batch ||
                observer.pickups->needs_cats(observer.pending_save_result.at("actions"));
            advance_batch(observer,house,ready);
            observer.next_batch_tick=GetTickCount64()+(observer.discard_batch?120:heavy?200:8);
            return;
        }
        const bool finishing=observer.book.pending();
        process_pending_save(observer, house, ready);
        if(finishing){if(!observer.book.pending())plan_notice(observer,false);return;}
        nlohmann::json verified_readback;
        if (ready) {
            if (!observer.game_thread_id) observer.game_thread_id = GetCurrentThreadId();
            const bool poll=cadence.due(now,cadence.mailbox,300);
            DWORD pid=0;
            GetWindowThreadProcessId(GetForegroundWindow(),&pid);
            const bool ctrl=pid==GetCurrentProcessId()&&(GetAsyncKeyState(VK_CONTROL)&0x8000);
            if(cadence.input(now,pid==GetCurrentProcessId()&&(GetAsyncKeyState(VK_LBUTTON)&0x8000),
                ctrl&&(GetAsyncKeyState(VK_F5)&0x8000),planning&&ctrl&&(GetAsyncKeyState(VK_F8)&0x8000),
                observer.daily_plan_job.valid()||!observer.daily_plan_finished.is_null()))observer.next_snapshot_tick=0;
            if(poll){
                const auto dir=observer.output.parent_path();
                const bool edit=std::filesystem::exists(dir/L"collection-request.json")||
                    std::filesystem::exists(dir/L"collection-processing.json");
                if(edit&&!cadence.edit_seen)observer.next_snapshot_tick=0;
                cadence.edit_seen=edit;
                if(observer.daily_plan_job.valid()&&observer.daily_plan_job.wait_for(std::chrono::milliseconds(0))==std::future_status::ready){
                    // Consume once even after a scene change. An old result must
                    // never turn idle polling into a loop of full observations.
                    auto result=observer.daily_plan_job.get();
                    plan_notice(observer,false);
                    const bool started=result.at("search_started").get<bool>();
                    if(started){
                        ++observer.plans;
                        if(!observer.manual_job){
                            cadence.last_auto=result.at("observation_day").get<std::int64_t>();
                            observer.book.mark_planned(cadence.last_auto);
                        }
                    }else if(!observer.manual_job&&planning){
                        observer.retry_plan_after=now+3000;
                        observer.next_snapshot_tick=std::min<ULONGLONG>(observer.next_snapshot_tick,observer.retry_plan_after);
                    }
                    if(planning&&observer.daily_plan_version==observer.snapshot_version&&started){
                        observer.daily_plan_finished=std::move(result);
                        observer.next_snapshot_tick=0;
                    }else{
                        if(started)result={{"status","planning_stale"},{"day",result.at("observation_day")},
                            {"save_id",result.at("save_id")},{"game_writes",false}};
                        autohouse::write_json(observer.daily_plan_path,result);
                    }
                }
            }
            if(observer.expedition_pool) {
                const bool returned=observer.expedition_pool->panel_status().is_object()&&
                    observer.expedition_pool->panel_status().value("phase","")=="returned";
                observer.expedition_pool->tick(observer.game_base,reinterpret_cast<std::uintptr_t>(house),
                    *observer.catalog,[&]{
                        auto actual=capture_house(observer,house);
                        actual["state_version"]=observer.snapshot_version;
                        return actual;
                    },[&]{observer.game_writes=true;observer.next_snapshot_tick=0;},verified_readback,
                    [&](const std::string& id,bool readback){
                        const auto dir=observer.output.parent_path();
                        if(!observer.task_tracking_ready||observer.house_identity!=house||
                            std::filesystem::exists(dir/L"collection-request.json")||
                            std::filesystem::exists(dir/L"collection-processing.json"))
                            throw std::runtime_error("Wait for protection updates");
                        const auto address=reinterpret_cast<std::uintptr_t>(house);
                        auto key=autohouse::house_activity(observer.game_base,address,true);
                        if(!readback&&key!=observer.activity)throw std::runtime_error("Refresh changed house");
                        auto actual=autohouse::observe_transfer(observer.game_base,address,observer.last_snapshot,id,readback);
                        actual["state_version"]=observer.snapshot_version;
                        if(readback){
                            observer.activity=std::move(key);
                            observer.next_snapshot_tick=GetTickCount64()+1250;
                        }
                        return actual;
                    });
                // Do not take a third full House capture between an individual transfer and its readback.
                const auto& pool_state=observer.expedition_pool->panel_status();
                if(observer.expedition_pool->right_strip()&&pool_state.is_object()&&
                   (pool_state.value("phase","")=="boxing"||pool_state.value("phase","")=="recalling")&&
                   pool_state.contains("pending")&&!pool_state.at("pending").is_null())return;
                if(!verified_readback.is_null())observer.next_snapshot_tick=0;
                if(!returned){
                    auto chosen=autohouse::panel::selected_members(observer.expedition_pool->panel_status());
                    if(chosen.is_object()){
                        observer.selection=autohouse::panel::merge_selection(observer.selection,std::move(chosen));
                        observer.next_snapshot_tick=0;
                    }
                }
                if(poll&&observer.strip_management)process_management(observer,house);
            } else if(poll)process_management(observer, house);
            if(observer.book.computing())return;
            const bool settled=cadence.settle&&now>=cadence.settle&&!cadence.left_down;
            if(cadence.due(now,cadence.probe,1500)||settled||observer.activity.empty()){
                const bool placement=settled||observer.activity.empty()||observer.next_snapshot_tick==0||observer.expedition_probe;
                if(settled)cadence.settle=0;
                const auto start=std::chrono::steady_clock::now();
                try{
                    auto key=autohouse::house_activity(observer.game_base,reinterpret_cast<std::uintptr_t>(house),placement);
                    if(placement){
                        ++observer.placement_checks;
                        if(key!=observer.activity)observer.next_snapshot_tick=0;
                        observer.activity=std::move(key);
                    }else if(observer.activity.size()<key.size()||!std::equal(key.begin(),key.end(),observer.activity.begin())){
                        observer.activity.clear();
                        observer.next_snapshot_tick=0;
                    }
                    ++observer.probes;
                    observer.last_probe_us=std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now()-start).count();
                }catch(const std::exception&){
                    // Avoid a per-frame exception loop if a scene is shutting down.
                    observer.activity={0};
                    observer.next_snapshot_tick=0;
                }
            }
        }
        if (ready && GetTickCount64() >= observer.next_snapshot_tick) {
            // Rearm only for a pending stage, unstable observation or explicit change.
            observer.next_snapshot_tick = UINT64_MAX;
            bool complete = false;
            bool stable = false;
            try {
                auto snapshot = verified_readback.is_null()?capture_house(observer,house):std::move(verified_readback);
                stable = autohouse::same_gameplay_observation(snapshot,observer.last_snapshot);
                if (!stable) {
                    publish_snapshot(observer, snapshot);
                    observer.last_snapshot = std::move(snapshot);
                }
                complete = observer.last_snapshot.value("complete", false);
                if(complete&&cadence.edit_seen){
                    const auto dir=observer.output.parent_path();
                    cadence.edit_seen=std::filesystem::exists(dir/L"collection-processing.json");
                }
                if(complete&&observer.task_tracking_ready&&observer.last_snapshot.at("save_id")==observer.task_config.at("save_id"))
                    observer.task_cache.confirm_published();
            } catch (const std::exception& error) {
                observer.loader.Log("AutoHouse", "Live snapshot unavailable: %s", error.what());
                publish_snapshot(observer,
                    {{"schema_version", 1}, {"snapshot_kind", "live_house_unavailable"}, {"house_scene_ready", ready},
                     {"complete", false}, {"planning_ready", false}, {"error", error.what()}, {"game_writes", false}});
                observer.last_snapshot = nullptr;
            }
            const bool idle=complete && stable && observer.pending_save_result.is_null();
            bool proceed=idle;
            if(idle && observer.test_food.enabled) {
                const auto& observed=observer.last_snapshot;
                const bool clear=observed.value("management_ready",false)&&
                    autohouse::native_save_blocker(observed.at("save_on_quit_observation")).empty();
                proceed=clear&&observer.test_food.process(observed,
                    [&](std::int64_t day,int before,int target) {
                        if(GetCurrentThreadId()!=observer.game_thread_id||MewUI_GetSceneByName("House")!=house||
                           !MewUI_IsSceneReadyForUITick(house))throw std::runtime_error("Lost test House tick");
                        autohouse::refill_test_food(observer.game_base,reinterpret_cast<std::uintptr_t>(house),day,before,target);
                        observer.game_writes=true;
                        observer.next_snapshot_tick=0;
                    },[&](const nlohmann::json& record) {
                        auto session=observer.session_id;
                        std::replace(session.begin(),session.end(),':','-');
                        autohouse::write_json(observer.output.parent_path() /
                            ("test-food-"+session+"-"+std::to_string(observer.test_food.day)+".json"),record);
                    });
                if(observer.published_food_ready!=observer.test_food.ready(observed))
                    publish_snapshot(observer,observed);
            }
            cadence.heartbeat=GetTickCount64()+2500;
            publish_house_heartbeat(observer, complete);
            const bool scoped=complete&&observer.daily_cleanup&&
                observer.last_snapshot.at("save_id")==observer.daily_cleanup->save_id;
            const bool cleanup_due=scoped&&!autohouse::daily_run_is_current(observer.daily_cleanup_journal,observer.last_snapshot);
            const bool plan_due=scoped&&observer.daily_plan&&!observer.daily_plan_job.valid()&&cadence.should_plan(
                observer.last_snapshot.at("day").get<std::int64_t>(),observer.daily_plan->auto_plan_once_per_day);
            const bool needs_confirmation=cleanup_due||plan_due||observer.test_food.enabled||
                (scoped&&(!observer.daily_stock_stages.empty()||!observer.daily_plan_finished.is_null()));
            if(!complete||(!stable&&needs_confirmation))observer.next_snapshot_tick=GetTickCount64()+750;
            if (proceed) {
                publish_recovered_run(observer.daily_moves_path, observer.daily_moves_journal,
                    autohouse::recover_daily_moves(observer.daily_moves_journal, observer.last_snapshot));
                process_daily_cleanup(observer, house);
                if (!observer.last_snapshot.contains("expedition_recovery")&&
                    process_daily_stock(observer,house))process_daily_plan(observer,house);
                if(scoped&&!autohouse::daily_run_is_current(observer.daily_cleanup_journal,observer.last_snapshot)&&
                    observer.next_snapshot_tick!=0)observer.next_snapshot_tick=GetTickCount64()+3000;
            }
        }
        if(ready&&cadence.due(GetTickCount64(),cadence.heartbeat,2500))
            publish_house_heartbeat(observer,observer.last_snapshot.is_object()&&observer.last_snapshot.value("complete",false));
        if (!ready && !observer.last_snapshot.is_null()) {
            publish_house_heartbeat(observer, false);
            auto unavailable = observer.last_snapshot;
            unavailable["house_scene_ready"] = false;
            publish_snapshot(observer, std::move(unavailable));
            observer.last_snapshot = nullptr;
        }
        const bool available = ready && !observer.last_snapshot.is_null();
        if (observer.initialized && observer.house_ready == ready && observer.house_identity == house && observer.fields_available == available) return;
        observer.initialized = true;
        observer.house_ready = ready;
        observer.house_identity = house;
        observer.fields_available = available;
        ++observer.generation;
        autohouse::write_json(observer.output, {{"schema_version", 1}, {"session_id",observer.session_id},
            {"state_version",observer.snapshot_version},{"house_scene_present", house != nullptr},
            {"house_scene_ready", ready}, {"scene_generation", observer.generation},
            {"mewui_ready", MewUI_IsReady() != 0}, {"game_thread_id", GetCurrentThreadId()},
            {"live_cat_fields_available", ready && !observer.last_snapshot.is_null()}, {"game_writes", observer.game_writes}});
        observer.loader.Log("AutoHouse", "House scene: present=%d ready=%d generation=%llu; observer thread=%lu.",
            house != nullptr, ready, static_cast<unsigned long long>(observer.generation), GetCurrentThreadId());
    } catch (...) {
        observer.loader.Log("AutoHouse", "Scene observation failed; inspect management result and refreshed snapshot before retrying.");
    }
}

DWORD WINAPI initialize(void* context) noexcept {
    try {
        // The loader owns this DLL for the process lifetime. Pin it before
        // publishing a terminal status so a probe cannot unload active code.
        wchar_t module_path[32768]{};
        HMODULE pinned{};
        if (!GetModuleFileNameW(static_cast<HMODULE>(context), module_path, 32768) ||
            !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, module_path, &pinned)) {
            startup_status.store("initialization_failed");
            return 1;
        }
        const auto executable = autohouse::current_executable();
        if (_wcsicmp(executable.filename().c_str(), L"Mewgenics.exe") != 0) {
            startup_status.store("unsupported_host");
            return 0;
        }
        MewjectorAPI loader{};
        if (!MJ_Resolve(&loader)) {
            OutputDebugStringA("[AutoHouse] Mewjector API 3 is unavailable.\n");
            startup_status.store("loader_unavailable");
            return 0;
        }
        loader.Log("AutoHouse", "Initializing %s (%s); diagnostics, scene observation and opt-in manual management.",
            AUTOHOUSE_VERSION, AUTOHOUSE_REVISION);
        // Pin the lease for the same lifetime as this DLL, including failed initialization.
        const auto owner_name=L"Local\\AutoHouse-owner-"+std::to_wstring(GetCurrentProcessId());
        const auto owner=CreateMutexW(nullptr,FALSE,owner_name.c_str());
        if(!owner||GetLastError()==ERROR_ALREADY_EXISTS){
            if(owner)CloseHandle(owner);
            startup_status.store("already_managed");
            return 1;
        }
        const auto snapshot_output = executable.parent_path() / L"mod_logs" / log_folder / L"live-house.json";
        autohouse::write_json(snapshot_output, {{"schema_version", 1}, {"snapshot_kind", "live_house_unavailable"},
            {"house_scene_ready", false}, {"process_id", GetCurrentProcessId()}, {"complete", false}, {"planning_ready", false}});
        auto report = autohouse::probe_executable(executable);
        const bool matches = report["executable"]["matches_recorded_baseline"].get<bool>();
        report["edition_manifest"]=autohouse::capabilities(edition);
        report["loader"] = {{"api_version", loader.GetVersion()}, {"resolved", true}};
        report["status"] = matches ? "diagnostics_ready" : "unrecognized_executable";
        report["scene_observer_requested"] = false;
        if (matches) {
            if (!autohouse::verify_live_layout(loader.GetGameBase()))
                throw std::runtime_error("Live cat layout instructions do not match target build");
            auto observer = std::make_unique<SceneObserver>();
            const auto module_dir=std::filesystem::path(module_path).parent_path();
            const auto directory=developer?module_dir:module_dir/L"user";
            const auto enhancement_path = directory / L"birth-enhancements.json";
            if constexpr (developer) if (std::filesystem::exists(enhancement_path)) {
                const auto config = read_task_json(enhancement_path);
                const auto save = config.at("save_id").get<std::string>();
                const std::set<std::string> keys{"schema_version","save_id","prefer_higher_stats","prefer_target_skills",
                    "target_active_ids","target_passive_ids","protect_parental_target_mutations","target_mutation_ids"};
                if (config.at("schema_version") != 1 || save.empty())
                    throw std::runtime_error("Birth enhancement must specify an exact save and supported settings");
                for (auto entry = config.begin(); entry != config.end(); ++entry)
                    if (!keys.contains(entry.key())) throw std::runtime_error("Unsupported birth enhancement key");
                observer->birth_enhancements = autohouse::rules_from_json({
                    {"game_build_id",autohouse::baseline_steam_build},{"enhancements",config}});
                observer->birth_enhancement_save = save;
            }
            observer->loader = loader;
            observer->output = executable.parent_path() / L"mod_logs" / log_folder / L"scene-state.json";
            observer->game_base = loader.GetGameBase();
            const auto management_path = directory / L"management.json";
            if constexpr (developer) if (std::filesystem::exists(management_path)) {
                std::ifstream settings(management_path);
                const auto config = nlohmann::json::parse(settings);
                observer->strip_management=config.value("strip_management",false);
                observer->management_enabled = config.at("schema_version") == 1 && config.at("enabled").get<bool>();
                if (config.contains("save_id")) {
                    observer->management_save_id = config.at("save_id").get<std::string>();
                    if (!observer->management_save_id.ends_with(".sav") || observer->management_save_id.size() <= 4)
                        throw std::runtime_error("Management scope needs an exact save ID");
                }
                const auto allowed=[&](std::string_view key,bool write){
                    return autohouse::permits(edition,key,autohouse::baseline_steam_build,
                        observer->management_save_id,"House",write);
                };
                observer->expedition_probe=config.value("expedition_probe",false);
                if((observer->expedition_probe&&!allowed("expedition_probe",false))||
                    (config.value("test_food_refill",false)&&!allowed("test_food_refill",true)))
                    throw std::runtime_error("Requested test action is outside the edition or save scope");
                observer->disposition_preview_only=config.value("disposition_preview_only",false);
                if(observer->disposition_preview_only&&(observer->management_enabled||observer->expedition_probe||
                    observer->management_save_id!=autohouse::test_food_save||!observer->birth_enhancement_save.empty()))
                    throw std::runtime_error("Single-resident review requires a read-only third-slot deployment");
                if(observer->expedition_probe&&(observer->management_enabled||
                   observer->management_save_id!=autohouse::test_food_save||
                   !autohouse::verify_management_layout(observer->game_base)))
                    throw std::runtime_error("Expedition probe requires verified read-only slot three");
                if(config.contains("furniture_rooms")) {
                    if(!observer->management_enabled||observer->management_save_id!=autohouse::test_food_save)
                        throw std::runtime_error("Furniture approval requires third-slot management");
                    observer->furniture_rooms=config.at("furniture_rooms").get<std::set<std::string>>();
                }
#ifdef AUTOHOUSE_QA_RUNTIME
                observer->reviewed_batches=config.value("reviewed_population",false);
                if(observer->management_save_id!="autohouseqa03.sav")
                    throw std::runtime_error("QA build requires the alternate isolated slot");
#endif
                if(observer->reviewed_batches&&(!observer->management_enabled||
                    !allowed("reviewed_batch",true)||config.value("live_disposition",false)))
                    throw std::runtime_error("Batch review requires the isolated QA save and exclusive approval mode");
                observer->test_food.enabled=config.value("test_food_refill",false);
                if(observer->test_food.enabled&&(!observer->management_enabled||
                    observer->management_save_id!=autohouse::test_food_save||
                    !autohouse::verify_test_food_layout(observer->game_base)))
                    throw std::runtime_error("Test refill requires verified third-slot management");
                observer->planner_coordination_enabled=observer->management_enabled&&config.value("planner_coordination",false);
                observer->live_disposition_enabled=observer->management_enabled&&config.value("live_disposition",false);
                if (observer->management_enabled && !autohouse::verify_management_layout(observer->game_base))
                    throw std::runtime_error("Native management signatures do not match target build");
            }
            FILETIME created{}, exited{}, kernel{}, user{};
            if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
                throw std::runtime_error("Cannot identify snapshot process session");
            observer->session_id = std::to_string(GetCurrentProcessId()) + ":" +
                std::to_string((static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime);
            report["session_id"] = observer->session_id;
            const auto catalog_path = std::filesystem::path(module_path).parent_path() / L"catalog.json";
            if (std::filesystem::exists(catalog_path)) {
                observer->catalog = std::make_unique<autohouse::Catalog>(autohouse::Catalog::load(catalog_path));
                if (observer->catalog->data().at("game_build_id") != autohouse::baseline_steam_build)
                    throw std::runtime_error("Runtime catalog build differs from executable baseline");
            }
            if(observer->test_food.enabled&&!observer->catalog)
                throw std::runtime_error("Test refill requires a matching catalog");
            const auto cleanup_path = directory / L"daily-cleanup.json";
            if constexpr (developer) if (std::filesystem::exists(cleanup_path)) {
                if (!observer->management_enabled || !observer->catalog)
                    throw std::runtime_error("Daily cleanup requires native management and the matching catalog");
                observer->daily_cleanup = autohouse::daily_cleanup_config(read_task_json(cleanup_path));
                if (!autohouse::management_save_allowed(observer->management_save_id, observer->daily_cleanup->save_id))
                    throw std::runtime_error("Daily cleanup save differs from the management deployment scope");
                const auto filename = "daily-cleanup-" + observer->daily_cleanup->save_id + ".json";
                observer->daily_cleanup_path = observer->output.parent_path() / filename;
                observer->daily_cleanup_journal = autohouse::open_daily_cleanup(*observer->daily_cleanup,
                    autohouse::baseline_sha256, std::filesystem::exists(observer->daily_cleanup_path) ?
                    read_task_json(observer->daily_cleanup_path) : nlohmann::json(nullptr));
            }
            const auto plan_path = directory / L"daily-planning.json";
            if constexpr (developer) if (std::filesystem::exists(plan_path)) {
                if (!observer->daily_cleanup)
                    throw std::runtime_error("Daily planning requires the save-scoped cleanup stage");
                observer->daily_plan = autohouse::daily_plan_config(read_task_json(plan_path));
                autohouse::require_daily_runtime_rules(observer->daily_plan->rules, autohouse::baseline_steam_build,
                    autohouse::baseline_sha256, observer->birth_enhancements,
                    observer->birth_enhancement_save == observer->daily_cleanup->save_id);
                observer->daily_plan_path = observer->output.parent_path() / ("daily-plan-" + observer->daily_cleanup->save_id + ".json");
                observer->plan_record=observer->output.parent_path()/("daily-plan-run-"+observer->daily_cleanup->save_id+".json");
                if(std::filesystem::exists(observer->plan_record))
                    observer->schedule.restore(read_task_json(observer->plan_record),observer->daily_cleanup->save_id,
                        std::string(autohouse::baseline_steam_build));
                const auto configure_stock = [&](ManagementOrigin origin,autohouse::DailyStockAction action,const char* label) {
                    const auto& save=observer->daily_cleanup->save_id;
                    const auto path=observer->output.parent_path()/(std::string(label)+"-"+save+".json");
                    observer->daily_stock_stages.push_back({origin,action,path,autohouse::open_daily_stock(save,autohouse::baseline_sha256,
                        action,std::filesystem::exists(path)?read_task_json(path):nlohmann::json(nullptr))});
                };
                auto& prefs=observer->daily_plan->husbandry;
                auto& cleanup=*observer->daily_cleanup;
                if(!prefs.empty()&&prefs.at("save_id")!=cleanup.save_id)
                    throw std::runtime_error("Husbandry save mismatch");
                if(prefs.contains("donations")){
                    if(!cleanup.donations.empty()&&cleanup.donations!=prefs.at("donations"))
                        throw std::runtime_error("Conflicting donation preferences");
                    cleanup.donations=prefs.at("donations");
                }else if(!cleanup.donations.empty()){
                    prefs["save_id"]=cleanup.save_id;
                    prefs["donations"]=cleanup.donations;
                }
                if (observer->daily_plan->max_daily_adoptions)
                    configure_stock(ManagementOrigin::daily_adoption,autohouse::DailyStockAction::adopt,"daily-adoption");
                if (observer->daily_plan->execute_moves) {
                    if (!observer->planner_coordination_enabled)
                        throw std::runtime_error("Daily movement requires native planner coordination");
                    observer->daily_moves_path = observer->output.parent_path() / ("daily-moves-" + observer->daily_cleanup->save_id + ".json");
                    observer->daily_moves_journal = autohouse::open_daily_moves(observer->daily_cleanup->save_id,
                        autohouse::baseline_sha256, std::filesystem::exists(observer->daily_moves_path) ?
                        read_task_json(observer->daily_moves_path) : nlohmann::json(nullptr));
                }
            }
            const auto policy_path = directory / L"snapshot-policy.json";
            if (std::filesystem::exists(policy_path)) {
                std::ifstream stream(policy_path);
                const auto policy = nlohmann::json::parse(stream);
                if (policy.at("schema_version") != 1) throw std::runtime_error("Unsupported snapshot protection policy");
                observer->policy_save_id = policy.at("save_id").get<std::string>();
                if (observer->policy_save_id.empty()) throw std::runtime_error("Protection policy must name its save");
                const auto read_ids = [](const nlohmann::json& values, std::set<std::string>& output) {
                    if (!values.is_array()) throw std::runtime_error("Protection IDs must be an array");
                    for (const auto& value : values) {
                        const auto id = value.get<std::string>();
                        if (id.empty() || id.find_first_not_of("0123456789") != std::string::npos || id == "0")
                            throw std::runtime_error("Protection ID must be a positive decimal string");
                        output.insert(id);
                    }
                };
                read_ids(policy.at("protected_cat_ids"), observer->protected_cats);
                read_ids(policy.at("locked_furniture_instance_ids"), observer->locked_furniture);
                observer->explicit_policy = true;
            }
            if constexpr(!developer){
                if(observer->explicit_policy&&observer->catalog){
                    const auto policy=read_task_json(policy_path);
                    if(policy.value("reviewed_management",false)){
                        const auto& save=observer->policy_save_id;
                        if((save!="steamcampaign01.sav"&&save!="steamcampaign02.sav"&&save!="steamcampaign03.sav")||
                            !autohouse::verify_management_layout(observer->game_base))
                            throw std::runtime_error("Unsupported player save or management layout");
                        observer->management_save_id=save;
                        observer->management_enabled=true;
                        observer->planner_coordination_enabled=true;
                        observer->furniture_rooms={"Floor1_Large","Floor1_Small","Floor2_Large","Floor2_Small","Attic"};
                        if(save=="steamcampaign03.sav")observer->furniture_rooms.erase("Floor1_Small");
                    }
                }
            }
            const auto tasks_path=directory/L"task-tracking.json";
            if(std::filesystem::exists(tasks_path)) {
                observer->task_config=read_task_json(tasks_path);
                if(observer->task_config.at("schema_version")!=1||!observer->task_config.at("enabled").is_boolean())
                    throw std::runtime_error("Invalid runtime task tracking configuration");
                if(!observer->task_config.at("enabled").get<bool>())observer->task_config=nullptr;
                else try {
                    if(!observer->catalog||observer->task_config.at("game_build_id")!=autohouse::baseline_steam_build||
                        observer->task_config.at("executable_sha256")!=autohouse::baseline_sha256)
                        throw std::runtime_error("Runtime task tracker requires the verified catalog and executable identity");
                    const auto state_path=observer->output.parent_path()/L"task-state.json";
                    observer->task_state=autohouse::open_runtime_tasks(observer->task_config,
                        std::filesystem::exists(state_path)?read_task_json(state_path):nlohmann::json(nullptr));
                    observer->runtime_task_ids=autohouse::task_protection(observer->task_state.at("tasks"));
                }catch(const std::exception& error){observer->task_tracking_error=error.what();}
            }
            const auto pool_path=directory/L"expedition-pool.json";
            // A prior process's receipt can inform the display only. Never pass
            // its coordinates, pending transfers or identities to the controller.
            const auto receipt=observer->output.parent_path()/L"expedition-pool-status.json";
            try {
                if(std::filesystem::exists(receipt))observer->previous_pool=read_task_json(receipt);
            } catch(const std::exception& e) {
                loader.Log("AutoHouse","Previous expedition receipt unavailable: %s",e.what());
            }
            const auto recovery=observer->output.parent_path()/L"expedition-recovery.json";
            try {
                if(std::filesystem::exists(recovery))observer->recovery=read_task_json(recovery);
            } catch(const std::exception& e) {
                loader.Log("AutoHouse","Pool reminder unavailable: %s",e.what());
            }
            const auto selection=observer->output.parent_path()/L"expedition-selection.json";
            try {
                if(std::filesystem::exists(selection))observer->selection=read_task_json(selection);
            } catch(const std::exception& e) {
                loader.Log("AutoHouse","Selection history unavailable: %s",e.what());
            }
            auto last=autohouse::panel::selected_members(observer->previous_pool);
            if(last.is_object())
                observer->selection=autohouse::panel::merge_selection(observer->selection,std::move(last),true);
            if constexpr (developer) if(std::filesystem::exists(pool_path)) {
                if(observer->strip_management&&(!observer->management_enabled||observer->management_save_id!=autohouse::test_food_save||
                    !observer->planner_coordination_enabled||observer->live_disposition_enabled||observer->test_food.enabled||
                    observer->task_config.is_null()||!read_task_json(pool_path).value("right_strip",false)))
                    throw std::runtime_error("Invalid combined strip scope");
                if(!observer->catalog||(observer->management_enabled&&!observer->strip_management)||observer->expedition_probe||observer->disposition_preview_only||
                    !observer->explicit_policy||observer->policy_save_id!=autohouse::test_food_save||
                    !observer->birth_enhancement_save.empty()||observer->daily_cleanup||observer->daily_plan)
                    throw std::runtime_error("Pool requires dedicated third-slot deployment with explicit locks");
                observer->expedition_pool=std::make_unique<autohouse::PoolController>(read_task_json(pool_path),
                    *observer->catalog,observer->output.parent_path()/L"expedition-pool-status.json");
            }
            report["capabilities"]["strip_management"]=observer->strip_management&&observer->expedition_pool!=nullptr;
            report["capabilities"]["expedition_box_transfer"]=observer->expedition_pool&&observer->expedition_pool->box_transfers();
            report["capabilities"]["expedition_pool"]=observer->expedition_pool!=nullptr;
            report["capabilities"]["expedition_preview_only"]=observer->expedition_pool&&observer->expedition_pool->read_only();
            report["capabilities"]["night_candidate_observation"] = developer&&autohouse::start_night_observer(loader,
                directory, snapshot_output.parent_path(), observer->session_id, observer->birth_enhancement_save, observer->birth_enhancements);
            report["capabilities"]["prefer_higher_stats"] = observer->birth_enhancements.prefer_higher_stats;
            report["capabilities"]["prefer_target_skills"] = observer->birth_enhancements.prefer_target_skills;
            report["capabilities"]["protect_parental_target_mutations"] = observer->birth_enhancements.protect_parental_target_mutations;
            report["capabilities"]["native_save_observation"] = developer&&autohouse::start_save_observer(loader,
                directory, snapshot_output.parent_path(), observer->session_id);
            if (!MewUI_Start("AutoHouse", 100, 200, 100, observe_scene, observer.get())) {
                throw std::runtime_error("Cannot start read-only MewUI scene observer");
            }
            report["scene_observer_requested"] = true;
            report["capabilities"]["scene_observation"] = true;
            report["capabilities"]["house_panel"] = true;
            report["capabilities"]["game_hooks"] = true;
            report["capabilities"]["game_field_layouts_verified"] = true;
            report["capabilities"]["partial_live_house_snapshot"] = true;
            report["capabilities"]["house_snapshot"] = observer->catalog != nullptr;
            report["capabilities"]["runtime_catalog"] = observer->catalog != nullptr;
            report["capabilities"]["test_food_refill"]=observer->test_food.enabled;
            report["capabilities"]["manual_management"] = observer->management_enabled;
            report["capabilities"]["expedition_probe"] = observer->expedition_probe;
            if (!observer->management_save_id.empty()) report["management_save_id"] = observer->management_save_id;
            report["capabilities"]["daily_cleanup"] = observer->daily_cleanup.has_value();
            report["capabilities"]["auto_plan_once_per_day"] = observer->daily_plan&&observer->daily_plan->auto_plan_once_per_day;
            report["capabilities"]["planning_workers"] = 1;
            report["capabilities"]["daily_plan_observation"] = observer->daily_plan.has_value();
            report["capabilities"]["daily_resident_moves"] = observer->daily_plan && observer->daily_plan->execute_moves;
            report["capabilities"]["reviewed_population"]=observer->reviewed_batches;
            report["capabilities"]["daily_live_disposition"] = false;
            report["capabilities"]["daily_stray_adoption"] = observer->daily_plan && observer->daily_plan->max_daily_adoptions>0;
            report["capabilities"]["reviewed_furniture"]=!observer->furniture_rooms.empty();
            report["capabilities"]["reviewed_planner_coordination"] = observer->planner_coordination_enabled;
            report["capabilities"]["live_disposition"] = observer->live_disposition_enabled;
            report["capabilities"]["disposition_preview_only"] = observer->disposition_preview_only;
            report["capabilities"]["actual_task_tracking"] = !observer->task_config.is_null()&&observer->task_tracking_error.empty();
            if(!observer->task_tracking_error.empty())report["task_tracking_error"]=observer->task_tracking_error;
            observer.release(); // Callback owns this process-lifetime observer.
        }
        const auto output = executable.parent_path() / L"mod_logs" / log_folder / L"startup.json";
        autohouse::write_json(output, report);
        loader.Log("AutoHouse", "Startup report: %s. Baseline match: %s; M0 live adapter enabled when House is ready; completeness checked per observation.",
            autohouse::path_utf8(output).c_str(), matches ? "yes" : "no");
        startup_status.store(matches ? "diagnostics_ready" : "unrecognized_executable");
        return 0;
    } catch (const std::exception& error) {
        OutputDebugStringA(error.what());
        try {
            autohouse::write_json(autohouse::current_executable().parent_path() / L"mod_logs" / log_folder / L"startup.json",
                {{"schema_version", 1}, {"status", "initialization_failed"}, {"error", error.what()},
                 {"process_id", GetCurrentProcessId()}, {"version", AUTOHOUSE_VERSION}, {"revision", AUTOHOUSE_REVISION}});
        } catch (...) {}
        startup_status.store("initialization_failed");
        return 1;
    } catch (...) {
        startup_status.store("initialization_failed");
        return 1;
    }
}
}

extern "C" __declspec(dllexport) const char* __cdecl AutoHouse_GetStartupStatus() noexcept {
    return startup_status.load();
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        // Do not wait here: the worker begins after loader-lock initialization.
        const auto worker = CreateThread(nullptr, 0, initialize, module, 0, nullptr);
        if (worker) CloseHandle(worker);
        else startup_status.store("initialization_failed");
    }
    return TRUE;
}
