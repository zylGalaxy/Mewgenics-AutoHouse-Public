#include "expedition_controller.h"
#include "house_panel.h"
#include "autohouse/planning_slot.h"
#include "autohouse/diagnostics.h"
#include "autohouse/expedition.h"
#include "autohouse/expedition_pool.h"
#include "autohouse/live_house.h"
#include "autohouse/management.h"
#include "autohouse/test_food.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>

namespace autohouse {
using nlohmann::json;
namespace {
bool foreground() {
    const auto window=GetForegroundWindow();
    RECT client{},visible{};
    if(!window||!IsWindowVisible(window)||IsIconic(window)||GetWindow(window,GW_OWNER)||
       !GetClientRect(window,&client)||client.right<520||client.bottom<200||
       !GetWindowRect(window,&visible)||!MonitorFromRect(&visible,MONITOR_DEFAULTTONULL))return false;
    DWORD pid=0;
    GetWindowThreadProcessId(window,&pid);
    return pid==GetCurrentProcessId();
}
bool down(int key){return (GetAsyncKeyState(key)&0x8000)!=0;}
}
PoolController::PoolController(const json& input,const Catalog& catalog,std::filesystem::path path):
    config(daily_plan_config(input.at("daily"))),options(input.at("expedition")),output(std::move(path)) {
    preview_only=input.value("preview_only",false);
    box_enabled=!preview_only&&input.value("enable_box_transfer",false);
    strip=box_enabled&&input.value("right_strip",false);
    if(input.at("schema_version")!=1||input.at("save_id")!=test_food_save||
       input.at("catalog_version")!=catalog.data().at("catalog_version")||
       config.execute_moves||config.max_daily_adoptions||config.max_daily_disposals||
       !config.policy.asset_library_initialized||!verify_management_layout(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))))
        throw std::runtime_error("Expedition pool requires a scoped preview configuration");
    for(const auto& room:config.planner.at("rooms"))if(room.at("id")=="Floor1_Small"&&room.at("role")!="manual")
        throw std::runtime_error("Manual room must stay outside expedition pool");
}
void PoolController::publish(std::string phase,const std::string& error) {
    status["phase"]=phase;
    status["preview_only"]=preview_only;
    status["box_enabled"]=box_enabled;
    status["right_strip"]=strip;
    status["error"]=error;
    status["journal"]=journal;
    status["preview"]=preview;
    write_json(output,status);
    if(strip)return;
    // Use an owned, click-through Windows label. Do not replace in-game text,
    // capture mouse input or give a second window keyboard focus.
    if(!foreground())return;
    const auto owner=GetForegroundWindow();
    RECT client{};POINT anchor{};
    if(!GetClientRect(owner,&client)||client.right<520||client.bottom<200)return;
    anchor.x=(client.right-panel::width)/2;anchor.y=8;
    if(!ClientToScreen(owner,&anchor))return;
    HWND label=static_cast<HWND>(notice);
    if(!label||!IsWindow(label)) {
        label=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_LAYERED|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT,
            L"STATIC",L"",WS_POPUP|SS_CENTER|SS_CENTERIMAGE|SS_NOPREFIX,
            anchor.x,anchor.y,panel::width,panel::banner_height,owner,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!label)return;
        notice=label;
    }
    std::wstring message;
    if(phase=="planning")message+=L"正在核对出征资格和当晚配对…";
    else if(phase=="preview") {
        const auto n=preview.at("pool").size();
        message+=n?std::to_wstring(n)+(preview_only?L" 只候选    只读预览    Ctrl+H 高亮":L" 只候选    Ctrl+H 高亮    Ctrl+F7 集合"):L"没有符合条件的候选猫";
    } else if(phase=="choosing")message+=journal.contains("box_slots")?L"入盒已确认    Ctrl+F9 保留选择    recall 取回本批":L"请自行入箱，出发前按 Ctrl+F9 送回其余猫";
    else if(phase=="returned")message+=L"已归还剩余猫    留在盒内 "+std::to_wstring(status.at("observed").at("selected").size())+L" 只";
    else if(phase=="staging"||phase=="returning"||phase=="boxing"||phase=="recalling")
        message+=(phase=="boxing"?L"正在入盒":phase=="staging"?L"正在集合":L"正在归还")+std::wstring(L"    请暂缓拖动、过夜和出发");
    else message+=journal.is_null()?L"已停止，请核对状态后重新预览":L"已暂停，请松开鼠标并按 Ctrl+F9 核对归还";
    SetWindowTextW(label,message.c_str());
    if(!panel::show_banner(label,anchor,message)){
        DestroyWindow(label);
        notice=nullptr;
        return;
    }
    hide_after=GetTickCount64()+((phase=="returned"||phase=="stopped")?6500:30000);
}
void PoolController::tick(std::uintptr_t base,std::uintptr_t house,const Catalog& catalog,
        const std::function<json()>& capture,const std::function<void()>& mark_write,json& verified_readback,
        const std::function<json(const std::string&,bool)>& transfer_view) {
    const bool focus=foreground();
    const bool request_preview=down(VK_F6),stage=!preview_only&&down(VK_F7),finish=!preview_only&&down(VK_F9);
    const bool hot=focus&&down(VK_CONTROL)&&(int(request_preview)+stage+finish==1);
    const bool edge=hot&&!pressed;pressed=hot;
    const auto clock=GetTickCount64();
    if(notice&&(!focus||clock>=hide_after)) {
        DestroyWindow(static_cast<HWND>(notice));
        notice=nullptr;
    }
    try {
        if(worker.valid()) {
            if(worker.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready)return;
            preview=worker.get();
            if(!same_gameplay_observation(baseline,capture())) {
                preview=nullptr;throw std::runtime_error("House changed while planning. Preview again.");
            }
            publish("preview");return;
        }
        // Consume only in the foreground. Reject stale files without disrupting a transfer.
        bool from_window=false,boxing=false;
        json reviewed;
        if(!preview_only && focus && !hot && !down(VK_LBUTTON) && !down(VK_RBUTTON) && !down(VK_MBUTTON) && clock>=next_poll){
            next_poll=clock+(strip?12:200);
            const auto pending=output.parent_path()/L"expedition-request.json";
            const auto processing=output.parent_path()/L"expedition-processing.json";
            std::error_code ec;
            if(std::filesystem::exists(processing,ec)){
                // Never treat an interrupted handoff as a fresh move. Preserve the
                // old file for inspection and leave the current journal untouched.
                const auto archive=output.parent_path()/(L"expedition-interrupted-"+std::to_wstring(GetCurrentProcessId())+
                    L"-"+std::to_wstring(clock)+L".json");
                std::filesystem::rename(processing,archive,ec);
            }else if(!ec&&std::filesystem::exists(pending,ec)){
                json ack={{"accepted",false}};
                try{
                    std::filesystem::rename(pending,processing);
                    if(std::filesystem::file_size(processing)>65536)throw std::runtime_error("Request too large");
                    std::ifstream stream(processing);
                    const auto request=json::parse(stream);
                    stream.close();
                    ack["request_id"]=request.at("request_id");
                    auto subset=review_pool_request(status,request,clock);
                    const bool verify_card=request.at("op")=="verify_card";
                    const bool inspect=verify_card||request.at("op")=="inspect";
                    if(inspect){
                        if(!strip||!running.empty()||!awaiting.empty()||baseline.is_null())
                            throw std::runtime_error("No active candidate strip");
                        const auto started=std::chrono::steady_clock::now();
                        const auto& slots=request.at("slots");
                        const bool boxed=std::find(slots.begin(),slots.end(),request.at("cat_id"))!=slots.end();
                        if(!foreground()||down(VK_LBUTTON)||down(VK_RBUTTON)||GetTickCount64()>request.at("expires").get<std::uint64_t>())
                            throw std::runtime_error("Focus changed before opening card");
                        house_card(base,house,subset.at("pool").at(0),status.at("day").get<std::int64_t>(),boxed,
                                   verify_card?CardAction::VerifySelected:CardAction::Open);
                        ack["verified_only"]=verify_card;
                        ack["card_id"]=request.at("cat_id");
                        ack["card_us"]=std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now()-started).count();
                    }else if(request.at("op")=="pick"||request.at("op")=="unpick"){
                        if(!strip)throw std::runtime_error("Strip is not enabled");
                        if(!running.empty()||!awaiting.empty()||baseline.is_null())
                            throw std::runtime_error("Pending selection");
                        const bool take_back=request.at("op")=="unpick";
                        reviewed=transfer_view(request.at("cat_id").get<std::string>(),false);
                        const auto& actual=reviewed;
                        if(journal.is_null()){
                            if(actual.at("state_version")!=baseline.at("state_version")||
                               actual.at("day")!=baseline.at("day")||actual.at("cats").size()!=baseline.at("cats").size())
                                throw std::runtime_error("Refresh candidate list");
                            for(size_t i=0;i<actual.at("cats").size();++i)
                                for(auto field:{"id","native_id64","room_id","location_kind","in_adventure_box"})
                                    if(actual.at("cats")[i].at(field)!=baseline.at("cats")[i].at(field))
                                        throw std::runtime_error("Changed candidate positions");
                        }
                        auto prepared=journal;
                        if(!take_back){
                            // Only a row from the original reviewed pool can be appended.
                            // Bind its facts and position to the observation at this click.
                            subset["state_version"]=actual.at("state_version");
                            auto one=begin_expedition_pool(actual,subset);
                            locate_expedition_pool(one,expedition_geometry(base,house));
                            bind_box_batch(one,actual);
                            if(prepared.is_null()){
                                prepared=std::move(one);
                                prepared["state_version"]=status.at("state_version");
                                prepared["individual"]=true;
                            }else{
                                if(prepared.at("roster")!=one.at("roster")||prepared.at("box_slots")!=one.at("box_slots"))
                                    throw std::runtime_error("House changed during selection");
                                prepared["members"].push_back(one.at("members").at(0));
                                prepared["remaining"]=one.at("remaining");
                            }
                        }
                        if(prepared.at("box_slots")!=request.at("slots"))
                            throw std::runtime_error("Box changed during selection");
                        prepared["target"]=request.at("cat_id");
                        journal=std::move(prepared);
                        running=take_back?"recalling":"boxing";
                    }else if(subset.is_null()){
                        if(journal.is_null())throw std::runtime_error("Gathering already closed");
                        running=request.at("op")=="recall"?"recalling":"returning";
                    }else{
                        if(!journal.is_null()||!running.empty()||baseline.is_null())throw std::runtime_error("Busy");
                        preview=std::move(subset);
                        from_window=true;boxing=request.at("op")=="box";
                    }
                    if(!inspect)status["request_id"]=request.at("request_id");
                    ack["accepted"]=true;
                }catch(const std::exception& e){ack["error"]=e.what();}
                try{
                    write_json(output.parent_path()/L"expedition-result.json",ack);
                    std::filesystem::remove(processing,ec);
                }catch(const std::exception&){}
            }
        }
        // A return requested between transfers changes the next action, never
        // the deadline or the readback owed for the previous native call.
        if(edge&&finish&&!journal.is_null())running="returning";
        if(running.empty()?(!edge&&!from_window):clock<next_step)return;
        if(!focus||down(VK_LBUTTON)||down(VK_RBUTTON)||down(VK_MBUTTON)) {
            if(from_window)throw std::runtime_error("Focus lost before gathering");
            if(!running.empty())next_step=clock+200;
            return;
        }
        // Reuse the click observation only within this same tick. Readback always captures anew.
        const bool individual=strip&&!awaiting.empty()&&journal.contains("target")&&
            (running=="boxing"||running=="recalling");
        auto actual=!reviewed.is_null()?std::move(reviewed):individual?transfer_view(awaiting,true):capture();
        if(actual.at("save_id")!=test_food_save||(!actual.value("transfer_projection",false)&&actual.at("complete")!=true)||actual.at("house_scene_ready")!=true)
            throw std::runtime_error("Need current third-slot House");
        const auto blocker=native_save_blocker(actual.at("save_on_quit_observation"));
        if(!blocker.empty())throw std::runtime_error(blocker);
        if(edge&&request_preview&&journal.is_null()) {
            baseline=actual;preview=nullptr;
            status={{"session_id",actual.at("source").at("session_id")},{"save_id",test_food_save},
                {"day",actual.at("day")},{"state_version",actual.at("state_version")}};
            if(box_enabled){
                const auto& box=actual.at("expedition_box");
                json existing=json::object();
                for(const auto& c:actual.at("cats"))if(c.at("in_adventure_box")==true)
                    existing[c.at("id").get<std::string>()]=c.at("native_id64");
                status["box_preview"]={{"existing",existing},{"free",box.at("free")},{"slots",box.at("slots")}};
            }
            status["preview_id"]=++preview_id;
            publish("planning");
            worker=std::async(std::launch::async,[this,&catalog]{
                PlanningSlot slot;
                const auto daily=build_daily_plan(expedition_planning_input(baseline),config,catalog);
                const auto settings=planner_settings(baseline,config.planner);
                auto selection=options;
                if(strip)selection["strip_free_slots"]=baseline.at("expedition_box").at("free");
                auto result=expedition_preview(baseline,config.policy,settings,config.rules,selection,&daily);
                if(strip){
                    // Only compact appearance fields cross into the strip. Never send
                    // live graphics pointers or force a full capture for a thumbnail.
                    std::map<std::string,const json*> by_id;
                    for(const auto& c:baseline.at("cats"))by_id.emplace(c.at("id").get<std::string>(),&c);
                    for(auto& row:result.at("pool")){
                        const auto& c=*by_id.at(row.at("id").get<std::string>());
                        auto& look=row["appearance"];
                        look["build"]=baseline.at("game_build_id");
                        for(const char* field:{"physical_parts","equipment_slots","injuries","is_kitten","sex_presentation_code"})
                            if(c.contains(field))look[field]=c.at(field);
                        for(const char* field:{"class_id","old_state_raw","birth_day"})
                            if(c.contains("lifecycle")&&c.at("lifecycle").contains(field))
                                look[field]=c.at("lifecycle").at(field);
                    }
                }
                return result;
            });
            return;
        } else if(((edge&&stage)||from_window)&&journal.is_null()&&!preview.is_null()) {
            if(!same_gameplay_observation(baseline,actual))throw std::runtime_error("Stale pool preview");
            auto prepared=begin_expedition_pool(actual,preview);
            locate_expedition_pool(prepared,expedition_geometry(base,house));
            if(boxing)bind_box_batch(prepared,actual);
            journal=std::move(prepared);
            running=boxing?"boxing":"staging";awaiting.clear();baseline=nullptr;
            publish(running);
        }
        if(preview_only||running.empty())return;
        const bool recall=running=="recalling";
        const bool returning=running=="returning"||recall;
        const bool direct=running=="boxing"||recall;
        // A claim is tentative until the last UI guard passes. Focus can change
        // during capture or even while publishing the progress label.
        auto prior=journal;
        if(!direct&&journal.contains("box_slots")&&!awaiting.empty()){
            // Cancellation never initiates a second entry. Require the pending
            // cat to be either in the box or still outside before normal return.
            if(journal.at("phase")=="boxing")journal["phase"]="staging";
            else if(journal.at("phase")=="recalling")journal["phase"]="returning";
        }
        const auto step=direct?next_box_step(actual,journal,recall,awaiting):
            next_expedition_step(actual,journal,returning,awaiting);
        if(direct){
            prior=journal;
            if(!step.at("member").is_null()&&!recall)
                for(auto& m:prior.at("members"))if(m.at("id")==awaiting)m["claimed"]=false;
        }
        const auto& view=step.at("observation");
        status["observed"]=view;
        const auto& member=step.at("member");
        if(!member.is_null()) {
            status["pending"]=member.at("id");
            try {
                publish(running);
            } catch(...) {
                journal=std::move(prior);
                status["pending"]=nullptr;
                awaiting.clear();
                throw;
            }
            if(!foreground()||down(VK_LBUTTON)||down(VK_RBUTTON)||down(VK_MBUTTON)) {
                journal=std::move(prior);
                status["pending"]=nullptr;
                awaiting.clear();
                next_step=GetTickCount64()+200;
                publish(running);
                return;
            }
            bool submitted=false;
            try{
                transfer_pool_member(base,house,member,returning,[&]{
                    if(!foreground()||down(VK_LBUTTON)||down(VK_RBUTTON)||down(VK_MBUTTON))
                        throw std::runtime_error("Lost focus before transfer");
                    mark_write();
                    next_step=GetTickCount64()+200;
                    submitted=true;
                },direct);
            }catch(...){
                if(!submitted){
                    journal=std::move(prior);
                    status["pending"]=nullptr;
                    awaiting.clear();
                }
                throw;
            }
            next_step=GetTickCount64()+(strip&&direct?16:200);
            return;
        }
        running.clear();status["pending"]=nullptr;
        if(direct&&journal.contains("target")){
            const auto id=journal.at("target");
            if(recall){
                auto& members=journal.at("members");
                members.erase(std::remove_if(members.begin(),members.end(),[&](const auto& m){return m.at("id")==id;}),members.end());
                auto& entered=journal.at("entered");
                entered.erase(std::remove(entered.begin(),entered.end(),id),entered.end());
                journal["recalled"]=json::array();
            }
            if(!actual.value("transfer_projection",false))verified_readback=std::move(actual);
            journal.erase("target");
            journal["phase"]="choosing";
            publish("choosing");
        }else if(returning) {
            if(!view.at("blocked").empty())throw std::runtime_error("Unresolved members; inspect before retry");
            journal["phase"]="returned";
            publish("returned");journal=nullptr;preview=nullptr;
        } else {
            journal["phase"]="choosing";
            publish("choosing");
        }
    } catch(const std::exception& e) {
        // Cancellation still owes readback for a possibly submitted transfer.
        running.clear();
        if(!awaiting.empty())status["pending"]=awaiting;
        if(journal.is_null()){preview=nullptr;baseline=nullptr;}
        publish("stopped",e.what());
    }
}
}
