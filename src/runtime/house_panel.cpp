#include "house_panel.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>

namespace autohouse::panel {
using std::string;
using std::to_string;
namespace {
string room_name(const string& id) {
    static const std::map<string,string> names{
        {"Floor1_Small","一楼小房"},{"Floor1_Large","一楼大房"},{"Floor2_Small","二楼小房"},
        {"Floor2_Large","二楼大房"},{"Attic","阁楼"},{"AdventureBox","出征盒"},{"HousePipe","待送达"},{"","屋外"}};
    return names.contains(id)?names.at(id):id;
}
string decimal(const Json& n) {
    if(!n.is_number())return "未知";
    auto text=to_string(std::round(n.get<double>()*10.)/10.);
    text.resize(text.find('.')+2);
    return text;
}
string enabled(bool value){return value?"开":"关";}
string skills(const Json& cat,const Catalog* catalog) {
    string result;
    for(const auto* k:{"skills","passives"})for(const auto& entry:cat.at(k)) {
        auto id=entry.get<string>();
        if(catalog)if(const auto* def=catalog->find(string(k)=="skills"?"abilities":"passives",id)) {
            const auto label=def->at("name").value("zh-cn","");
            if(!label.empty())id=label;
        }
        if(!result.empty())result+=" · ";
        result+=id;
    }
    return result.empty()?"无已知技能":result;
}
using Rows=std::vector<std::pair<string,string>>;
void add(std::vector<Card>& pages,const string& title,const string& subtitle,const Rows& rows) {
    constexpr size_t chunk=8;
    for(size_t i=0;i<rows.size();i+=chunk){
        const auto label=rows.size()<=chunk?title:title+"   "+to_string(i/chunk+1)+"/"+to_string((rows.size()+chunk-1)/chunk);
        pages.push_back({label,subtitle,Rows(rows.begin()+i,rows.begin()+std::min(rows.size(),i+chunk))});
    }
}
void selection_cards(std::vector<Card>& pages,const Json& selection,const std::set<string>& tasks,bool earlier){
    const auto& members=selection.at(earlier?"earlier":"members");
    Rows rows;
    for(const auto& member:members){
        const auto id=member.at("id").get<string>();
        const auto state=member.at("status").get<string>();
        const auto origin=room_name(member.at("origin").get<string>());
        string label="位置待核对";
        if(state=="home")label="在原房 "+origin;
        if(state=="other_room")label=origin+" → "+room_name(member.at("room_id").get<string>());
        if(state=="boxed")label="仍在盒内 · 原房 "+origin;
        if(state=="outside")label="屋外 · 原房 "+origin;
        if(state=="pending_delivery")label="待送达 · 原房 "+origin;
        if(state=="not_observed")label="未观察到 · 原房 "+origin;
        if(state=="identity_mismatch")label="身份不符 · 暂停关联";
        if(state=="dead")label="已确认死亡";
        if(state=="dead_removed")label="第 "+member.at("confirmed_dead_day").dump()+" 日曾确认死亡 · 当前未见";
        if(tasks.contains(id)&&state!="identity_mismatch")label+=" · 任务保护";
        if(earlier)label+=" · "+member.at("selected_day").dump()+" 日入箱";
        rows.emplace_back(id+"  "+member.value("name",""),label);
        if(state!="identity_mismatch"&&member.contains("first_housed")&&member.contains("before_staging")){
            const auto& first=member.at("first_housed");
            const auto& before=member.at("before_staging");
            string info=room_name(first.at("room_id").get<string>());
            if(first.value("injured",false))info+="  受伤";
            if(first.value("retired",false))info+="  退休";
            if(before.contains("level")&&first.contains("level")&&before.at("level")!=first.at("level"))
                info+="  等级 "+before.at("level").dump()+" → "+first.at("level").dump();
            rows.emplace_back(first.at("day").dump()+" 日首次回房",info);
        }
        if(state=="home"||state=="other_room"){
            string info;
            if(member.value("health_unconfirmed",false))info+="伤势待核对  ";
            else if(member.value("injured",false))info+="受伤  ";
            else if((member.contains("last_injury_change")||(member.contains("first_housed")&&member.at("first_housed").value("injured",false)))&&
                    member.contains("injured")&&member.at("injured")==false)info+="已伤愈  ";
            if(member.value("retired",false))info+="退休  ";
            info+=!member.contains("breeding_eligible")?"繁殖未知":member.at("breeding_eligible")==true?"可繁殖":"不可繁殖";
            if(member.contains("expedition_eligible"))info+=member.at("expedition_eligible")==true?"  可出征":"  不可出征";
            rows.emplace_back(member.contains("returned_day")?"第 "+member.at("returned_day").dump()+" 日再次在舍":"在舍状态",info);
            if(member.contains("injuries"))for(const auto& injury:member.at("injuries"))
                rows.emplace_back(id+"  伤势",injury.at("name").get<string>()+" × "+injury.at("count").dump());
            if(member.contains("last_injury_change")){
                const auto& delta=member.at("last_injury_change");
                const auto when=delta.at("from_day")==delta.at("day")?delta.at("day").dump():
                    delta.at("from_day").dump()+"→"+delta.at("day").dump();
                for(const auto& change:delta.at("changes"))
                    rows.emplace_back(when+" 日伤势变化",change.at("name").get<string>()+"  "+
                        change.at("from").dump()+" → "+change.at("to").dump());
            }
        }
    }
    if(earlier)add(pages,"此前入箱跟踪","此前各批次 · 未观察到不代表死亡",rows);
    else add(pages,"上次入箱记录","第 "+selection.at("day").dump()+" 日选择 · 仅核对现状，不推断冒险结算",rows);
}
}
std::vector<Card> cards(const View& v) {
    const auto& s=v.snapshot;
    if(!s.is_object()||!s.value("complete",false)||!s.value("house_scene_ready",false)||
        s.value("snapshot_kind","")!="live_house"||v.session.empty()||
        s.at("source").value("session_id","")!=v.session||!v.version)return {};
    std::vector<Card> pages;
    const auto save=s.at("save_id").get<string>();
    const auto identity=save+"     第 "+s.at("day").dump()+" 日     最近观察 #"+to_string(v.version);
    const auto bound=[&](const Json* report){
        return report&&report->is_object()&&report->value("session_id","")==v.session&&
            report->value("save_id","")==save&&report->at("day")==s.at("day");
    };
    const auto tracking=s.value("runtime_task_tracking",Json::object());
    const bool tracked=tracking.value("in_scope",false);
    const bool ready=tracked&&tracking.value("ready",false);
    const auto tasks=ready?tracking.at("protected_ids").get<std::set<string>>():std::set<string>{};
    const bool pool=v.pool&&save=="steamcampaign03.sav";
    unsigned live=0,dead=0,boxed=0,young=0,loose=0,eligible=0;
    std::map<string,const Json*> residents;
    Rows protected_rows;
    for(const auto& c:s.at("cats")){
        const auto id=c.at("id").get<string>();
        residents.emplace(id,&c);
        const bool manual_lock=c.value("user_protected",false);
        if(manual_lock||tasks.contains(id)){
            string reason=manual_lock?(tasks.contains(id)?"手动锁 · 任务":"手动锁"):"任务保护";
            if(c.at("alive")==false)reason+=" · 已死亡";
            else if(c.at("alive")!=true)reason+=" · 状态未知";
            else if(c.at("stray")==true)reason+=" · 野猫";
            protected_rows.emplace_back(id+"  "+c.value("name",""),reason);
        }
        if(c.at("alive")==false){++dead;continue;}
        if(c.at("alive")!=true||c.at("stray")==true)continue;
        if(c.at("in_adventure_box")==true)++boxed;
        else if(c.at("location_kind")=="room") {
            ++live;
            young+=c.at("is_kitten")==true;
            eligible+=c.at("expedition_eligible")==true;
        } else ++loose;
    }
    add(pages,"猫舍总览",identity,{
        {"在房活猫",to_string(live)+" 只     幼猫 "+to_string(young)+" 只"},
        {"食物",s.at("food").dump()+" / "+s.at("food_capacity").dump()+"     金币 "+s.at("coins").dump()},
        {"家具",to_string(s.at("furniture").size())+" 件     吸引力 "+decimal(s.at("global_appeal"))},
        {"待检查","死亡 "+to_string(dead)+"     野猫 "+to_string(s.at("stray_cat_ids").size())+"     屋外等 "+to_string(loose)},
        {"出征资格","在房 "+to_string(eligible)+"     已入箱 "+to_string(boxed)},
        {"任务保护",!tracked?"未启用":ready?to_string(tasks.size())+" 只":"未就绪 · 请检查记录"},
        {"管理入口",pool?"出征候选群实验":s.value("management_ready",false)?"管理已就绪":"管理未就绪"},
        {"游戏版本",s.at("game_build_id").get<string>()+"     "+s.at("house_type").get<string>()}
    });
    if(s.contains("collection")){
        const auto& ledger=s.at("collection");
        Rows rows;
        if(!ledger.at("ready").get<bool>())rows.emplace_back("台账待核对","已暂停猫的处置和移动");
        else for(const auto& [id,m]:ledger.at("members").items()){
            const auto& state=ledger.at("status").at(id);
            string label=state=="conflict"?"身份待核对":state=="unlocated"?"已死亡 · 遗体未定位":
                state=="dead"?"已死亡 · 禁止清理":state=="alive"?"存活":"位置待核对";
            if(m.at("unread")==true)label="未读 · "+label;
            if(m.at("move_lock")==true)label+=" · 移动锁";
            rows.emplace_back("★ "+id+"  "+m.at("name").get<string>(),label);
        }
        add(pages,"永久收藏","死亡提醒可在收藏窗口标为已读",rows);
    }
    if(s.contains("expedition_recovery")){
        Rows interrupted;
        for(const auto& entry:s.at("expedition_recovery")){
            const auto id=entry.at("id").get<string>();
            interrupted.emplace_back(id+"  "+entry.value("name",""),"屋外    原房 "+room_name(entry.at("origin")));
        }
        add(pages,"上次集合待核对","仅供手动核对 · 不重放旧操作，已入箱猫不列出",interrupted);
    }
    if(pool) {
        Rows members;
        const auto* state=v.pool;
        string hint="Ctrl+F6  计算候选群";
        if(bound(state)){
            const auto phase=state->value("phase","");
            const bool stale=phase=="preview"&&state->at("state_version")!=v.version;
            if(stale)hint="快照已变化，按 Ctrl+F6 重新预览";
            else if(phase=="planning")hint="正在复核当晚配对，请稍候";
            else if(phase=="preview")hint=state->value("preview_only",false)?"只读预览    Ctrl+H  开关高亮":"Ctrl+H  高亮    Ctrl+F7  集合到出征盒旁";
            else if(phase=="choosing")hint="自行拖入盒子，出发前按 Ctrl+F9 归还其余猫";
            else if(phase=="returned")hint="归还已结束 · Ctrl+F6 重新计算";
            else if(phase=="boxing")hint="正在入盒，请勿拖动、出发或退出";
            else if(phase=="recalling")hint="正在取回，请勿拖动、出发或退出";
            else if(phase=="staging"||phase=="returning")hint="正在移动，请勿拖动、出发或退出";
            else if(phase=="stopped")hint=state->contains("journal")&&state->at("journal").is_object()?
                "已暂停 · 松开鼠标，按 Ctrl+F9 核对归还":"已停止 · 检查回执后重新预览";
            if(!stale&&state->contains("preview")&&state->at("preview").is_object()){
                std::map<string,string> identities;
                const bool active=state->contains("journal")&&state->at("journal").is_object();
                if(active)for(const auto& member:state->at("journal").at("members"))
                    identities.emplace(member.at("id").get<string>(),member.at("native_id64").get<string>());
                for(const auto& entry:state->at("preview").at("pool")){
                    const auto id=entry.at("id").get<string>();
                    string location="待核对";
                    if(residents.contains(id)){
                        const auto& cat=*residents.at(id);
                        const auto& room=cat.at("room_id");
                        if(cat.at("alive")==true&&(!active||(identities.contains(id)&&cat.at("native_id64")==identities.at(id)))&&
                           cat.at("in_adventure_box")== (room=="AdventureBox")){
                            if(room.is_string()&&!room.get_ref<const string&>().empty())location=room_name(room.get<string>());
                            else if(cat.at("location_kind")=="outside_or_unassigned")location="屋外";
                        }
                    }
                    if(residents.contains(id)&&residents.at(id)->value("collection_guard","")=="collection")
                        location="★ 出征有风险 · "+location;
                    members.emplace_back(id+"  "+entry.value("name",""),location+"    "+skills(entry,v.catalog));
                }
                if(members.empty()&&phase=="preview")hint="当前没有符合条件的候选猫";
            }
        }
        if(members.empty())members={{"预览","Ctrl+F6     复核资格和预定亲本"},{"集合","Ctrl+F7     仅在预览有效时执行"},
            {"入箱","自行挑选并拖入出征盒"},{"归还","Ctrl+F9     取消时也可全部归还"},{"注意","归还结束前不要过夜、退出或出发"}};
        add(pages,"出征候选群",hint,members);
    }
    if(s.contains("expedition_selection")){
        const auto& selection=s.at("expedition_selection");
        selection_cards(pages,selection,tasks,false);
        if(selection.contains("earlier"))selection_cards(pages,selection,tasks,true);
    }
    Rows rooms;
    for(const auto& room:s.at("rooms")){
        const auto& rules=room.at("native_birth_rules");
        const auto exempt=rules.value("remove_kitten_limit",Json(nullptr));
        const string mode=rules.at("breed_suppression")==true||rules.at("prevent_kittens")==true?"禁育":
            exempt==true?"豁免":exempt==false?"限额":"未知";
        rooms.emplace_back(room_name(room.at("id").get<string>())+"  "+room.at("resident_count").dump()+" 只",
            "刺激 "+decimal(room.at("base_attributes").at("Stimulation"))+"    舒适 ×"+decimal(rules.at("comfort_multiplier_for_population"))+"    "+mode);
    }
    add(pages,"房间与家具","舒适倍率已计入当前人口影响，限额取自原生观察",rooms);
    const auto& enh=s.at("birth_enhancements");
    add(pages,"管理与增强","当前配置 · 此面板只读，不接收鼠标操作",{
        {"每日清理",enabled(v.cleanup)},{"每日规划",enabled(v.planning)},{"自动移房",enabled(v.moving)},
        {"活猫处置",enabled(v.disposal)},{"野猫接收",enabled(v.adoption)},
        {"优先高属性",enabled(enh.value("prefer_higher_stats",false))},
        {"优先目标技能",enabled(enh.value("prefer_target_skills",false))},
        {"保护亲本变异",enabled(enh.value("protect_parental_target_mutations",false))}
    });
    if(bound(v.plan)&&v.plan->at("state_version")==v.version){
        Rows moves;
        for(const auto& action:v.plan->at("moves"))
            moves.emplace_back(action.at("subject_id").get<string>(),room_name(action.at("source_room"))+" → "+room_name(action.at("target_room")));
        if(moves.empty())moves.emplace_back("移动建议","无可展示的移动");
        add(pages,"当日分房","当前快照的计划 · 实际执行请核对回执",moves);
    }
    if(ready&&tracking.contains("frontiers")){
        Rows routes;
        for(const auto& task:tracking.at("frontiers")){
            const auto label=task.at("profile_id").get<string>();
            for(const auto& entry:task.value("unavailable",Json::array())){
                const auto& why=entry.at("reason");
                const string text=why=="identity_mismatch"?"身份不符":why=="boxed"?"已入箱":
                    why=="pending_delivery"?"待送达":why=="breeding_unknown"?"繁殖资格未知":
                    why=="breeding_ineligible"?"暂不可繁殖":
                    why=="outside"?"不在房间":why=="not_observed"?"未观察到":"状态未知";
                routes.emplace_back(label,entry.at("id").get<string>()+"  "+text+" · 保留保护");
            }
            for(const auto& pair:task.at("pairs"))routes.emplace_back(label,"候选   "+pair.at("a").get<string>()+" × "+pair.at("b").get<string>());
            for(const auto& gap:task.at("donor_gaps"))routes.emplace_back(label,"缺少   "+gap.at("missing").at(0).get<string>());
            if(task.at("pairs").empty()&&task.at("donor_gaps").empty())
                routes.emplace_back(label,task.at("status")=="expanding"?"等待扩繁":
                    task.at("status")=="waiting_for_pedigree"?"等待族谱确认":
                    task.at("status")=="identity_mismatch"?"身份不符，暂停路线":
                    task.at("status")=="route_exhausted"?"路线已用尽，请重新规划":"等待亲本或后代可用");
        }
        add(pages,"跨日任务","候选配对还需房间与相容性复核",routes);
    }
    add(pages,"保护名单","仅列手动锁和任务，其他资产仍由规划器独立检查",protected_rows);
    return pages;
}
}
namespace autohouse::panel {
namespace {
bool down(int key){return (GetAsyncKeyState(key)&0x8000)!=0;}
std::wstring wide(const std::string& s){
    if(s.empty())return {};
    const auto n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.c_str(),-1,nullptr,0);
    if(!n)return L"?";
    std::wstring out(n,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.c_str(),-1,out.data(),n);
    out.pop_back();
    for(auto& ch:out)if(ch<32)ch=L' ';
    return out;
}
struct Surface {
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP bitmap=nullptr;
    HGDIOBJ old=nullptr;
    explicit Surface(int rows=height){
        BITMAPINFO info{};
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-rows;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
        void* pixels=nullptr;
        if(dc)bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
        if(bitmap)old=SelectObject(dc,bitmap);
    }
    ~Surface(){
        if(old)SelectObject(dc,old);
        if(bitmap)DeleteObject(bitmap);
        if(dc)DeleteDC(dc);
    }
};
constexpr auto ink=RGB(33,29,28),wood=RGB(67,59,55),paper=RGB(231,227,216);
constexpr auto muted=RGB(86,74,65),gold=RGB(250,208,113);
void paint(HDC dc,int x,int y,int w,int h,COLORREF color){
    RECT rect{x,y,x+w,y+h};
    SetDCBrushColor(dc,color);
    FillRect(dc,&rect,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void board(HDC dc,int rows){
    paint(dc,0,0,width,rows,ink);
    paint(dc,3,3,width-6,rows-6,wood);
    for(int y:{6,39,79,399,430}){
        if(y+4>=rows-3)break;
        for(int x=6;x<width-60;x+=73)
            paint(dc,x,y+(x%3),34+x%24,2,RGB(93,81,73));
    }
    for(int x:{18,26,34,42})paint(dc,x,x==18||x==42?20:14,6,7,gold);
    paint(dc,25,28,16,8,gold);paint(dc,29,25,8,5,gold);
}
}
void draw_banner(HDC dc,const std::wstring& message){
    const auto saved=SaveDC(dc);
    board(dc,banner_height);
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,paper);
    auto font=CreateFontW(-16,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
    auto old=font?SelectObject(dc,font):nullptr;
    RECT rect{60,4,width-10,banner_height-4};
    DrawTextW(dc,message.c_str(),-1,&rect,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
    if(font){SelectObject(dc,old);DeleteObject(font);}
    if(saved)RestoreDC(dc,saved);
}
bool show_banner(HWND window,POINT anchor,const std::wstring& message,bool compact){
    Surface surface(banner_height);
    if(!surface.old)return false;
    draw_banner(surface.dc,message);
    SIZE size{compact?144:width,compact?32:banner_height};
    POINT source{compact?51:0,compact?6:0};
    BLENDFUNCTION blend{AC_SRC_OVER,0,247,0};
    return UpdateLayeredWindow(window,nullptr,&anchor,&size,surface.dc,&source,0,&blend,ULW_ALPHA)
        &&SetWindowPos(window,HWND_TOP,anchor.x,anchor.y,size.cx,size.cy,SWP_NOACTIVATE|SWP_SHOWWINDOW);
}
void draw(HDC dc,const Card& card,size_t current,size_t total){
    const auto text=[&](const std::string& s,int x,int y,int right,int size,COLORREF color,int weight=FW_NORMAL){
        const auto value=wide(s);
        auto font=CreateFontW(-size,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        if(!font)return;
        auto old=SelectObject(dc,font);
        RECT rect{x,y,right,y+32};
        SetTextColor(dc,color);
        // Use the full row for longer names and protection reasons.
        SIZE extent{};
        HFONT compact=nullptr;
        if(size==16&&y<395&&GetTextExtentPoint32W(dc,value.c_str(),static_cast<int>(value.size()),&extent)
            &&extent.cx>right-x){
            compact=CreateFontW(16,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        }
        if(compact){
            SelectObject(dc,compact);
            rect.bottom=y+34;
            DrawTextW(dc,value.c_str(),-1,&rect,DT_LEFT|DT_WORDBREAK|DT_END_ELLIPSIS|DT_NOPREFIX);
            SelectObject(dc,font);DeleteObject(compact);
        }else{
            DrawTextW(dc,value.c_str(),-1,&rect,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
        }
        SelectObject(dc,old);DeleteObject(font);
    };
    const auto saved=SaveDC(dc);
    SetBkMode(dc,TRANSPARENT);
    const bool death=card.title=="收藏猫已死亡";
    board(dc,height);
    for(int x=7;x<width-7;++x){
        const int top=84+(x*17%7)/3+(x%83<6?4:0);
        paint(dc,x,top,1,394-top-(x*13%5)/2,paper);
    }
    text(card.title,60,9,363,22,death?RGB(255,163,139):paper,FW_BOLD);
    text(std::to_string(current+1)+" / "+std::to_string(total),368,9,451,15,gold,FW_BOLD);
    text(card.subtitle,18,44,444,15,paper);
    for(int i=0;i<8&&i<static_cast<int>(card.rows.size());++i){
        const int y=89+i*38;
        if(i%2)paint(dc,9,y-1,width-18,36,RGB(217,211,198));
        const auto& [key,value]=card.rows[i];
        text(key,18,y,155,16,muted,FW_BOLD);
        text(value,162,y,445,16,death?RGB(137,45,34):ink,FW_MEDIUM);
    }
    text(death?"提示稍后消失    Ctrl + F5    打开面板":"Ctrl + PgUp / PgDn    翻页       Ctrl + F5    关闭",18,400,447,16,gold);
    if(saved)RestoreDC(dc,saved);
}
void HousePanel::hide() noexcept {
    if(window&&IsWindow(window))DestroyWindow(window);
    window=nullptr;rendered={};last_count=0;refresh=0;
}
void HousePanel::tick(const View& view,bool ready) noexcept try {
    const auto owner=GetForegroundWindow();
    DWORD pid=0;
    if(owner)GetWindowThreadProcessId(owner,&pid);
    const bool ctrl=down(VK_CONTROL)&&!down(VK_MENU)&&!down(VK_SHIFT);
    const bool toggle=ctrl&&down(VK_F5),prev=ctrl&&down(VK_PRIOR),next=ctrl&&down(VK_NEXT);
    present(pid==GetCurrentProcessId()?owner:nullptr,view,ready,toggle,prev,next);
} catch(...) {
    visible=false;hide();
}
void HousePanel::present(HWND owner,const View& view,bool ready,bool toggle,bool prev,bool next) {
    const bool hot=int(toggle)+prev+next==1;
    const bool edge=hot&&!pressed;pressed=hot;
    if(!ready||!view.snapshot.is_object()||!view.snapshot.value("complete",false)){
        visible=false;notice_until=0;hide();return;
    }
    if(!owner||GetWindow(owner,GW_OWNER)||IsIconic(owner)||!IsWindowVisible(owner)){
        hide();return;
    }
    const auto now=GetTickCount64();
    if(edge&&toggle){visible=!visible;page=0;save.clear();notice_until=0;}
    if(!visible && view.snapshot.contains("collection") && view.snapshot.at("source").at("session_id").get_ref<const string&>()==view.session){
        const auto& ledger=view.snapshot.at("collection");
        if(ledger.value("ready",false) && ledger.value("unread_count",0)>0 && now>=notice_until){
            Rows deaths;
            for(const auto& [id,m]:ledger.at("members").items()){
                if(m.at("unread")!=true || m.value("notification_session","")!=view.session)continue;
                const auto key=view.snapshot.at("save_id").get<string>()+":"+id+":"+m.at("native_id64").get<string>()+":"+m.at("death_day").dump();
                if(!shown_deaths.insert(key).second)continue;
                deaths.emplace_back("★ "+id+"  "+m.at("name").get<string>(),"已死亡 · 仍保留收藏，禁止自动清理");
                if(deaths.size()==8)break;
            }
            if(!deaths.empty()){
                notice={"收藏猫已死亡","首次确认 · 可在收藏窗口补看并标为已读",std::move(deaths)};
                notice_until=now+6500;
                refresh=0;
            }
        }
    }
    if(!visible && now>=notice_until){if(window)hide();return;}
    if(!save.empty()&&view.snapshot.at("save_id")!=save){visible=false;notice_until=0;save.clear();hide();return;}
    if(!edge&&now<refresh)return;
    refresh=now+300;
    RECT r{};POINT dest{16,56};
    if(!GetClientRect(owner,&r)||r.right<width+32||r.bottom<height+64||!ClientToScreen(owner,&dest)){
        hide();return;
    }
    save=view.snapshot.at("save_id").get<std::string>();
    const auto pages=visible?cards(view):std::vector<Card>{notice};
    if(pages.empty()){visible=false;hide();return;}
    page=std::min(page,pages.size()-1);
    if(edge&&next)page=(page+1)%pages.size();
    if(edge&&prev)page=(page+pages.size()-1)%pages.size();
    if(window&&(!IsWindow(window)||GetWindow(window,GW_OWNER)!=owner))hide();
    if(!window)window=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_LAYERED|WS_EX_TRANSPARENT,
        L"STATIC",L"AutoHouse · House panel",WS_POPUP,dest.x,dest.y,width,height,owner,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!window)return;
    if(last_page!=page||last_count!=pages.size()||rendered!=pages[page]){
        Surface surface;
        if(!surface.old){hide();return;}
        draw(surface.dc,pages[page],page,pages.size());
        SIZE size{width,height};POINT source{};
        BLENDFUNCTION blend{AC_SRC_OVER,0,247,0};
        if(!UpdateLayeredWindow(window,nullptr,&dest,&size,surface.dc,&source,0,&blend,ULW_ALPHA)){hide();return;}
        last_page=page;last_count=pages.size();rendered=pages[page];
    }
    SetWindowPos(window,HWND_TOP,dest.x,dest.y,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
}
}
