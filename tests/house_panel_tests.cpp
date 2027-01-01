#include "../src/runtime/house_panel.h"
#include <algorithm>
#include <fstream>
#include <iostream>

using namespace autohouse::panel;
static void check(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}
static void marker_surface(){
    auto dc=CreateCompatibleDC(nullptr);
    auto bmp=CreateBitmap(1280,720,1,32,nullptr);
    auto old=SelectObject(dc,bmp);
    check(old&&PatBlt(dc,0,0,1280,720,BLACKNESS),"marker canvas");
    check(!full_house(dc),"blank view");
    for(int y=317;y<=457;y+=10)SetPixelV(dc,995,y,RGB(100,100,100));
    check(!full_house(dc),"missing floor");
    for(int x=850;x<=970;x+=8)SetPixelV(dc,x,485,RGB(100,100,100));
    check(full_house(dc),"matched anchors");
    draw_markers(dc,{{200,300,false},{400,300,true}});
    check(GetPixel(dc,200,300)==RGB(0,0,0)&&GetPixel(dc,200,279)==RGB(255,212,35)&&
        GetPixel(dc,398,280)==RGB(75,239,255),"gold and cyan markers with clear centers");
    SelectObject(dc,old);DeleteObject(bmp);DeleteDC(dc);
}
static void render(const std::vector<Card>& pages,const std::filesystem::path& out){
    BITMAPINFO info{};
    auto& header=info.bmiHeader;
    header.biSize=sizeof(header);header.biWidth=width;header.biHeight=-height;
    header.biPlanes=1;header.biBitCount=32;
    auto dc=CreateCompatibleDC(nullptr);
    void* pixels=nullptr;
    auto image=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    check(dc&&image&&pixels,"DIB surface");
    const auto old=SelectObject(dc,image);
    draw_banner(dc,L"正在核对出征资格和当晚配对…");
    GdiFlush();
    check(GetPixel(dc,26,15)==RGB(250,208,113)&&GetPixel(dc,10,banner_height-1)==RGB(33,29,28),"banner chrome");
    for(size_t i=0;i<pages.size();++i){
        check(!pages[i].rows.empty()&&pages[i].rows.size()<=8,"card overflow");
        draw(dc,pages[i],i,pages.size());
        GdiFlush();
        check(GetPixel(dc,1,1)==RGB(33,29,28)&&GetPixel(dc,26,15)==RGB(250,208,113)&&
            GetPixel(dc,10,95)==RGB(231,227,216)&&GetPixel(dc,10,height-15)==RGB(67,59,55),"missing panel chrome");
        if(!out.empty()){
            BITMAPFILEHEADER file{};
            file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(header);
            file.bfSize=file.bfOffBits+width*height*4;
            const auto path=out/(std::to_string(i)+".bmp");
            check(!std::filesystem::exists(path),"refusing to overwrite image");
            std::ofstream os(path,std::ios::binary);
            os.write(reinterpret_cast<const char*>(&file),sizeof(file));
            os.write(reinterpret_cast<const char*>(&header),sizeof(header));
            os.write(static_cast<const char*>(pixels),width*height*4);
            check(bool(os),"failed to record bitmap");
        }
    }
    SelectObject(dc,old);DeleteObject(image);DeleteDC(dc);
}
namespace autohouse::panel {
struct PanelWindowTest {
    static void run(View v) {
        const int x=GetSystemMetrics(SM_XVIRTUALSCREEN)-2000;
        auto owner=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"Panel test",WS_POPUP,
            x,0,1280,720,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        check(owner!=nullptr,"offscreen owner");
        ShowWindow(owner,SW_SHOWNA);
        HousePanel p;
        const auto update=[&](int key=0){p.present(owner,v,true,key==VK_F5,key==VK_PRIOR,key==VK_NEXT);};
        update(VK_F5);
        check(p.window&&IsWindowVisible(p.window)&&GetWindow(p.window,GW_OWNER)==owner,"layered window");
        const auto mask=WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT;
        check((GetWindowLongW(p.window,GWL_EXSTYLE)&mask)==mask&&GetForegroundWindow()!=p.window,"input isolation");
        auto banner=CreateWindowExW(mask|WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP,
            x,8,width,banner_height,owner,nullptr,GetModuleHandleW(nullptr),nullptr);
        check(banner&&show_banner(banner,{x,8},L"正在集合")&&show_banner(banner,{x,8},L"正在归还"),"banner refresh");
        RECT bar{};
        check(IsWindowVisible(banner)&&GetForegroundWindow()!=banner&&GetWindowRect(banner,&bar)
            &&bar.right-bar.left==width&&bar.bottom-bar.top==banner_height,"banner size and focus");
        DestroyWindow(banner);
        RECT area{};POINT offset{16,56};
        check(ClientToScreen(owner,&offset)&&GetWindowRect(p.window,&area)&&area.left==offset.x&&area.top==offset.y,"position");
        update();update(VK_NEXT);update(VK_NEXT);
        check(p.page==1&&p.rendered==cards(v)[1],"held next key");
        update();update(VK_PRIOR);check(p.page==0,"previous page");
        p.present(nullptr,v,true,false,false,false);check(!p.window,"focus lost");
        update();check(p.window,"focus restored");
        auto other=v.snapshot;other["save_id"]="steamcampaign01.sav";
        p.present(owner,{other,v.session,v.version},true,false,false,false);
        check(!p.window&&!p.visible,"save changed");
        update(VK_F5);check(p.window,"reopen");
        p.present(owner,v,false,false,false,false);check(!p.window&&!p.visible,"scene ended");
        auto dead=v.snapshot;
        dead["collection"]=Json::parse(R"({"ready":true,"unread_count":1,"members":{"3":{"name":"纪念","native_id64":"303","unread":true,"death_day":560,"notification_session":"current"}}})");
        dead["collection"]["members"]["3"]["notification_session"]=std::string(v.session);
        p.present(owner,{dead,v.session,v.version},true,false,false,false);
        check(p.window&&!p.visible&&p.rendered.title=="收藏猫已死亡","one-shot notice");
        p.notice_until=0;
        p.present(owner,{dead,v.session,v.version},true,false,false,false);
        check(!p.window&&p.shown_deaths.size()==1,"no repeat notice");
        DestroyWindow(owner);
    }
};
}
int wmain(int argc,wchar_t** argv)try{
    if(argc==6&&std::wstring_view(argv[5])==L"--follow-selection"){
        auto s=Json::parse(std::ifstream(argv[1]));
        const auto receipt=Json::parse(std::ifstream(argv[2]));
        const auto selected=selected_members(receipt);
        check(selected.is_object(),"missing confirmed selection");
        const auto next=follow_selection(s,merge_selection(s.value("expedition_selection",Json(nullptr)),selected));
        check(next.is_object(),"snapshot mismatch");
        s["expedition_selection"]=next;
        const auto session=s.at("source").at("session_id").get<std::string>();
        render(cards({s,session,s.at("state_version").get<std::uint64_t>()}),argv[3]);
        check(!std::filesystem::exists(argv[4]),"refusing to overwrite snapshot");
        std::ofstream out(argv[4]);out<<s;
        check(bool(out),"cannot export replay");
        std::cout<<next.dump()<<"\n";
        return 0;
    }
    if(argc==6&&std::wstring_view(argv[5])==L"--simulate-reload"){
        auto s=Json::parse(std::ifstream(argv[1]));
        auto old=Json::parse(std::ifstream(argv[2]));
        s["source"]["session_id"]="test-reload";
        View v{s,"test-reload",1};
        const auto observe=[&](const Json& prior){
            const auto current=reconcile_interruption(s,old,prior);
            s.erase("expedition_recovery");
            if(current.is_object()&&!current.at("members").empty())s["expedition_recovery"]=current.at("members");
            return current;
        };
        const auto count=[&]{
            int n=0;
            for(const auto& card:cards(v))if(card.title.starts_with("上次集合"))n+=static_cast<int>(card.rows.size());
            return n;
        };
        const int expected=std::stoi(argv[3]);
        const auto initial=observe(nullptr);
        check(count()==expected,"unexpected recovery count");
        render(cards(v),argv[4]);
        if(expected){
            const auto receipt=old;
            old={{"session_id","test-reload"},{"save_id",s.at("save_id")},{"day",s.at("day")},
                 {"state_version",1},{"phase","planning"}};
            v.pool=&old;
            check(observe(initial)==initial&&count()==expected,"planning hides prior interruption");
            v.pool=nullptr;
            s["source"]["session_id"]="second-reload";v.session="second-reload";
            check(observe(Json::parse(initial.dump()))==initial&&count()==expected,"lost reminder on second restart");
            const auto& entry=initial.at("members").at(0);
            check(entry.size()==4&&!entry.contains("stage"),"stored an old command");
            auto& cat=*std::find_if(s["cats"].begin(),s["cats"].end(),[&](const auto& c){return c.at("id")==entry.at("id");});
            const auto outside=cat;
            cat["room_id"]=entry.at("origin");cat["location_kind"]="room";
            const auto resolved=observe(initial);
            check(count()==expected-1,"manual return still shown");
            cat=outside;old=receipt;
            check(observe(resolved)==resolved&&count()==expected-1,"consumed receipt revived a manual outing");
        }
        old["preview"]["pool"][0]["native_id64"]="preview-only-id";
        old["journal"]["members"][0]["native_id64"]="replaced";
        observe(nullptr);
        check(count()==0,"old member identity mismatch");
        old=Json::parse(std::ifstream(argv[2]));
        s["day"]=0;
        observe(nullptr);
        check(count()==0,"previous day");
        std::cout<<expected<<" outside in simulated reload\n";
        return 0;
    }
    if(argc==5){
        auto s=Json::parse(std::ifstream(argv[1]));
        auto pool=Json::parse(std::ifstream(argv[2]));
        const auto catalog=autohouse::Catalog::load(argv[3]);
        const auto session=s.at("source").at("session_id").get<std::string>();
        const auto pages=cards({s,session,s.at("state_version").get<std::uint64_t>(),&catalog,&pool});
        check(!pages.empty(),"no pages");
        render(pages,argv[4]);
        for(const auto& p:pages)std::cout<<p.title<<" "<<p.rows.size()<<"\n";
        return 0;
    }
    Json s={{"complete",true},{"house_scene_ready",true},{"snapshot_kind","live_house"},
        {"save_id","steamcampaign03.sav"},{"day",560},{"source",{{"session_id","current"}}},
        {"game_build_id","27561992"},{"house_type","House3"},{"food",123},{"food_capacity",500},{"coins",7199},
        {"global_appeal",95},{"stray_cat_ids",Json::array()},{"furniture",Json::array()},
        {"birth_enhancements",Json::object()},{"rooms",Json::array()},{"cats",Json::array()}};
    Json pool={{"session_id","current"},{"save_id",s["save_id"]},{"day",560},{"state_version",5},{"phase","preview"},
        {"preview",{{"pool",Json::array()}}}};
    for(int i=0;i<15;++i){
        const auto id=std::to_string(i);
        s["cats"].push_back({{"id",id},{"alive",true},{"stray",false},{"in_adventure_box",i==0},
            {"location_kind","room"},{"room_id",i?"Attic":"AdventureBox"},{"is_kitten",false},{"expedition_eligible",true}});
        pool["preview"]["pool"].push_back({{"id",id},{"name","样本"},{"skills",{"Sparks"}},{"passives",Json::array()}});
    }
    const auto original=s;
    {
        auto house=s;
        house["collection"]=Json::parse(R"({"ready":true,"members":{"1":{"name":"纪念","unread":true,"move_lock":false}},"status":{"1":"unlocated"}})");
        const auto pages=cards({house,"current",5});
        check(pages[1].title=="永久收藏" && pages[1].rows.at(0).second=="未读 · 已死亡 · 遗体未定位","memorial panel");
    }
    {
        auto house=s;
        auto route=Json::parse(R"({"profile_id":"p","status":"waiting_for_pedigree","pairs":[],"donor_gaps":[],
            "unavailable":[{"id":"1","reason":"pending_delivery"},{"id":"2","reason":"breeding_unknown"},
                           {"id":"3","reason":"breeding_ineligible"}]})");
        house["runtime_task_tracking"]={{"in_scope",true},{"ready",true},{"protected_ids",{"1","2","3"}},
                                         {"frontiers",Json::array({route})}};
        std::string labels;
        const auto pages=cards({house,"current",5});
        for(const auto& page:pages)if(page.title.starts_with("跨日任务"))
            for(const auto& row:page.rows)labels+=row.second;
        for(const auto* label:{"待送达","繁殖资格未知","暂不可繁殖","等待族谱确认"})
            check(labels.find(label)!=std::string::npos,"missing participant or pedigree explanation");
        render(pages,{});
    }
    {
        auto sample=s;
        auto& c=sample["cats"][0];c["native_id64"]="large-id";c["native_resident_history"]=true;
        c["name"]="甲";c["injured"]=false;c["retired"]=false;c["breeding_eligible"]=true;
        sample["rooms"]={{{"id","Attic"}},{{"id","Floor2_Large"}}};
        for(auto& room:sample["rooms"]){
            room["resident_count"]=0;
            room["base_attributes"]={{"Stimulation",0}};
            room["native_birth_rules"]={{"breed_suppression",false},{"prevent_kittens",false},{"comfort_multiplier_for_population",1}};
        }
        Json old={{"session_id","previous"},{"day",560},{"save_id",s["save_id"]},{"state_version",4},
                  {"game_build_id",s["game_build_id"]},{"phase","returned"}};
        old["journal"]=old;old["journal"]["schema_version"]=1;
        old["journal"]["members"]={{{"id","0"},{"origin","Attic"},{"native_id64","large-id"},{"claimed",true}}};
        old["preview"]=old["journal"];old["preview"]["pool"]=old["journal"]["members"];
        old["pending"]=nullptr;
        old["observed"]={{"blocked",Json::array()},{"outside",Json::array()},{"selected",{"0"}}};
        {
            auto interrupted=old;
            interrupted["phase"]="choosing";interrupted["journal"]["phase"]="choosing";
            auto current=sample;
            auto& member=current["cats"][0];
            member["room_id"]=nullptr;member["in_adventure_box"]=false;member["location_kind"]="outside_or_unassigned";
            const auto pending=reconcile_interruption(current,interrupted,nullptr);
            check(pending.at("members").size()==1,"outside resident needs review");
            for(const auto* phase:{"boxing","recalling"}){
                auto box=interrupted;
                box["phase"]=box["journal"]["phase"]=phase;
                check(reconcile_interruption(current,box,nullptr)==pending,"recover interrupted box transfer without replay");
            }
            auto mixed=interrupted;
            Json missing={{"id","absent"},{"origin","Attic"},{"native_id64","departed"},{"claimed",true}};
            mixed["journal"]["members"].push_back(missing);
            mixed["preview"]["pool"].push_back(missing);
            check(reconcile_interruption(current,mixed,nullptr)==pending,"absent companion hides outside resident");
            auto reused=current;
            auto replacement=member;
            replacement["id"]="absent";replacement["native_id64"]="different";
            reused["cats"].push_back(replacement);
            check(reconcile_interruption(reused,mixed,nullptr)==pending,"reused companion ID hides outside resident");
            reused["cats"].back().erase("native_id64");
            check(reconcile_interruption(reused,mixed,nullptr)==pending,"unknown companion identity hides outside resident");
            mixed["preview"]["pool"].back()["origin"]="Floor2_Large";
            check(reconcile_interruption(current,mixed,nullptr).is_null(),"contradictory receipt imported");
            const auto recovered=reconcile_interruption(current,nullptr,Json::parse(pending.dump()));
            check(recovered==pending,"reminder survives replacement of original receipt");
            const auto resolved=reconcile_interruption(sample,interrupted,pending);
            check(resolved.at("members").empty()&&reconcile_interruption(current,interrupted,resolved)==resolved,
                  "boxing clears reminder permanently");
            member["native_id64"]="new";
            check(reconcile_interruption(current,nullptr,pending).at("members").empty(),"reused ID ignored");
            current["save_id"]="steamcampaign01.sav";
            check(reconcile_interruption(current,interrupted,pending).is_null(),"different slot");
        }
        const auto selected=selected_members(old);
        check(selected.is_object()&&selected["members"].size()==1,"selection from completed receipt");
        const auto boxed=follow_selection(sample,selected);
        check(boxed["members"][0]["status"]=="boxed","same day in box");
        c["in_adventure_box"]=false;c["room_id"]="Attic";
        const auto home=follow_selection(sample,boxed);
        check(home["members"][0]["status"]=="home"&&!home["members"][0].contains("returned_day"),"cancellation not a journey");
        check(!home["members"][0].contains("first_housed"),"old receipt cannot invent a before-state");
        old["journal"]["members"][0]["before_staging"]={{"injured",false},{"retired",false},{"level",0},
            {"breeding_eligible",true},{"expedition_eligible",true},{"class_id","Colorless"},{"stage",{0,1}}};
        const auto tracked=selected_members(old);
        check(!tracked.at("members")[0].at("before_staging").contains("stage"),"do not retain command data");
        {
            auto staged=tracked,house=sample;
            auto& cat=house["cats"][0];
            staged["members"][0]["before_staging"]["facts"]=Json::parse(R"({
              "active_skill_slots":{"Flash":"Flash","Lost":"Lost"},"passive_slots":{"P":1},
              "parts":{"arm_left":1,"arm_right":1},"defects":{},"disorder_slots":{},"injuries":{}})");
            cat["active_skill_slots"]={"Flash2","New"};
            cat["passive_slots"]=Json::array({{{"id","P"},{"tier",2}}});
            cat["disorder_slots"]=Json::array({{{"id","D"},{"tier",1}}});
            cat["physical_parts"]=Json::parse(R"([{"slot":"arm_left","part_id":9,"birth_defect":true},{"slot":"arm_right","part_id":1,"birth_defect":false}])");
            cat["injury_counts"]=std::vector<int>(16,0);cat["injury_counts"][3]=1;cat["injured"]=true;
            auto first=follow_selection(house,staged);
            const auto& entry=first.at("members")[0].at("entry_changes");
            check(entry.size()==8&&entry.dump().find("arm_right")==std::string::npos,"actual side and tier changes only");
            check(entry[0]["kind"]=="changed"&&entry[0]["to"]=="Flash2","active upgrade not removal");
            cat["injury_counts"][3]=0;cat["injured"]=false;house["day"]=561;
            auto now=follow_selection(house,Json::parse(first.dump()));
            check(now.at("members")[0].at("entry_changes")==entry&&now["members"][0]["since_first_housed"].size()==1&&
                  now["members"][0]["since_first_housed"][0]["kind"]=="lost","later recovery not first return");
            cat.erase("disorder_slots");
            check(follow_selection(house,now)["members"][0]["since_first_housed"].size()==1,"unknown disorder not healing");
        }
        const auto cancelled=follow_selection(sample,tracked);
        check(cancelled.at("members")[0].at("first_housed").at("day")==560&&
              !cancelled.at("members")[0].contains("returned_day"),"first room observation is not proof of travel");
        auto absent=sample;absent["cats"].erase(0);absent["day"]=561;
        const auto missing=follow_selection(absent,boxed);
        check(missing["members"][0]["status"]=="not_observed"&&!missing["members"][0].contains("name"),"missing is not death");
        check(follow_selection(sample,missing).is_null(),"rewind");
        sample["day"]=562;c["injured"]=true;c["retired"]=true;c["room_id"]="Floor2_Large";
        c["injuries"]=Json::parse(R"([{"native_index":5,"count":2,"metadata":{"name":{"zh-cn":"腿断了"}}},{"native_index":7,"count":1}])");
        c["lifecycle"]={{"class_id","Butcher"},{"level",4}};
        auto direct=follow_selection(sample,tracked);
        {
            auto house=sample;
            auto& patient=house["cats"][0];
            auto& counts=patient["injury_counts"]=std::vector<int>(16,0);
            counts[5]=2;counts[7]=1;
            auto baseline=follow_selection(house,tracked);
            check(!baseline.at("members")[0].contains("last_injury_change"),"no invented injury history");
            house["day"]=563;counts[5]=1;counts[7]=2;
            patient["injuries"][0]["count"]=1;patient["injuries"][1]["count"]=2;
            auto partial=follow_selection(house,Json::parse(baseline.dump()));
            const auto& diff=partial.at("members")[0].at("last_injury_change").at("changes");
            check(diff.size()==2&&diff[0].at("from")==2&&diff[0].at("to")==1&&diff[1].at("to")==2,
                  "same total can conceal injury changes");
            check(follow_selection(house,partial)==partial,"repeat observation preserves change");
            auto gap=absent;gap["day"]=564;
            const auto away=follow_selection(gap,partial);
            house["day"]=565;counts[5]=0;counts[7]=0;patient["injured"]=false;
            auto healed=follow_selection(house,away);
            const auto& latest=healed.at("members")[0].at("last_injury_change");
            check(latest.at("from_day")==563&&latest.at("day")==565&&latest.at("changes")[0].at("name")=="腿断了",
                  "healing keeps last name and observed interval");
            house["day"]=566;counts[5]=1;
            check(follow_selection(house,healed).at("members")[0].at("last_injury_change")==latest,
                  "inconsistent counts are not a new observation");
            const auto uncertain=follow_selection(house,healed).at("members")[0];
            check(uncertain.at("health_unconfirmed")==true&&!uncertain.contains("injured")&&
                uncertain.at("last_housed_health").at("day")==565,"conflicting inputs cannot imply healing");
            auto corrupt=healed;
            corrupt["members"][0]["last_injury_change"]={{"changes",nullptr}};
            auto invalid=house;
            invalid["cats"][0]["injury_counts"]=Json::array({-1});
            auto checked=follow_selection(invalid,corrupt);
            check(!checked.at("members")[0].contains("last_injury_change")&&
                checked["members"][0]["health_unconfirmed"]==true,"malformed optional health history isolated");
            auto missingCounts=house;
            missingCounts["cats"][0].erase("injury_counts");
            check(!follow_selection(missingCounts,healed).at("members")[0].contains("injured"),"no healing from missing counters");
            patient["injured"]=true;patient["injuries"].erase(1);
            patient.erase("injuries");
            auto relapse=follow_selection(house,Json::parse(healed.dump()));
            check(relapse.at("members")[0].at("last_injury_change").at("changes")[0].at("from")==0,
                  "injury after healing");
            check(relapse.at("members")[0].at("injuries")[0].at("name")=="腿断了"&&
                relapse.at("members")[0].at("injuries")[0].at("count")==1,"counts authoritative without catalog row");
            auto boxedAgain=house;
            boxedAgain["cats"][0].update(Json{{"in_adventure_box",true},{"room_id","AdventureBox"}});
            check(follow_selection(boxedAgain,healed)["members"][0]["last_housed_health"]["day"]==565,
                "box never advances the health baseline");
            auto replaced=house;
            replaced["cats"][0]["native_id64"]="replacement";
            const auto mismatch=follow_selection(replaced,relapse);
            check(mismatch["members"][0]["status"]=="identity_mismatch"&&
                mismatch["members"][0]["last_housed_health"]==relapse["members"][0]["last_housed_health"],
                "identity mismatch cannot advance injury history");
            auto secondBatch=tracked;
            secondBatch["state_version"]=99;secondBatch["day"]=566;
            secondBatch["members"][0]["id"]="2";
            const auto carried=merge_selection(follow_selection(boxedAgain,relapse),secondBatch);
            check(carried.at("earlier")[0].at("last_injury_change")==relapse.at("members")[0].at("last_injury_change"),
                "unresolved older batch preserves last confirmed injury change");
            house["expedition_selection"]=relapse;
            auto pages=cards({house,"current",5});bool found=false;
            for(const auto& page:pages)for(const auto& [label,value]:page.rows)
                if(label=="565→566 日伤势变化"&&value.find("0 → 1")!=std::string::npos)found=true;
            check(found,"injury comparison visible in panel");
        }
        const auto first_room=direct.at("members")[0].at("first_housed");
        check(first_room.at("day")==562&&first_room.at("level")==4&&first_room.at("injuries")[0].at("count")==2&&
              first_room.at("retired")==true&&!direct["members"][0].contains("returned_day"),"direct scene re-entry");
        const auto back=follow_selection(sample,Json::parse(missing.dump()));
        {
            auto second=selected;
            second["session_id"]="second";second["day"]=561;
            second["members"][0]["id"]="1";second["members"][0]["native_id64"]="second-native";
            auto current=absent;
            auto& next_cat=current["cats"][0];
            next_cat["native_id64"]="second-native";next_cat["native_resident_history"]=true;
            next_cat["room_id"]="AdventureBox";next_cat["in_adventure_box"]=true;
            const auto both=follow_selection(current,merge_selection(missing,second));
            check(both.at("members").size()==1&&both["members"][0]["status"]=="boxed"&&
                  both["earlier"][0]["selected_day"]==560&&both["earlier"][0]["status"]=="not_observed",
                  "new selection preserves earlier missing resident separately");
            check(merge_selection(Json::parse(both.dump()),second)==both,"restart does not duplicate earlier members");
            check(merge_selection(both,selected,true)==both,"stale receipt cannot replace later selection on restart");
            check(merge_selection(both,selected)==selected,"fresh selection after rollback drops future history");
            current["day"]=562;
            current["cats"].push_back(c);
            auto& first=current["cats"].back();
            first["location_kind"]="pending_delivery";first["room_id"]="HousePipe";
            const auto waiting=follow_selection(current,both);
            check(waiting["earlier"][0]["status"]=="pending_delivery"&&!waiting["earlier"][0].contains("returned_day"),
                  "pending delivery is not a return");
            first=c;
            const auto arrived=follow_selection(current,Json::parse(waiting.dump()));
            check(arrived.at("earlier")[0].at("returned_day")==562&&arrived["earlier"][0]["injured"]==true&&
                  arrived.at("members")[0].at("status")=="boxed","old member returns while new selection stays boxed");
            auto third=second;third["state_version"]=7;third["day"]=562;
            check(!merge_selection(arrived,third).contains("earlier"),"resolved and reselected IDs leave older list");
            third["members"][0]["id"]="2";
            const auto carried=merge_selection(waiting,third);
            check(carried["earlier"].size()==2&&carried["earlier"][1]["selected_day"]==560,
                  "third selection keeps the original selection day");
            third["game_build_id"]="different";
            check(!merge_selection(waiting,third).contains("earlier"),"unrelated build must not inherit earlier selections");
        }
        check(back["members"][0]["status"]=="other_room"&&back["members"][0]["returned_day"]==562&&
            back["members"][0]["injured"]==true&&back["members"][0]["retired"]==true&&
            back["members"][0]["breeding_eligible"]==true,"return after absence updates location and status");
        check(follow_selection(sample,back)==back,"idempotent selection readback");
        check(back["members"][0]["injuries"][0]["name"]=="腿断了"&&back["members"][0]["injuries"][0]["count"]==2&&
            back["members"][0]["injuries"][1]["name"]=="伤势 #7","localized injury count and fallback");
        absent["day"]=562;
        const auto again=follow_selection(absent,back);
        sample["day"]=563;c["injured"]=false;
        const auto recovered=follow_selection(sample,Json::parse(direct.dump()));
        check(recovered.at("members")[0].at("first_housed")==first_room&&!recovered.at("members")[0].contains("injuries"),
              "healing does not rewrite first room observation");
        const auto healed=follow_selection(sample,again);
        check(healed["members"][0]["returned_day"]==563&&!healed["members"][0].contains("injuries"),
            "second absence on return day and cleared injury details");
        c["alive"]=false;
        const auto dead=follow_selection(sample,healed);
        check(dead["members"][0]["status"]=="dead","confirmed death");
        absent["day"]=564;
        const auto removed=follow_selection(absent,dead);
        check(removed["members"][0]["status"]=="dead_removed"&&removed["members"][0]["confirmed_dead_day"]==563,
            "confirmed death survives removal without inventing a new departure");
        c["native_id64"]="different";
        const auto other=follow_selection(sample,back);
        check(other["members"][0]["status"]=="identity_mismatch"&&!other["members"][0].contains("retired"),"no borrowed identity");
        sample["save_id"]="steamcampaign01.sav";check(follow_selection(sample,back).is_null(),"wrong save");
        sample["save_id"]=s["save_id"];sample["complete"]=false;check(follow_selection(sample,back).is_null(),"partial");
        old["journal"]["members"][0]["return_requested"]=true;
        check(selected_members(old).is_null(),"conflicting return");
        old["observed"]["selected"]=Json::array();
        check(selected_members(old).is_null(),"empty selection");
    }
    View view{s,"current",5,nullptr,&pool};
    const auto pages=cards(view);
    check(pages.size()==4&&pages[1].rows.size()==8&&pages[2].rows.size()==7,"pool pagination");
    check(pages[1].rows[0].second.find("出征盒")!=std::string::npos,"live box membership");
    render(pages,{});
    PanelWindowTest::run(view);
    marker_surface();
    check(s==original,"modified snapshot");
    {
        auto scene=s,receipt=pool;
        scene["cats"]=Json::array({scene.at("cats")[1]});
        auto& cat=scene["cats"][0];
        cat["user_protected"]=false;cat["native_id64"]="abc";
        receipt["preview"]["pool"]=Json::array({receipt.at("preview").at("pool")[1]});
        receipt["preview"]["pool"][0]["native_id64"]="abc";
        View current{scene,"current",5,nullptr,&receipt};
        auto geometry=Json::parse(R"({"rooms":{"Floor1_Large":[0,18,0,9],"Floor2_Large":[17,35,8,17],"Attic":[-1,36,16,27]},"centers":{"1":[1,1]},"boxed":{"1":false}})");
        auto marks=markers(current,geometry);
        check(marks.size()==1&&marks[0].x==174&&marks[0].y==670&&!marks[0].boxed,"marker projection");
        current.version=6;check(markers(current,geometry).empty(),"stale highlight");
        receipt["phase"]="choosing";geometry["boxed"]["1"]=true;
        geometry["centers"]["1"]={34,9};
        marks=markers(current,geometry);
        check(marks.size()==1&&marks[0].x==982&&marks[0].y==472&&marks[0].boxed,"boxed highlight");
        cat["native_id64"]="other";check(markers(current,geometry).empty(),"reused ID highlighted");
        cat["native_id64"]="abc";receipt["phase"]="returned";
        check(markers(current,geometry).empty(),"returned highlight");
    }
    s["cats"][1]["alive"]=false;
    s["cats"][1]["user_protected"]=true;
    check(cards(view).back().rows.at(0).second=="手动锁 · 已死亡","dead locked cat missing");
    s=original;
    view.version=6;
    check(cards(view)[1].subtitle.find("重新预览")!=std::string::npos,"stale preview");
    pool["phase"]="choosing";
    check(cards(view)[1].rows.size()==8,"active pick survives position refresh");
    s["cats"][0]["in_adventure_box"]=false;
    check(cards(view)[1].rows[0].second.starts_with("待核对"),"conflicting box flags");
    s=original;
    s["cats"][0]["native_id64"]="123";
    pool["journal"]["members"]=Json::array({{{"id","0"},{"native_id64","456"}}});
    check(cards(view)[1].rows[0].second.starts_with("待核对"),"changed identity");
    pool["phase"]="stopped";
    check(cards(view)[1].subtitle.find("Ctrl+F9")!=std::string::npos,"paused recovery");
    pool["day"]=559;
    check(cards(view)[1].rows.size()==5,"prior day leaked");
    s["save_id"]="steamcampaign01.sav";
    check(cards(view).size()==2,"other save leaked pool");
    view.session="other";check(cards(view).empty(),"session mismatch");
    view.session="current";s["complete"]=false;
    check(cards(view).empty(),"partial snapshot");
    std::cout<<"House panel checks passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
