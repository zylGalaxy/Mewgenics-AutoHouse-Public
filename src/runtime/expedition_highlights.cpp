#include "house_panel.h"
#include <cmath>
#include <map>
#include <array>

namespace autohouse::panel {
namespace {
constexpr COLORREF clear=RGB(0,0,0);
constexpr int w=1280,h=720;
bool active(const View& v){
    const auto& s=v.snapshot;
    if(!v.pool||!v.pool->is_object()||!s.is_object()||!s.value("complete",false)||
        !s.value("house_scene_ready",false)||s.at("house_type")!="House3"||
        s.at("snapshot_kind")!="live_house"||s.at("save_id")!="steamcampaign03.sav"||
        s.at("source").at("session_id").get<std::string>()!=v.session)return false;
    const auto& p=*v.pool;
    const auto phase=p.value("phase","");
    return (phase=="choosing"||(phase=="preview"&&p.at("state_version")==v.version))&&
        p.at("session_id")==s.at("source").at("session_id")&&p.at("day")==s.at("day")&&
        p.at("save_id")==s.at("save_id")&&!p.at("preview").at("pool").empty();
}
struct Canvas {
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP bmp=nullptr;
    HGDIOBJ old=nullptr;
    Canvas(){
        BITMAPINFO info{};
        auto& header=info.bmiHeader;
        header.biSize=sizeof(header);header.biWidth=w;header.biHeight=-h;
        header.biPlanes=1;header.biBitCount=32;
        void* bytes=nullptr;
        if(dc)bmp=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bytes,nullptr,0);
        if(bmp)old=SelectObject(dc,bmp);
    }
    ~Canvas(){if(old)SelectObject(dc,old);if(bmp)DeleteObject(bmp);if(dc)DeleteDC(dc);}
};
}
// The two edges of the right wall and both edges of the floor beam are
// independent anchors. Only inspect a small client patch; never store pixels.
bool full_house(HDC dc) {
    const auto red=[&](int x,int y){return int(GetRValue(GetPixel(dc,x,y)));};
    int wall=0,floor=0;
    for(int y=317;y<=457;y+=10){
        const int mid=red(995,y);
        wall+=mid>72&&mid<170&&mid-red(981,y)>23&&mid-red(1008,y)>23;
    }
    for(int x=850;x<=970;x+=8){
        const int mid=red(x,485);
        floor+=mid>69&&mid<150&&mid-red(x,471)>20&&mid-red(x,496)>20;
    }
    return wall>=10&&floor>=11;
}
std::vector<Marker> markers(const View& v,const Json& geometry) {
    if(!active(v))return {};
    const auto& rooms=geometry.at("rooms");
    if(rooms.at("Floor1_Large")!=Json::array({0,18,0,9})||
       rooms.at("Floor2_Large")!=Json::array({17,35,8,17})||
       rooms.at("Attic")!=Json::array({-1,36,16,27}))return {};
    std::map<std::string,const Json*> cats;
    for(const auto& c:v.snapshot.at("cats"))if(!cats.emplace(c.at("id").get<std::string>(),&c).second)return {};
    std::vector<Marker> result;
    for(const auto& entry:v.pool->at("preview").at("pool")){
        const auto id=entry.at("id").get<std::string>();
        const auto& c=*cats.at(id);
        if(c.at("alive")!=true||c.at("stray")!=false||c.at("user_protected")!=false||
            c.at("native_id64")!=entry.at("native_id64")||entry.at("native_id64").get<std::string>().empty())continue;
        const auto pos=geometry.at("centers").at(id).get<std::array<double,2>>();
        if(!std::isfinite(pos[0])||!std::isfinite(pos[1]))continue;
        // At full view the inner wall faces at world 1 and 34 are x=174,982.
        // Floor surfaces at y=1,9,17 correspond to client y=670,472,274.
        const auto x=174.+(pos[0]-1.)*808./33.,y=670.-(pos[1]-1.)*24.75;
        if(x<14||y<14||x>=w-14||y>=h-14)continue;
        const bool boxed=geometry.at("boxed").at(id).get<bool>();
        if(v.pool->at("phase")=="preview"&&boxed)continue;
        result.push_back({int(std::lround(x)),int(std::lround(y)),boxed});
    }
    return result;
}
void draw_markers(HDC dc,const std::vector<Marker>& points){
    PatBlt(dc,0,0,w,h,BLACKNESS);
    auto oldBrush=SelectObject(dc,GetStockObject(NULL_BRUSH));
    for(const auto& m:points){
        const auto x=m.x,y=m.y;
        for(const auto size:{4,2}){
            auto pen=CreatePen(PS_SOLID,size,size==4?RGB(29,25,30):m.boxed?RGB(75,239,255):RGB(255,212,35));
            if(!pen)continue;
            auto old=SelectObject(dc,pen);
            Ellipse(dc,x-17,y-17,x+18,y+18);
            if(m.boxed){
                MoveToEx(dc,x-6,y-24,nullptr);LineTo(dc,x-2,y-20);LineTo(dc,x+6,y-29);
            }else{
                MoveToEx(dc,x-6,y-27,nullptr);LineTo(dc,x,y-21);LineTo(dc,x+6,y-27);
            }
            SelectObject(dc,old);DeleteObject(pen);
        }
    }
    SelectObject(dc,oldBrush);
}
void Highlights::hide() noexcept {
    if(layer&&IsWindow(layer))DestroyWindow(layer);
    layer=nullptr;
}
void Highlights::tick(const View& v,bool ready,const std::function<Json()>& geometry) noexcept try {
    const auto owner=GetForegroundWindow();
    DWORD pid=0;RECT client{};POINT origin{};
    if(owner)GetWindowThreadProcessId(owner,&pid);
    const bool hot=(GetAsyncKeyState(VK_CONTROL)&GetAsyncKeyState('H')&0x8000)!=0;
    const bool toggle=hot&&!pressed;pressed=hot;
    if(!ready||pid!=GetCurrentProcessId()||IsIconic(owner)||!IsWindowVisible(owner)||GetWindow(owner,GW_OWNER)||
        !GetClientRect(owner,&client)||client.right!=w||client.bottom!=h||!ClientToScreen(owner,&origin)||
        !active(v)){hide();return;}
    if(toggle)enabled=!enabled;
    if(!enabled){hide();return;}
    const auto now=GetTickCount64();
    if(now<next)return;
    next=now+100;
    Canvas canvas;
    if(!canvas.old){hide();return;}
    const auto screen=GetDC(nullptr);
    if(!screen){hide();return;}
    const bool copied=BitBlt(canvas.dc,845,310,175,195,screen,origin.x+845,origin.y+310,SRCCOPY)!=0;
    ReleaseDC(nullptr,screen);
    if(!copied||!full_house(canvas.dc)){hide();return;}
    const auto points=markers(v,geometry());
    if(points.empty()||owner!=GetForegroundWindow()){hide();return;}
    draw_markers(canvas.dc,points);
    if(layer&&(!IsWindow(layer)||GetWindow(layer,GW_OWNER)!=owner))hide();
    if(!layer)layer=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
        L"STATIC",L"AutoHouse · Expedition highlights",WS_POPUP,origin.x,origin.y,w,h,owner,nullptr,GetModuleHandleW(nullptr),nullptr);
    SIZE size{w,h};POINT src{};
    if(!layer||!UpdateLayeredWindow(layer,nullptr,&origin,&size,canvas.dc,&src,clear,nullptr,ULW_COLORKEY)){hide();return;}
    if(!IsWindowVisible(layer))ShowWindow(layer,SW_SHOWNOACTIVATE);
} catch(...) {hide();}
}
