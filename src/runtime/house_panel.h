#pragma once
#include "autohouse/catalog.h"
#include <windows.h>
#include <vector>
#include <set>
#include <functional>
#include <string>

namespace autohouse::panel {
using Json=nlohmann::json;
struct Card {
    std::string title,subtitle;
    std::vector<std::pair<std::string,std::string>> rows;
    bool operator==(const Card&) const = default;
};
struct View {
    const Json& snapshot;
    std::string_view session;
    std::uint64_t version;
    const Catalog* catalog=nullptr;
    const Json* pool=nullptr;
    const Json* plan=nullptr;
    bool cleanup=false,planning=false,moving=false,disposal=false,adoption=false;
};
std::vector<Card> cards(const View& view);
Json reconcile_interruption(const Json& house,const Json& receipt,const Json& previous);
Json selected_members(const Json& receipt);
Json merge_selection(const Json& previous,Json chosen,bool recovering=false);
Json follow_selection(const Json& house,const Json& selection);
struct Marker {int x,y;bool boxed;};
std::vector<Marker> markers(const View& view,const Json& geometry);
bool full_house(HDC dc);
void draw_markers(HDC dc,const std::vector<Marker>& points);
class Highlights {
    HWND layer=nullptr;
    bool enabled=true,pressed=false;
    ULONGLONG next=0;
    void hide() noexcept;
public:
    void tick(const View& view,bool ready,const std::function<Json()>& geometry) noexcept;
};
constexpr int width=460,height=438;
constexpr int banner_height=44;
void draw_banner(HDC dc,const std::wstring& message);
bool show_banner(HWND window,POINT anchor,const std::wstring& message,bool compact=false);
void draw(HDC dc,const Card& card,size_t current,size_t total);
class HousePanel {
    friend struct PanelWindowTest;
    HWND window=nullptr;
    bool visible=false,pressed=false;
    size_t page=0,last_count=0,last_page=0;
    Card rendered;
    std::string save;
    ULONGLONG refresh=0,notice_until=0;
    std::set<std::string> shown_deaths;
    Card notice;
    void hide() noexcept;
    void present(HWND owner,const View& view,bool ready,bool toggle,bool prev,bool next);
public:
    void tick(const View& view,bool ready) noexcept;
};
}
