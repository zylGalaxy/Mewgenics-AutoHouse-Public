#include "autohouse/management.h"
#include <iostream>
#include <stdexcept>
using nlohmann::json;
using namespace autohouse;
namespace {
unsigned checks = 0;
void check(bool pass, const char* message) { ++checks; if (!pass) throw std::runtime_error(message); }
json house() {
    return {{"snapshot_kind", "live_house"}, {"complete", true}, {"house_scene_ready", true},
        {"save_id", "save"}, {"day", 545}, {"state_version", 2}, {"source", {{"session_id", "session"}}},
        {"rooms", {{{"id", "A"}}, {{"id", "B"}}}},
        {"furniture", {{{"instance_id", "1"}, {"type_id", "poop"}, {"room_id", "A"}, {"locked", false}},
                       {{"instance_id", "2"}, {"type_id", "poop_statue"}, {"room_id", "A"}, {"locked", false}}}},
        {"cats", {{{"id", "dead"}, {"alive", false}, {"room_id", "A"}, {"user_protected", false}},
                  {{"id", "living"}, {"alive", true}, {"room_id", "A"}, {"stray", false}, {"user_protected", false}},
                  {{"id", "stray"}, {"alive", true}, {"room_id", nullptr}, {"stray", true}, {"user_protected", false}},
                  {{"id", "unknown"}, {"alive", nullptr}, {"user_protected", false}}}}};
}
json request(json actions, bool execute = true) {
    if (actions.is_object()) actions = json::array({actions});
    return {{"schema_version", 1}, {"request_id", "test"}, {"execute", execute}, {"save_id", "save"},
        {"session_id", "session"}, {"state_version", 2}, {"day", 545}, {"actions", actions}};
}
json move(const char* id, const char* room, const char* kind = "MoveCat") {
    return {{"kind", kind}, {"subject_id", id}, {"target_room", room}};
}
void tests() {
    check(management_save_allowed("steamcampaign03.sav", "steamcampaign03.sav") &&
          !management_save_allowed("steamcampaign03.sav", "steamcampaign01.sav") &&
          !management_save_allowed("steamcampaign03.sav", nullptr),
          "A scoped deployment gates the exact active save, including a missing save identity");
    check(management_save_allowed("", "steamcampaign01.sav"),
          "Existing deployments without a scope remain enabled for any observed save");
    auto state = house(); const auto published = state;
    unsigned calls = 0;
    auto read = [&] { return state; };
    auto apply = [&](const json& a) {
        ++calls;
        if (a.at("kind") == "CleanPoop") state["furniture"].erase(state["furniture"].begin());
        else if (a.at("kind") == "TrashDeadCat") state["cats"].erase(state["cats"].begin());
        else for (auto& cat : state["cats"]) if (cat.at("id") == a.at("subject_id")) {
            cat["room_id"] = a.at("target_room"); cat["stray"] = false;
        }
        state["state_version"] = state["state_version"].get<int>() + 1;
    };
    auto cleanup = cleanup_actions(state, true, true);
    {
        auto current=house();
        auto actions=json::array({move("stray","A","AcceptStray"),move("living","B")});
        ManagementBatch batch{request(actions),current,run_management_request};
        json receipt={{"results",json::array()}};
        unsigned submitted=0;
        auto submit=[&](const json& a) {
            ++submitted;
            for(auto& cat:current["cats"]) if(cat["id"]==a["subject_id"]) {
                cat["stray"]=false;cat["room_id"]=a["target_room"];
            }
        };
        const auto observe=[&]{return current;};
        check(!batch.tick(receipt,observe,submit)&&submitted==1,"Manual batch yields after acceptance");
        auto stale=batch;
        current["coins"]=7;
        bool blocked=false;
        try {stale.tick(receipt,observe,submit);}catch(const std::runtime_error&){blocked=true;}
        check(blocked&&submitted==1,"Batch rejects a changed House without replay");
        current.erase("coins");
        check(batch.tick(receipt,observe,submit)&&submitted==2,"Fresh second step succeeds");
    }
    {
        auto mixed=state;
        mixed["management_ready"]=true;
        mixed["cats"][0]["room_id"]="A";
        mixed["cats"][0]["native_id64"]="old";
        PickupBatch replaced(mixed,cleanup);
        auto changed=mixed;changed["cats"][0]["native_id64"]="new";
        json refused={{"actions",cleanup},{"results",json::array()}};
        bool stopped=false;int count=0;
        try{replaced.tick({{"1","A"}},refused,[&](const json&){++count;},&changed);}
        catch(const std::runtime_error&){stopped=true;}
        check(stopped&&count==0,"Reused identity rejected before cleanup");
        PickupBatch batch(mixed,cleanup);
        PickupRooms placed={{"1","A"}};
        json result={{"actions",cleanup},{"results",json::array()}};
        auto perform=[&](const json& a) {
            if(a["kind"]=="TrashDeadCat") mixed["cats"].erase(mixed["cats"].begin());
            else placed.clear();
        };
        check(!batch.tick(placed,result,perform,&mixed)&&placed.size()==1,"First tick removes only dead cat");
        check(!batch.tick(placed,result,perform,&mixed)&&placed.empty(),"Second tick confirms cat before pickup");
        check(batch.tick(placed,result,perform)&&result["results"].size()==2,"Mixed batch complete");
        auto revived=state;
        revived["management_ready"]=true;
        PickupBatch stale(revived,cleanup);
        revived["cats"][0]["alive"]=true;
        bool rejected=false;
        try {stale.tick(stale.expected,result,apply,&revived);}catch(const std::runtime_error&){rejected=true;}
        check(rejected&&!calls,"A changed living cat is never removed");
    }
    {
        auto large = house();
        large["furniture"].clear();
        PickupRooms placed;
        for (int i=0; i<123; ++i) {
            const auto id = std::to_string(i);
            placed[id] = i == 122 ? "B" : "A";
            large["furniture"].push_back({{"instance_id",id},{"room_id",placed[id]},
                {"type_id","poop"},{"locked",false}});
        }
        const auto actions = cleanup_actions(large,false,true,std::set<std::string>{"A"});
        PickupBatch batch(large,actions);
        json receipt = {{"actions",actions},{"results",json::array()}};
        int writes = 0;
        auto pickup = [&](const json& action) {
            ++writes;
            placed.erase(action.at("subject_id").get<std::string>());
        };
        for (int i=0; i<122; ++i)
            check(!batch.tick(placed,receipt,pickup) && writes == i+1 && receipt["results"].size()==i,
                "Only one pickup per tick; acknowledgment waits for the next read");
        check(batch.tick(placed,receipt,pickup) && receipt["results"].size()==122 &&
            writes==122 && placed.size()==1 && placed.contains("122"),"Manual room survives 122 pickups");
        for (bool moved : {false,true}) {
            PickupBatch interrupted(large,actions);
            auto live = interrupted.expected;
            int attempts = 0;
            auto submit = [&](const json&){++attempts;};
            interrupted.tick(live,receipt,submit);
            if (moved) {live.erase("0"); live["1"]="B";}
            for (int n=0;n<2;++n) {
                bool rejected=false;
                try {interrupted.tick(live,receipt,submit);} catch (const std::runtime_error&) {rejected=true;}
                check(rejected && attempts==1,"Unconfirmed removal or room change stops without replay");
            }
        }
    }
    check(cleanup.size() == 2, "Only dead cats and exact placed poop selected");
    auto plan = request(cleanup, false);
    check(run_management_request(plan, published, read, apply).at("success") && calls == 0, "Preview makes no calls");
    auto timed=published;
    timed["native_breeding_inputs"]={{"query_elapsed_ms",160},{"pair_count",6}};
    state=timed;
    timed["source"]["freshness_schema"]=1;
    state["native_breeding_inputs"]["query_elapsed_ms"]=30;
    check(run_management_request(plan,timed,read,apply).at("success") && !calls,
        "A diagnostic duration cannot invalidate a current preview");
    state["native_breeding_inputs"]["pair_count"]=5;
    check(!run_management_request(plan,timed,read,apply).at("success") && !calls,
        "Native pair metadata still invalidates a stale preview");
    state=published;
    state["source"]["executable_sha256"]="different";
    check(!run_management_request(plan,published,read,apply).at("success") && !calls,
        "A source identity change is not publication bookkeeping");
    state=published;
    plan["execute"] = true;
    auto result = run_management_request(plan, published, read, apply);
    check(result.at("success") && calls == 2 && state["cats"].size() == 3, "Batch cleanup refreshes after own version changes");
    state = house(); calls = 0;
    auto moves = request({move("living", "B"), move("living", "A"), move("stray", "B", "AcceptStray")});
    result = run_management_request(moves, published, read, apply);
    check(result.at("success") && calls == 3, "Repeated subject moves and stray adoption preserve sequence");
    for (auto key : {"session_id", "save_id", "state_version", "day"}) {
        state = house(); calls = 0; auto stale = request({move("living", "B")}); stale[key] = "wrong";
        check(!run_management_request(stale, published, read, apply).at("success") && !calls, "Stale identity rejected");
    }
    state = house(); calls = 0;
    state["cats"][1]["user_protected"] = true;
    check(!run_management_request(request({move("living", "B")}), state, read, apply).at("success") && !calls, "Protected cat refused");
    state = house(); state["cats"][0]["alive"] = true;
    check(!run_management_request(request(cleanup), state, read, apply).at("success") && !calls, "Living cat cannot be cleaned");
    state = house();
    check(!run_management_request(request({move("living", "B"), move("unknown", "A")}), published, read, apply).at("success") && !calls,
        "Invalid later action rejected before first mutation");
    check(!run_management_request(request({move("stray", "B")}), published, read, apply).at("success") && !calls, "Stray requires explicit adoption");
    check(!run_management_request(request({move("living", "AdventureBox")}), published, read, apply).at("success") && !calls, "Auxiliary location rejected");
    state["day"] = 546;
    check(!run_management_request(request(cleanup), published, read, apply).at("success") && !calls, "Changed current observation rejected");
    state = house(); state["complete"] = false;
    check(!run_management_request(request(cleanup), state, read, apply).at("success") && !calls, "Partial observation rejected");
    state = house(); calls = 0;
    result = run_management_request(request({move("living", "B"), move("stray", "B", "AcceptStray")}), published, read,
        [&](const json&) { ++calls; });
    check(!result.at("success") && result.at("game_writes") && calls == 1, "Missing native effect stops remaining operations");
    result = run_management_request(request({move("living", "B")}), published, read, [&](const json&) { throw std::runtime_error("native failure"); });
    check(!result.at("success") && result.at("game_writes"), "Native failure reports possible partial writes");
    state = house(); calls = 0;
    unsigned reads = 0;
    result = run_management_request(request({move("living", "B")}), published,
        [&] { auto current = state; if (++reads > 1) current["source"]["session_id"] = "other"; return current; }, apply);
    check(!result.at("success") && calls == 0, "Session change immediately before native execution refused");
    reads = 0;
    result = run_management_request(request({move("living", "B")}), published,
        [&] { auto current = state; if (++reads > 1) current["house_scene_ready"] = false; return current; }, apply);
    check(!result.at("success") && calls == 0, "Scene exit immediately before native execution refused");
    state = house(); state["cats"][1]["in_adventure_box"] = true;
    check(!run_management_request(request({move("living", "B")}), state, read, apply).at("success") && !calls, "Adventure selection preserved");
    state = house(); state["cats"][1]["location_kind"] = "pending_delivery";
    check(!run_management_request(request({move("living", "B")}), state, read, apply).at("success") && !calls, "Pending delivery refused");
    state = house(); state["furniture"][0]["locked"] = true;
    check(cleanup_actions(state, false, true).empty(), "Locked poop excluded");
    check(!run_management_request(request(cleanup), state, read, apply).at("success") && !calls, "Locked poop cannot be forced in request");
}
}
int main() {
    try {
        tests();
        json observation{{"schema_version", 1}, {"scenes", json::array()}};
        for (const auto* type : {"House", "Tutorial", "TransitionScene"})
            observation["scenes"].push_back({{"name", type}, {"native_skip_component_scan", false},
                {"components", {{{"type", type}, {"native_quit_guard_c8_nonzero", false}, {"native_quit_guard_38_nonzero", false}}}}});
        check(native_save_blocker(observation).empty(), "Stable native save context allowed");
        for (const auto* type : {"AutoSaveOnQuitPreventer", "InventoryScreen2", "Shop"}) {
            auto blocked = observation;blocked["scenes"][0]["components"].push_back({{"type", type}});
            check(!native_save_blocker(blocked).empty(), "Native save blocker respected");
        }
        for (unsigned i : {1u, 2u}) {
            auto blocked = observation;blocked["scenes"][i]["components"][0][i == 1 ? "native_quit_guard_c8_nonzero" : "native_quit_guard_38_nonzero"] = true;
            check(!native_save_blocker(blocked).empty(), "Busy tutorial/transition cannot force persistence");
        }
        for (const auto* scene : {"Battle", "Event", "Shop", "CutScene", "ClassChooser", "Map"}) {
            auto blocked = observation;blocked["scenes"].push_back({{"name", scene}});
            check(!native_save_blocker(blocked).empty(), "Conflicting scene blocks House save");
        }
        observation["scenes"].erase(1);
        check(!native_save_blocker(observation).empty(), "Missing native context cannot imply save permission");
        check(!native_save_blocker(json::object()).empty(), "Incomplete native observation rejected");
        std::cout << checks << " management checks passed\n"; return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
