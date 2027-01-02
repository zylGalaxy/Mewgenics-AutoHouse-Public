#include "autohouse/reviewed_furniture.h"
#include "packing.h"
#include <algorithm>
#include <cmath>

namespace autohouse {
namespace {
using nlohmann::json;
using std::string;
void require(bool valid,const char* reason) {
    if(!valid)throw std::runtime_error(reason);
}
const json& find(const json& rows,const char* field,const json& id) {
    auto it=std::find_if(rows.begin(),rows.end(),[&](const auto& r){return r.at(field)==id;});
    if(it==rows.end())throw std::runtime_error("Missing furniture or room");
    return *it;
}
json locations(const json& s) {
    json result=json::object();
    for(const auto& a:s.at("furniture")) {
        const auto id=a.at("instance_id").get<string>();
        require(!result.contains(id),"Duplicate furniture identity");
        result[id]={a.at("type_id"),a.at("room_id"),a.at("room_id")==""?json(nullptr):a.at("live_position_xy")};
    }
    return result;
}
std::vector<packing::Cell> cells(const json& a) {
    const auto& g=a.at("placement_rules");
    const auto& raw=g.at("collision_cells_raw");
    require(g.at("anchor")==json::array({12,12})&&g.at("grid_width")==24&&g.at("grid_height")==24
        &&raw.size()==576,"Invalid grid");
    std::vector<packing::Cell> shape;
    for(int i=0;i<576;++i)if(raw[i]!=0)shape.push_back({i%24,i/24,raw[i].get<int>()});
    return shape;
}
}
json review_furniture_step(const json& s,const json& action,const std::set<string>& allowed) {
    const bool store=action.at("kind")=="StoreFurniture";
    require(store||action.at("kind")=="PlaceFurniture","Unsupported furniture operation");
    const auto id=action.at("subject_id").get<string>(),rid=action.at("room_id").get<string>();
    require(allowed.contains(rid)&&!rid.empty(),"Room outside approved scope");
    require(rid!="Floor1_Small"||s.at("save_id")!="steamcampaign03.sav","Third-slot small room must remain manual");
    const auto& a=find(s.at("furniture"),"instance_id",id);
    const auto& room=find(s.at("rooms"),"id",rid);
    const auto& shape=a.at("catalog").at("geometry");
    require(a.at("room_id")== (store?rid:"")&&a.at("locked")==false&&a.at("type_id")!="poop"&&
        a.at("catalog").at("status")=="resolved"&&a.at("catalog").at("id")==a.at("type_id")&&
        shape.at("code_raw")==0&&shape.at("collision_cells_raw")==a.at("placement_rules").at("collision_cells_raw"),
        "Locked, stale or unidentified furniture");
    const auto& xy=action.at("xy");
    require(xy.is_array()&&xy.size()==2&&(!store||a.at("live_position_xy")==xy),"Stale furniture coordinates");
    for(const auto& n:xy)require(n.is_number_integer()&&n>=-24&&n<=4096,"Invalid coordinate");
    const int x=xy[0],y=xy[1];
    const auto& geo=room.at("geometry");
    packing::Grid grid(geo.at("grid_width"),geo.at("grid_height"),geo.at("collision_cells_raw").get<std::vector<int>>());
    const auto mask=cells(a);
    require(std::any_of(mask.begin(),mask.end(),[](auto v){return v[2]==1||v[2]==2;})&&
        std::all_of(mask.begin(),mask.end(),[](auto v){return v[2]>0&&v[2]<=4;}),"Unsupported shape");
    if(store) {
        require(a.at("transform").at("rotation_raw")==0&&a.at("transform").at("scale")==json::array({1,1}),"Unsupported transform");
        for(auto [dx,dy,z]:mask)if(z<=2) {
            const int u=x+dx,v=y+dy;
            require(u>=0&&v>=0&&u<grid.width&&v<grid.height&&grid.terrain[v*grid.width+u]==z,"Obstructed source");
            grid.terrain[v*grid.width+u]=0;
        }
        for(const auto& other:s.at("furniture"))if(other.at("room_id")==rid&&other.at("instance_id")!=id) {
            const auto pos=other.at("live_position_xy").get<std::array<int,2>>();
            for(auto [dx,dy,z]:cells(other))if(z==3) {
                const int u=pos[0]+dx,v=pos[1]+dy;
                require(u>=0&&v>=0&&u<grid.width&&v<grid.height&&grid.terrain[v*grid.width+u]==2,"Dependent furniture remains");
            }
        }
    } else grid.place(mask,x,y,0);
    const auto& special=a.at("special_effects");
    const bool cap=special==json::array({{{"id","RemoveKittenLimit"},{"value",1}}});
    // Only effects independently observable in the room snapshot may be changed.
    // The effect list alone cannot authorize an unknown or multi-effect piece.
    string field;
    if(!special.empty()&&!cap){
        require(special.is_array()&&special.size()==1&&special[0].at("value")==1&&
                a.at("native_effect_multiplier")==1,"Unsupported special effect");
        const auto type=a.at("type_id").get<string>(),effect=special[0].at("id").get<string>();
        if(type=="special_sexed"&&effect=="PreventIncest")field="kinship_aversion";
        if(type=="special_seahorse"&&effect=="AllowGayKittens")field="allow_gay_kittens";
        if(type=="special_birthcontrol"&&effect=="PreventKittens")field="prevent_kittens";
        if(type=="special_suppressoridol"&&effect=="BreedSuppression")field="breed_suppression";
        require(!field.empty(),"Unsupported special effect");
        const auto& birth=room.at("native_birth_rules");
        if(field=="kinship_aversion")
            require(birth.at("kinship_aversion_effect_enum")==39&&birth.at(field)==int(store),"Ambiguous aversion source");
        else require(birth.at(field)==store,"Ambiguous room effect");
        if(!store){
            const bool suppress=field=="breed_suppression"||field=="prevent_kittens";
            require(birth.at("prevent_kittens")==false&&birth.at("breed_suppression")==false&&
                    (!suppress||(!birth.at("remove_kitten_limit").get<bool>()&&!birth.at("allow_gay_kittens").get<bool>()&&
                                 birth.at("kinship_aversion")==0)),"Conflict with existing breeding furniture");
        }
    }
    require(special.is_array(),"Missing effect list");
    const auto caps_in_room=std::count_if(s.at("furniture").begin(),s.at("furniture").end(),[&](const json& other) {
        return other.at("room_id")==rid&&other.at("special_effects")==special;
    });
    const bool exempt=room.at("native_birth_rules").at("remove_kitten_limit");
    require((!cap&&field.empty())||caps_in_room==int(store),"Multiple exemption sources");
    require(!cap||exempt==store,"Ambiguous exemption change");
    auto stats=room.at("base_attributes");
    const int sign=store?-1:1;
    const auto delta=[&](const char* key){return sign*a.at("attributes").at(key).get<double>();};
    for(auto key:{"Comfort","Stimulation","Health","Mutation","Evolution","Appeal","FoodStorage"})
        stats[key]=stats.at(key).get<double>()+delta(key);
    const auto capacity=s.at("food_capacity").get<double>()+delta("FoodStorage");
    require(capacity>=s.at("food").get<double>(),"Intermediate food capacity too small");
    auto expected=locations(s);
    expected[id]={a.at("type_id"),store?"":rid,store?json(nullptr):xy};
    return {{"observed_effect",field},{"action",action},{"locations",expected},{"room_stats",stats},{"grid",grid.terrain},
        {"exempt",cap?!store:exempt},{"food_capacity",capacity},{"food",s.at("food")},
        {"appeal",s.at("global_appeal").get<double>()+delta("Appeal")},{"save_id",s.at("save_id")},
        {"day",s.at("day")},{"session_id",s.at("source").at("session_id")}};
}
void verify_furniture_step(const json& expected,const json& after) {
    require(after.at("complete")==true&&after.at("source").at("session_id")==expected.at("session_id")&&
        after.at("save_id")==expected.at("save_id")&&after.at("day")==expected.at("day"),"Changed scene");
    require(locations(after)==expected.at("locations"),"Furniture locations differ");
    const auto& room=find(after.at("rooms"),"id",expected.at("action").at("room_id"));
    const auto field=expected.value("observed_effect","");
    if(!field.empty()){
        const auto& value=room.at("native_birth_rules").at(field);
        const bool placed=expected.at("action").at("kind")=="PlaceFurniture";
        require(field=="kinship_aversion"?value==int(placed):value==placed,"Special effect not confirmed");
    }
    require(room.at("geometry").at("collision_cells_raw")==expected.at("grid")&&
        room.at("native_birth_rules").at("remove_kitten_limit")==expected.at("exempt"),"Grid or exemption mismatch");
    for(const auto& [key,value]:expected.at("room_stats").items())
        require(std::abs(room.at("base_attributes").at(key).get<double>()-value.get<double>())<1e-6,"Room totals mismatch");
    require(after.at("food")==expected.at("food")&&after.at("food_capacity")==expected.at("food_capacity")&&
        std::abs(after.at("global_appeal").get<double>()-expected.at("appeal").get<double>())<1e-6,"Global totals mismatch");
}
}
