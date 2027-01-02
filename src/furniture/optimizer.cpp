#include "autohouse/furniture.h"
#include "autohouse/evolution.h"
#include "autohouse/reviewed_furniture.h"
#include "packing.h"
#include "autohouse/population.h"
#include "autohouse/monte_carlo.h"
#include "autohouse/beta_target.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <random>
#include <stdexcept>

namespace autohouse {
namespace {
using nlohmann::json;
using std::string;
using Layout=std::vector<int>;
struct Occupancy {
    Layout residents,eligible;
    int operator[](size_t i)const{return residents.at(i);}
};
using Cell=std::array<int,3>;
using XY=std::array<int,2>;
using Stats=std::array<double,7>;
constexpr std::array keys{"Comfort","Stimulation","Health","Mutation","Evolution","Appeal","FoodStorage"};
void require(bool ok,const string& msg) {if(!ok)throw std::runtime_error(msg);}
int integer(const json& n,int lo,int hi) {
    require(n.is_number_integer()&&n>=lo&&n<=hi,"Expected bounded integer");
    return n.get<int>();
}
double number(const json& n) {
    require(n.is_number()&&std::abs(n.get<double>())<=1e7,"Invalid numeric attribute");
    return n.get<double>();
}
Stats attributes(const json& o) {
    Stats a{};
    for(size_t k=0;k<a.size();++k)a[k]=number(o.at(keys[k]));
    return a;
}
struct Position {
    int room=-1;
    XY xy{};
    bool operator==(const Position&) const=default;
};
using Positions=std::vector<Position>;
struct SetGoal {string name;int threshold;double reward;};
struct Item {
    string id,type,collection;
    bool packable=false;
    int room=-1;
    XY pos{},offset{};
    Stats stats{};
    bool movable=false,cap=false;
    std::vector<Cell> cells;
};
struct Room {
    string id,role;
    int width,height,count,capacity,dead=0;
    bool manual,breeds,exempt;
    Stats base,weights;
    bool explores() const {return role=="mutation"||role=="mutation_fight";}
    std::vector<int> grid,owner;
    std::set<int> blocked;
};
// One night's opportunities for the projected living occupants. The second
// draw is conditional. A full-pool attempt can still yield a common part.
struct Evolution {
    double attempt,full_pool,attempts,full_attempts,score;
    int living;
};
struct EvolutionPolicy {
    double attempt_value,full_pool_bonus;
    bool eligible_only;
    explicit EvolutionPolicy(const json& cfg) {
        const auto options=cfg.value("evolution",json::object());
        require(options.is_object(),"Invalid evolution policy");
        eligible_only=options.value("eligible_only",false);
        attempt_value=number(options.value("attempt_value",json(1.)));
        full_pool_bonus=number(options.value("full_pool_bonus",json(2.)));
        require(attempt_value>=0&&full_pool_bonus>=0,"Negative evolution preference");
    }
    Evolution estimate(const Room& room,const Stats& stats,int occupants,int eligible) const {
        // Preserve both raw slots for readback. Only Evolution feeds 0x23/0x24.
        constexpr size_t evolution_index=4;
        static_assert(std::string_view(keys[evolution_index])=="Evolution");
        const double e=stats[evolution_index];
        const auto [p,q]=evolution_chance(e);
        const int living=occupants-room.dead;
        require(living>=0,"Projected population omits fixed dead residents");
        require(!eligible_only||(eligible>=0&&eligible<=living),"Inconsistent eligible occupants");
        const double attempts=(eligible_only?eligible:living)*p,full=attempts*q;
        return {p,q,attempts,full,room.explores()?attempts*attempt_value+full*full_pool_bonus:0.,living};
    }
};
struct Result {
    double score=0,appeal=0,food=100,set_score=0;
    double attributes=0,exemption_score=0,stored_capacity=0,evolution_score=0;
    int changes=0;
    bool valid=true;
    std::vector<Stats> stats;
    std::vector<int> caps;
};
struct Search {
    std::vector<Item> items;
    std::vector<Room> rooms;
    std::map<string,int> by_id;
    Layout original;
    Occupancy population;
    std::set<string> eligible;
    Positions initial;
    std::vector<SetGoal> goals;
    std::vector<std::pair<int,int>> pairs;
    int budget,iterations,max_new_exemptions,headroom=0;
    double cap_value,move_cost,appeal_weight,appeal_goal,food_weight,food_goal,food_min,appeal_min;
    EvolutionPolicy evolution;
    bool legacy_weights=false;
    double stock,capacity;
    std::mt19937 rng;
    Search(const json& s,const PlannerSettings& settings,const json& cfg):evolution(cfg) {
        if(cfg.contains("exemption_headroom"))headroom=integer(cfg.at("exemption_headroom"),0,512);
        max_new_exemptions=integer(cfg.value("max_new_exemptions",json(64)),0,64);
        const auto collections=cfg.value("set_goals",json::object());
        require(collections.is_object(),"Invalid collection goals");
        for(const auto& [name,goal]:collections.items()) {
            const double reward=number(goal.at("reward"));
            require(reward>=0&&!name.empty(),"Invalid set preference");
            goals.push_back({name,integer(goal.at("distinct_types"),2,256),reward});
        }
        const auto scope=cfg.value("scope","full");
        require(scope=="full"||scope=="small"||scope=="caps"||scope=="single","Unknown furniture scope");
        const auto requested=cfg.value("instance_id","");
        budget=integer(cfg.at("max_changes"),0,1024);
        if(scope=="single")budget=1;
        if(scope=="small")budget=std::min(budget,4);
        iterations=integer(cfg.at("iterations"),0,1000000);
        rng.seed(integer(cfg.at("seed"),0,2147483647));
        cap_value=number(cfg.at("exemption_value"));
        move_cost=number(cfg.at("change_cost"));
        appeal_weight=number(cfg.at("appeal_weight"));appeal_goal=number(cfg.at("appeal_target"));
        food_weight=number(cfg.at("food_weight"));food_goal=number(cfg.at("food_target"));
        stock=number(s.at("food"));capacity=number(s.at("food_capacity"));
        food_min=std::max(stock,number(cfg.at("food_min")));
        appeal_min=number(cfg.at("appeal_min"));
        if(cfg.value("start_from_current",false)){
            food_min=std::max(stock,std::min(food_min,capacity));
            appeal_min=std::min(appeal_min,number(s.at("global_appeal")));
        }
        require(move_cost>=0&&food_min>=0&&appeal_weight>=0&&food_weight>=0,"Invalid global weights or costs");
        const auto& weights=cfg.at("weights");
        const auto roles=cfg.value("role_weights",json::object());
        require(roles.is_object(),"Invalid role weights");
        // M5/M6 originally used the attic's ID as the exploration switch.
        // Retire the exact shipped preset, retaining custom non-mutation weights.
        const json old_attic={{"Comfort",0},{"Stimulation",0},{"Health",.1},{"Mutation",0},{"Evolution",.2}};
        legacy_weights=cfg.contains("mutation_10")||cfg.contains("mutation_50");
        for(const auto& row:weights)
            legacy_weights|=row.contains("Mutation")||row.contains("Evolution");
        std::map<string,int> dead;
        for(const auto& cat:s.at("cats"))
            if(!cat.at("stray").get<bool>()&&!cat.at("alive").get<bool>())++dead[cat.at("room_id").get<string>()];
        require(s.at("furniture").is_array()&&s.at("rooms").is_array()&&weights.is_object(),"Invalid house or weights");
        for(const auto& row:s.at("rooms")) {
            Room r{};
            r.id=row.at("id");
            require(by_id.emplace(r.id,int(rooms.size())).second&&!r.id.empty(),"Duplicate room");
            const auto it=std::find_if(settings.rooms.begin(),settings.rooms.end(),[&](const auto& v){return v.id==r.id;});
            require(it!=settings.rooms.end(),"No room policy");
            r.capacity=int(it->capacity);
            r.role=it->role;r.manual=r.role=="manual";
            // Restrict furniture geometry without changing cat care or protection rules.
            if(cfg.contains("furniture_rooms")){
                const auto allowed=cfg.at("furniture_rooms").get<std::set<string>>();
                r.manual=r.manual||!allowed.contains(r.id);
            }
            require(r.manual||r.id!="Floor1_Small"||s.at("save_id")!="steamcampaign03.sav","Third-slot small room must remain manual");
            const auto& birth=row.at("native_birth_rules");
            r.breeds=it->breeding&&!birth.at("prevent_kittens").get<bool>()&&!birth.at("breed_suppression").get<bool>();
            r.exempt=birth.at("remove_kitten_limit").get<bool>();
            r.base=attributes(row.at("base_attributes"));
            r.count=integer(row.at("resident_count"),0,512);
            r.dead=dead[r.id];
            require(std::abs(number(birth.at("comfort_multiplier_for_population"))-
                (1.+.1*(r.base[0]-std::max(0,r.count-4))))<1e-7,"Unsupported Comfort modifier");
            const bool specific=weights.contains(r.id)&&!(r.id=="Attic"&&weights.at(r.id)==old_attic);
            const auto& w=specific?weights.at(r.id):roles.contains(r.role)?roles.at(r.role):weights.at("default");
            for(size_t k=0;k<3;++k)r.weights[k]=number(w.at(keys[k]));
            if(!specific&&!roles.contains(r.role)&&(r.explores()||r.role=="storage")) {
                r.weights[0]=r.role=="mutation"?.25:0.;
                r.weights[1]=0.;
            }
            const auto& g=row.at("geometry");
            r.width=integer(g.at("grid_width"),3,1000);r.height=integer(g.at("grid_height"),3,1000);
            const auto& support=g.at("support_grid");
            require(g.at("includes_border")==true&&support.at("width")==r.width&&support.at("height")==r.height&&
                support.at("cells_raw").size()==r.width*r.height&&g.at("collision_cells_raw").size()==r.width*r.height,
                "Incomplete collision/support grid");
            r.grid=g.at("collision_cells_raw").get<std::vector<int>>();
            r.owner.assign(r.grid.size(),-1);
            population.residents.push_back(r.count);
            population.eligible.push_back(0);
            rooms.push_back(std::move(r));
        }
        if(evolution.eligible_only)for(const auto& cat:s.at("cats")){
            if(cat.at("alive")!=true||cat.at("stray")!=false||cat.value("in_adventure_box",true)||
               cat.value("location_kind","")!="room")continue;
            const auto slots=evolution_slots(cat.at("physical_parts"));
            if(!slots.at("open").empty()&&slots.at("unknown").empty()){
                eligible.insert(cat.at("id").get<string>());
                ++population.eligible.at(by_id.at(cat.at("room_id").get<string>()));
            }
        }
        require(!rooms.empty()&&rooms.size()<=64&&s.at("furniture").size()<=2048,"Unsupported house size");
        std::set<string> ids;
        std::vector<int> placed_caps(rooms.size());
        std::vector<std::set<string>> membership(rooms.size());
        const auto locks=cfg.value("locked_ids",std::set<string>{});
        for(const auto& f:s.at("furniture")) {
            Item a;
            a.id=f.at("instance_id");a.type=f.at("type_id");
            require(!a.id.empty()&&ids.insert(a.id).second,"Duplicate furniture ID");
            const string room=f.at("room_id");
            a.room=room.empty()?-1:by_id.at(room);
            if(a.room>=0)membership[a.room].insert(a.id);
            a.stats=attributes(f.at("attributes"));
            const auto& pos=f.at("live_position_xy");
            for(int k:{0,1})a.pos[k]=integer(pos.at(k),-4096,4096);
            const auto& g=f.at("placement_rules");
            const auto& raw=g.at("collision_cells_raw");
            require(g.at("grid_width")==24&&g.at("grid_height")==24&&g.at("anchor")==json::array({12,12})&&
                raw.is_array()&&raw.size()==576,"Unknown furniture footprint");
            const auto& catalog=f.at("catalog");
            const auto& shape=catalog.at("geometry");
            a.movable=a.type!="poop"&&f.at("locked")==false&&!locks.contains(a.id)&&catalog.at("status")=="resolved"&&
                catalog.at("id")==f.at("type_id")&&shape.at("code_raw")==0&&shape.at("collision_cells_raw")==raw&&
                shape.at("anchor")==g.at("anchor")&&shape.at("cell_sample_offset")==json::array({.5,.5})&&
                (a.room<0||!rooms[a.room].manual);
            if(a.room>=0) {
                const auto& transform=f.at("transform");
                require(transform.at("rotation_raw")==0&&transform.at("scale")==json::array({1,1}),"Unverified rotation/scale");
            }
            const auto& special=f.at("special_effects");
            require(special.is_array(),"Missing special effects");
            a.cap=special.size()==1&&special[0].at("id")=="RemoveKittenLimit"&&special[0].at("value")==1;
            if(a.room>=0&&a.cap)++placed_caps[a.room];
            if(!special.empty()&&!a.cap)a.movable=false;
            for(const auto& e:f.at("special_effect_definitions").at("entries")) {
                const auto k=e.at("key").get<string>();
                if(k=="set") {
                    require(a.collection.empty(),"Multiple set names");
                    if(e.contains("value")&&e.at("value").is_string())a.collection=e.at("value").get<string>();
                    if(a.collection.empty())a.movable=false;
                } else if(k!="name"&&k!="desc"&&k!="special"&&k!="can_be_rare"&&k!="RemoveKittenLimit"&&
                    std::find(keys.begin(),keys.end(),k)==keys.end())a.movable=false;
            }
            int min_x=24,min_y=24;
            bool solid=false;
            for(int i=0;i<576;++i) {
                const int z=integer(raw[i],0,255);
                if(!z)continue;
                const int x=i%24,y=i/24;
                a.cells.push_back({x,y,z});
                min_x=std::min(min_x,x);min_y=std::min(min_y,y);
                if(z>4)a.movable=false;
                solid|=z==1||z==2;
                if(a.room<0)continue;
                auto& r=rooms[a.room];
                const int u=a.pos[0]+x,v=a.pos[1]+y;
                if(z==4)continue;
                require(u>=0&&u<r.width&&v>=0&&v<r.height,"Outside grid: "+a.id);
                const int p=v*r.width+u;
                if(z==3)require(r.grid[p]==2,"Missing observed support: "+a.id);
                if(z==3||z==5)r.blocked.insert(p);
                if(z!=1&&z!=2)continue;
                require(r.owner[p]<0&&(r.grid[p]==z||r.grid[p]==5),"Collision mismatch: "+a.id);
                if(r.grid[p]==5)a.movable=false;
                r.owner[p]=int(items.size());
            }
            if(!solid)a.movable=false;
            a.offset={min_x,min_y};
            for(auto& c:a.cells){c[0]-=min_x;c[1]-=min_y;}
            if((scope=="caps"&&!a.cap)||(scope=="single"&&(a.id!=requested||a.room>=0)))a.movable=false;
            a.packable=a.movable;
            if(!a.collection.empty())a.movable=false; // preserve phase-one mask control
            initial.push_back({a.room,a.room<0?XY{}:a.pos});
            items.push_back(std::move(a));
        }
        for(size_t i=0;i<rooms.size();++i) {
            const auto& declared=s.at("rooms")[i].at("furniture_instance_ids");
            require(declared.is_array()&&declared.size()==membership[i].size()&&
                declared.get<std::set<string>>()==membership[i],"Inconsistent room membership");
            require(placed_caps[i]==int(rooms[i].exempt),"Ambiguous or unobserved exemption source");
        }
        if(scope=="single")require(std::ranges::any_of(items,[&](const auto& a){
            return a.id==requested&&a.room<0&&a.packable;}),"Select one verified, unlocked inventory item");
        for(const auto& id:locks)require(ids.contains(id),"Unknown locked ID");
        for(const auto& r:rooms)for(int p:r.blocked)if(r.owner[p]>=0)items[r.owner[p]].movable=false;
        original.resize(items.size());std::iota(original.begin(),original.end(),0);
        for(int i:original)for(int j=0;j<i;++j) {
            const auto& a=items[i];const auto& b=items[j];
            if(a.movable&&b.movable&&(a.room>=0||b.room>=0)&&a.cells==b.cells)pairs.emplace_back(i,j);
        }
        const auto base=evaluate(original,population);
        require(base.valid&&std::abs(base.appeal-number(s.at("global_appeal")))<1e-7&&
            std::abs(base.food-number(s.at("food_capacity")))<1e-7,"Baseline fails global constraints");
    }

    Result evaluate(const Layout& x,const Occupancy& counts) const {
        Result out;
        out.stored_capacity=capacity;
        out.caps.resize(rooms.size());
        for(const auto& r:rooms)out.stats.push_back(r.base);
        for(int i:original) {
            const auto& old=items[i];const auto& now=items[x[i]];
            if(x[i]!=i&&(old.room>=0||items[x[i]].room>=0))++out.changes;
            if(old.room<0)continue;
            if(x[i]!=i)out.stored_capacity-=old.stats[6];
            const int j=old.room;
            out.caps[j]+=int(now.cap)-int(old.cap);
            if(i!=x[i])for(size_t k=0;k<keys.size();++k)out.stats[j][k]+=now.stats[k]-old.stats[k];
        }
        finish(out,counts,initial);
        return out;
    }

    Result evaluate(const Positions& x,const Occupancy& counts) const {
        Result out;
        out.stored_capacity=capacity;
        out.caps.resize(rooms.size());
        for(const auto& r:rooms)out.stats.push_back(r.base);
        for(int i:original)if(x[i]!=initial[i]) {
            ++out.changes;
            const auto& a=items[i];
            if(a.room>=0)out.stored_capacity-=a.stats[6];
            if(!a.packable)out.valid=false;
            const auto apply=[&](int room,int sign) {
                if(room<0)return;
                out.caps[room]+=sign*int(a.cap);
                for(size_t k=0;k<keys.size();++k)out.stats[room][k]+=sign*a.stats[k];
            };
            apply(a.room,-1);apply(x[i].room,1);
        }
        finish(out,counts,x);
        return out;
    }

    // A collection reward is a player preference, never a synthetic room buff.
    // Count unique type IDs in the best single room once per goal.
    double collections(const Positions& x,json* details=nullptr) const {
        double total=0;
        for(const auto& goal:goals) {
            std::map<int,std::set<string>> types;
            for(int i:original)if(x[i].room>=0&&items[i].collection==goal.name)
                types[x[i].room].insert(items[i].type);
            int best=-1,n=0;
            for(const auto& [room,t]:types)if(int(t.size())>n){best=room;n=int(t.size());}
            const double score=n>=goal.threshold?goal.reward:0.;
            total+=score;
            if(details)(*details)[goal.name]={{"room",best<0?"":rooms[best].id},{"distinct_types",n},
                {"required",goal.threshold},{"reward",score}};
        }
        return total;
    }

    void finish(Result& out,const Occupancy& counts,const Positions& positions) const {
        out.set_score=collections(positions);
        if(out.changes>budget||std::count(out.caps.begin(),out.caps.end(),1)>max_new_exemptions)out.valid=false;
        for(size_t i=0;i<rooms.size();++i) {
            const auto& r=rooms[i];const auto& a=out.stats[i];
            const int cap=int(r.exempt)+out.caps[i];
            if(cap<0||cap>1||(!r.breeds&&out.caps[i]>0))out.valid=false;
            out.caps[i]=cap;
            const double comfort=a[0]-std::max(0,counts[i]-4);
            out.attributes+=r.weights[0]*std::min(comfort,10.);
            out.attributes+=r.weights[1]*a[1]+r.weights[2]*a[2];
            out.evolution_score+=evolution.estimate(r,a,counts[i],counts.eligible[i]).score;
            if(r.breeds) {
                if(cap&&counts[i]>=2)out.exemption_score+=(headroom&&r.capacity-counts[i]<headroom)?-cap_value:cap_value;
            }
            out.appeal+=a[5];out.food+=a[6];
        }
        out.valid&=out.food>=food_min&&out.appeal>=appeal_min&&out.stored_capacity>=stock;
        out.attributes+=out.evolution_score+appeal_weight*std::min(appeal_goal,out.appeal)+food_weight*std::min(food_goal,out.food);
        out.score=out.attributes+out.exemption_score+out.set_score-move_cost*out.changes;
    }
    // Slots encode all observed cells, including support and clearance.
    // Restrict every swap to identical translated masks, preserving the grid.
    Layout search(Layout x,const Occupancy& counts,bool anneal,bool allow_caps) {
        auto best=x;
        double score=evaluate(x,counts).score,high=score;
        if(pairs.empty())return best;
        std::uniform_real_distribution<double> draw;
        std::uniform_int_distribution<size_t> pick(0,pairs.size()-1);
        const auto attempt=[&](int i,int j,double temperature) {
            if(!allow_caps&&(items[x[i]].cap||items[x[j]].cap))return false;
            std::swap(x[i],x[j]);
            const auto next=evaluate(x,counts);
            if(next.valid&&(next.score>score+1e-9||(temperature>0&&draw(rng)<std::exp((next.score-score)/temperature)))) {
                score=next.score;
                if(score>high+1e-9){high=score;best=x;}
                return true;
            }
            std::swap(x[i],x[j]);return false;
        };
        if(anneal) {
            for(int n=0;n<iterations;++n) {
                const auto [i,j]=pairs[pick(rng)];
                attempt(i,j,2.*std::pow(.005,double(n)/iterations));
            }
        } else {
            for(int pass=0;pass<16;++pass) {
                bool changed=false;
                for(auto [i,j]:pairs)changed|=attempt(i,j,0.);
                if(!changed)break;
            }
        }
        return best;
    }
};

// Feed projected room effects to M3 at the observed population. Its night
// model applies the destination population adjustment exactly once.
json project(const Search& h,const json& snapshot,const Result& values) {
    json rows=snapshot.at("rooms");
    for(size_t i=0;i<h.rooms.size();++i) {
        auto& row=rows[i];const auto& r=h.rooms[i];const auto& a=values.stats[i];
        for(size_t k=0;k<keys.size();++k)row["effective_attributes"][keys[k]]=row["base_attributes"][keys[k]]=a[k];
        const double comfort=a[0]-std::max(0,r.count-4);
        row["effective_attributes"]["Comfort"]=comfort;
        auto& b=row["native_birth_rules"];
        b["comfort_multiplier"]=b["comfort_multiplier_for_population"]=1.+.1*comfort;
        b["remove_kitten_limit"]=values.caps[i]!=0;
        const double delta=a[1]-r.base[1];
        if(!delta)continue;
        // Linear sensitivity model checked against the archived parameter
        // vectors. Refuse to extrapolate from an incompatible modifier.
        auto& p=row.at("native_inheritance_rules").at("parameters_at_zero_coi");
        const auto change=[&](int idx,double intercept,double slope) {
            require(std::abs(number(p.at(idx))-(intercept+slope*r.base[1]))<1e-7,"Unknown stimulation curve");
            p[idx]=intercept+slope*a[1];
        };
        change(0,.2,.025);change(1,.02,.005);change(2,.05,.01);
        for(int idx:{8,11,14,15})change(idx,0,.01);
        change(16,0,-.01);
    }
    return rows;
}

json preview(const Search& h,const Layout& x,const Occupancy& counts,const Result& v) {
    json changes=json::array(),rooms=json::object();
    std::set<int> used;
    for(int i:h.original) {
        const auto& slot=h.items[i];const auto& a=h.items.at(x[i]);
        require(used.insert(x[i]).second,"Duplicate instance assignment");
        if(x[i]==i)continue;
        require(a.movable&&slot.movable&&a.cells==slot.cells,"Invalid placement mask");
        if(slot.room<0&&a.room<0)continue;
        const XY pos{slot.pos[0]+slot.offset[0]-a.offset[0],slot.pos[1]+slot.offset[1]-a.offset[1]};
        changes.push_back({{"instance_id",a.id},{"from",a.room<0?"":h.rooms[a.room].id},
            {"to",slot.room<0?"":h.rooms[slot.room].id},{"to_xy",slot.room<0?json(nullptr):json(pos)},
            {"replaces",slot.room<0?json(nullptr):json(slot.id)}});
    }
    for(size_t i=0;i<h.rooms.size();++i) {
        auto& out=rooms[h.rooms[i].id];
        for(size_t k=0;k<keys.size();++k)out["base"][keys[k]]=v.stats[i][k];
        out["population"]=counts[i];
        const auto& room=h.rooms[i];
        const auto evo=h.evolution.estimate(room,v.stats[i],counts[i],counts.eligible[i]);
        out["evolution"]={{"role",room.role},{"scored",room.explores()},{"living",evo.living},
            {"attempt_probability",evo.attempt},{"full_pool_given_attempt",evo.full_pool},
            {"expected_attempts",evo.attempts},{"expected_full_pool_attempts",evo.full_attempts},{"score",evo.score}};
        out["effective_comfort"]=v.stats[i][0]-std::max(0,counts[i]-4);
        if(h.evolution.eligible_only)out["evolution"]["eligible"]=counts.eligible[i];
        out["exempt"]=v.caps[i]!=0;
        out["breeding_enabled"]=h.rooms[i].breeds;
    }
    json collections=json::object();
    h.collections(h.initial,&collections);
    return {{"set_goals",collections},{"set_score",v.set_score},{"changes",changes},{"rooms",rooms},{"appeal",v.appeal},
        {"food_capacity",v.food},{"capacity_after_storage",v.stored_capacity},{"attribute_value",v.attributes},
        {"evolution_score",v.evolution_score},{"exemption_score",v.exemption_score},{"change_cost",h.move_cost*v.changes},{"utility",v.score}};
}

// Positions carry the actual anchor coordinate. The normalized footprint
// starts at anchor + offset, with no implicit rotation or mirroring.
struct Board {
    Positions slots;
    std::vector<packing::Grid> grid;
    std::vector<Layout> parents;
    Layout order;
    static XY origin(const Item& a,Position p) {
        return {p.xy[0]+a.offset[0],p.xy[1]+a.offset[1]};
    }
    Board(const Search& h):slots(h.initial),parents(slots.size()) {
        for(const auto& room:h.rooms) {
            auto raw=room.grid;
            for(size_t i=0;i<raw.size();++i)if(room.owner[i]>=0&&raw[i]!=5)raw[i]=0;
            grid.emplace_back(room.width,room.height,std::move(raw));
        }
        // Build the original owner map first. The static grid retains
        // built-in platforms, obstacles, borders and all poop overlays.
        for(int i:h.original) {
            const auto& a=h.items[i];if(a.room<0)continue;
            auto& g=grid[a.room];const auto [x,y]=origin(a,slots[i]);
            for(auto [dx,dy,z]:a.cells) {
                const int u=x+dx,v=y+dy;
                require(u>=0&&u<g.width&&v>=0&&v<g.height,"Observed footprint outside room");
                const int j=v*g.width+u;
                require(g.terrain[j]<=5,"Observed footprint intersects blocked terrain");
                if(z<=2&&g.terrain[j]!=5){g.terrain[j]=z;g.owner[j]=i;}
            }
        }
        dependencies(h);
    }
    void dependencies(const Search& h) {
        for(int i:h.original) {
            auto& row=parents[i];row.clear();
            const auto p=slots[i];if(p.room<0)continue;
            const auto& a=h.items[i];const auto& g=grid[p.room];const auto [x,y]=origin(a,p);
            for(auto [dx,dy,z]:a.cells)if(z==3) {
                const int j=(y+dy)*g.width+x+dx;
                require(g.terrain.at(j)==2,"Missing support");
                const int provider=g.owner.at(j);
                if(provider>=0&&std::find(row.begin(),row.end(),provider)==row.end())row.push_back(provider);
            }
        }
        order=packing::order(parents);
    }
    // Expand a removal to every dependent. A locked descendant anchors
    // the whole part of the stack beneath it.
    bool detach(const Search& h,Layout& group,int limit) {
        std::vector<bool> take(slots.size());
        for(int i:group)take[i]=true;
        group.clear();
        for(int i:order) {
            for(int p:parents[i])if(take[p])take[i]=true;
            if(!take[i])continue;
            if(!h.items[i].packable||int(group.size())>=limit)return false;
            group.push_back(i);
        }
        for(auto it=group.rbegin();it!=group.rend();++it) {
            const int i=*it;const auto& a=h.items[i];auto& p=slots[i];
            if(p.room<0)continue;
            const auto [x,y]=origin(a,p);
            grid[p.room].remove(a.cells,x,y,i);p=Position{};
        }
        return true;
    }
    bool put(const Search& h,int i,Position p) {
        const auto& a=h.items[i];
        if(!a.packable||slots[i].room>=0||p.room<0||h.rooms.at(p.room).manual)return false;
        const auto [x,y]=origin(a,p);
        auto& g=grid[p.room];
        if(!g.fits(a.cells,x,y))return false;
        g.place(a.cells,x,y,i);slots[i]=p;
        return true;
    }
    bool insert(const Search& h,int i,int room,std::mt19937& rng) {
        if(h.rooms[room].manual||(h.items[i].cap&&!h.rooms[room].breeds))return false;
        const auto& g=grid[room];const auto& a=h.items[i];
        int max_x=0,max_y=0;
        for(auto [x,y,z]:a.cells){max_x=std::max(max_x,x);max_y=std::max(max_y,y);}
        const int w=g.width-max_x,ht=g.height-max_y;
        if(w<=0||ht<=0)return false;
        const int start=int(rng()%(w*ht));
        for(int n=0;n<w*ht;++n) {
            const int j=(start+n)%(w*ht);
            if(put(h,i,{room,{j%w-a.offset[0],j/w-a.offset[1]}}))return true;
        }
        return false;
    }
    bool accessible(const Search& h,const Board& original) const {
        for(int i:h.original)if(slots[i]==h.initial[i]) {
            for(int p:original.parents[i])if(slots[p]!=h.initial[p])return false;
        }
        return true;
    }
};

Board seed_board(const Search& h,const Layout& layout) {
    Board result(h);
    Layout moving;
    for(int i:h.original)if(i!=layout[i]&&h.items[i].room>=0)moving.push_back(i);
    const auto count=moving.size();
    require(result.detach(h,moving,h.budget)&&moving.size()==count,"Cannot release mask controls");
    for(int i:h.original)if(i!=layout[i]&&h.items[i].room>=0) {
        auto pos=h.initial[i];
        for(int k:{0,1})pos.xy[k]+=h.items[i].offset[k]-h.items[layout[i]].offset[k];
        require(result.put(h,layout[i],pos),"Cannot rebuild mask controls");
    }
    result.dependencies(h);
    return result;
}

// Try a whole collection as a single proposal. Remove obstructing pieces
// with their dependents, then refill the holes before scoring the bundle.
bool assemble(const Search& h,Board& trial,const SetGoal& goal,int room,std::mt19937& rng) {
    if(h.rooms[room].manual)return false;
    std::set<string> have;
    Layout offer,loose;
    for(int i:h.original)if(h.items[i].collection==goal.name) {
        if(trial.slots[i].room==room)have.insert(h.items[i].type);
        else if(h.items[i].packable)offer.push_back(i);
    }
    if(int(have.size())>=goal.threshold)return false;
    std::shuffle(offer.begin(),offer.end(),rng);
    for(int id:offer) {
        const auto& a=h.items[id];
        if(have.contains(a.type))continue;
        const auto& grid=trial.grid[room];
        const int start=int(rng()%grid.owner.size());
        for(int n=0;n<int(grid.owner.size());++n) {
            const int k=(start+n)%int(grid.owner.size()),x=k%grid.width,y=k/grid.width;
            Layout release{id};
            bool fits=true;
            for(auto [dx,dy,z]:a.cells) {
                if(x+dx>=grid.width||y+dy>=grid.height){fits=false;break;}
                const int j=(y+dy)*grid.width+x+dx;
                const int v=grid.terrain[j];
                if(v>5||(z==3&&v!=2)){fits=false;break;}
                if(z<=2&&v!=0) {
                    const int owner=grid.owner[j];
                    if(owner<0||!h.items[owner].packable||h.items[owner].collection==goal.name){fits=false;break;}
                    release.push_back(owner);
                }
            }
            if(!fits)continue;
            Board next=trial;
            if(!next.detach(h,release,h.budget))continue;
            if(std::any_of(release.begin(),release.end(),[&](int i){
                return trial.slots[i].room==room&&h.items[i].collection==goal.name;
            }))continue;
            if(!next.put(h,id,{room,{x-a.offset[0],y-a.offset[1]}}))continue;
            next.dependencies(h);
            trial=std::move(next);
            have.insert(a.type);
            for(int i:release)if(i!=id)loose.push_back(i);
            break;
        }
        if(int(have.size())>=goal.threshold)break;
    }
    if(int(have.size())<goal.threshold)return false;
    for(int i:loose)if(trial.slots[i].room<0) {
        const int first=int(rng()%h.rooms.size());
        for(int j=0;j<int(h.rooms.size());++j)
            if(trial.insert(h,i,(first+j)%int(h.rooms.size()),rng))break;
    }
    return true;
}

Board pack(const Search& h,const Board& start,const Occupancy& counts,int steps,unsigned seed) {
    std::mt19937 rng(seed);
    const Board base(h);
    Board current=start,best=start;
    double score=h.evaluate(start.slots,counts).score,high=score;
    Layout pool;
    for(int i:h.original)if(h.items[i].packable)pool.push_back(i);
    if(pool.empty()||!h.budget)return best;
    const auto pick=[&](const auto& range){return range[rng()%range.size()];};
    for(int step=0;step<steps;++step) {
        Board next=current;
        if(!h.goals.empty()&&step%13==0) {
            if(!assemble(h,next,pick(h.goals),int(rng()%h.rooms.size()),rng))continue;
        } else {
            Layout group;
            // Reopen a small region, including dependent stacks. Also try
            // insertion without removal and pure removal of low-value items.
            const int root=pick(pool);
            if(current.slots[root].room>=0)group.push_back(root);
            if(rng()%3==0) {
                const int extra=pick(pool);
                if(current.slots[extra].room>=0)group.push_back(extra);
            }
            if(!next.detach(h,group,h.budget))continue;
            Layout loose=group;
            for(int n=0;n<6;++n) {
                const int i=n?pick(pool):root;
                if(next.slots[i].room<0&&std::find(loose.begin(),loose.end(),i)==loose.end())loose.push_back(i);
            }
            std::shuffle(loose.begin(),loose.end(),rng);
            if(rng()%2)std::stable_sort(loose.begin(),loose.end(),[&](int a,int b){
                return h.items[a].cells.size()>h.items[b].cells.size();
            });
            const int passes=rng()%9?2:0;
            for(int pass=0;pass<passes;++pass)for(int i:loose) {
                if(next.slots[i].room>=0)continue;
                const int first=int(rng()%h.rooms.size());
                for(int j=0;j<int(h.rooms.size());++j)
                    if(next.insert(h,i,(first+j)%int(h.rooms.size()),rng))break;
            }
        }
        if(!next.accessible(h,base))continue;
        const auto value=h.evaluate(next.slots,counts);
        if(!value.valid)continue;
        const double temperature=.6*std::pow(.01,double(step)/steps);
        if(value.score<score&&std::generate_canonical<double,32>(rng)>=std::exp((value.score-score)/temperature))continue;
        next.dependencies(h);
        current=std::move(next);score=value.score;
        if(score>high+1e-9){best=current;high=score;}
    }
    return best;
}

json packed_preview(const Search& h,const Board& board,const Occupancy& counts,const Result& v) {
    const Board base(h);
    auto report=preview(h,h.original,counts,v);
    report["packing"]="free";
    report["set_goals"]=json::object();
    h.collections(board.slots,&report["set_goals"]);
    auto& changes=report["changes"];
    json store=json::array(),place=json::array(),edges=json::array();
    for(auto it=base.order.rbegin();it!=base.order.rend();++it) {
        const int i=*it;
        if(board.slots[i]!=h.initial[i]&&h.initial[i].room>=0)store.push_back(h.items[i].id);
    }
    Board replay=base;
    Layout group;
    for(int i:h.original)if(board.slots[i]!=h.initial[i]&&h.initial[i].room>=0)group.push_back(i);
    const auto expected=group.size();
    require(replay.detach(h,group,h.budget)&&group.size()==expected,"Unsafe storage sequence");
    for(int i:board.order) {
        const auto& a=h.items[i];const auto& to=board.slots[i];
        for(int p:board.parents[i])edges.push_back({h.items[p].id,a.id});
        if(to==h.initial[i])continue;
        json change={{"instance_id",a.id},{"from",a.room<0?"":h.rooms[a.room].id},
            {"to",to.room<0?"":h.rooms[to.room].id},{"to_xy",to.room<0?json(nullptr):json(to.xy)}};
        if(to.room>=0) {
            require(replay.put(h,i,to),"Invalid assembly sequence");
            place.push_back(change);
        }
        changes.push_back(change);
    }
    require(replay.slots==board.slots,"Assembly mismatch");
    report["store_order"]=store;report["place_order"]=place;report["support_edges"]=edges;
    return report;
}

// Use the same one-step preflight as the live adapter, advancing a private
// copy of just the fields it reads. No native functions or save operations.
json review_sequence(const json& snapshot,const json& layout,const std::set<string>& allowed) {
    json state=json::object(),steps=json::array();
    for(const char* key:{"save_id","day","source","furniture","rooms","global_appeal","food","food_capacity"})
        state[key]=snapshot.at(key);
    double minimum=number(state.at("food_capacity"));
    std::map<string,json*> items,rooms;
    for(auto& item:state.at("furniture"))items.emplace(item.at("instance_id").get<string>(),&item);
    for(auto& room:state.at("rooms"))rooms.emplace(room.at("id").get<string>(),&room);
    const auto apply=[&](const string& id,const string& room,const json& xy,bool store){
        const json action={{"kind",store?"StoreFurniture":"PlaceFurniture"},{"subject_id",id},{"room_id",room},{"xy",xy}};
        const auto checked=review_furniture_step(state,action,allowed);
        auto& item=*items.at(id);
        auto& target=*rooms.at(room);
        item["room_id"]=store?"":room;
        if(!store)item["live_position_xy"]=xy;
        target["geometry"]["collision_cells_raw"]=checked.at("grid");
        target["native_birth_rules"]["remove_kitten_limit"]=checked.at("exempt");
        target["base_attributes"]=checked.at("room_stats");
        state["food_capacity"]=checked.at("food_capacity");
        state["global_appeal"]=checked.at("appeal");
        minimum=std::min(minimum,number(state.at("food_capacity")));
        steps.push_back({{"action",action},{"food_capacity",state.at("food_capacity")},{"appeal",state.at("global_appeal")}});
    };
    json store=json::array(),place=json::array();
    for(const auto& change:layout.at("changes")){
        if(change.at("from")!="")store.push_back(change.at("instance_id"));
        if(change.at("to")!="")place.push_back(change);
    }
    if(layout.contains("store_order")){store=layout.at("store_order");place=layout.at("place_order");}
    try {
        for(const auto& id:store){
            const auto& item=*items.at(id.get<string>());
            apply(id,item.at("room_id"),item.at("live_position_xy"),true);
        }
        require(std::abs(number(state.at("food_capacity"))-number(layout.at("capacity_after_storage")))<1e-7,
            "Storage capacity differs from projection");
        for(const auto& change:place)apply(change.at("instance_id"),change.at("to"),change.at("to_xy"),false);
        for(const auto& [id,room]:rooms){
            const auto& final=layout.at("rooms").at(id);
            for(const auto* key:keys)require(std::abs(number(room->at("base_attributes").at(key))-
                number(final.at("base").at(key)))<1e-7,"Final room attributes differ");
            require(room->at("native_birth_rules").at("remove_kitten_limit")==final.at("exempt"),"Final exemption differs");
        }
        require(std::abs(number(state.at("food_capacity"))-number(layout.at("food_capacity")))<1e-7&&
            std::abs(number(state.at("global_appeal"))-number(layout.at("appeal")))<1e-7,"Final house totals differ");
    }catch(const std::runtime_error& e){
        return {{"passed",false},{"failed_step",steps.size()+1},{"reason",e.what()}};
    }
    return {{"passed",true},{"steps",std::move(steps)},{"minimum_food_capacity",minimum}};
}

double lower(const json& mc,const string& name,const string& metric) {
    for(const auto& pair:mc.at("paired_differences")) {
        const bool reverse=pair.at("first")==name;
        if(pair.at(reverse?"second":"first")!="original"||pair.at(reverse?"first":"second")!=name)continue;
        const auto& m=pair.at("second_minus_first_final_metrics").at(metric).at(reverse?"upper":"lower");
        return (reverse?-1.:1.)*number(m.at("mean"))-2.*number(m.at("monte_carlo_standard_error"));
    }
    throw std::runtime_error("Missing paired comparison");
}
}

json optimize_furniture(const json& s,const Policy& policy,const json& planner,const RuleSet& rules,const json& cfg) {
    require((rules.game_build_id==beta_build_27388741||rules.game_build_id==beta_build_27561992)&&s.at("game_build_id")==rules.game_build_id&&s.at("complete")==true&&s.at("snapshot_kind")=="live_house"&&
        s.at("source").at("executable_sha256")==string(beta_executable_sha256(rules.game_build_id)),"Need a build-matched complete archive");
    auto settings=planner_settings(s,planner);
    require(settings.adaptive_rooms,"Enable adaptive rooms and competition scoring");
    const auto tracking=s.value("runtime_task_tracking",json::object());
    if(tracking.value("in_scope",false)) {
        require(tracking.at("ready")==true,"Task protections unavailable");
        for(const auto& id:tracking.at("protected_ids"))settings.task_ids.insert(id.get<string>());
    }
    auto house=house_from_json(s);
    for(size_t i=0;i<house.cats.size();++i) {
        const auto& raw=s.at("cats")[i];
        if(raw.value("in_adventure_box",true)||raw.value("location_kind","")!="room")house.cats[i].locked=true;
    }
    const auto protected_policy=settings.with_stock_protection(policy);
    const unsigned days=integer(cfg.at("days"),7,60),samples=integer(cfg.at("samples"),2*days,100000);
    require(days==7||days==14||((days==30||days==60)&&cfg.contains("population")),"Long windows require dynamic simulation");
    const auto seed=integer(cfg.at("seed"),0,2147483647);
    const auto workers=static_cast<unsigned>(integer(cfg.at("workers"),1,32));
    const double cat_cost=number(cfg.at("cat_cost")),weight=number(cfg.at("utility_weight"));
    require(cat_cost>=0&&weight>=0,"Negative cost or weight");
    Search h(s,settings,cfg);
    json bottlenecks=json::object();
    if(cfg.value("adapt_to_donors",false)) {
        // Change candidate generation only. Projected layouts still need the
        // normal paired comparison, resource guards and independent confirmation.
        const auto assets=analyze_assets(house,protected_policy);
        for(auto& room:h.rooms)if(room.breeds&&!room.manual) {
            unsigned donors=0;
            for(const auto& cat:house.cats) {
                if(cat.room_id!=room.id||cat.stray||cat.alive!=true||cat.breeding_eligible!=true||
                   !assets.at("protected_cats").contains(cat.id))continue;
                for(const auto& reason:assets.at("protected_cats").at(cat.id)) {
                    const auto tag=reason.get<string>();
                    if(tag.starts_with("profile_skill_donor:")||tag.starts_with("profile_trait_donor:")) {
                        ++donors;break;
                    }
                }
            }
            const auto comfort=1.+.1*(room.base[0]-std::max(0,room.count-4));
            const auto priority=comfort<.5?0:1;
            if(donors)room.weights[priority]*=2.;
            bottlenecks[room.id]={{"donors",donors},{"comfort",comfort},
                {"emphasis",donors?keys[priority]:"none"},{"weights",room.weights}};
        }
    }
    auto greedy=h.search(h.original,h.population,false,true);
    auto annealed=h.search(greedy,h.population,true,true);
    auto control=h.search(h.original,h.population,false,false);
    json models=json::object(),layouts=json::object(),candidates=json::object();
    json search=json::object(),sequences=json::object();
    // Packing and mask swaps may describe the same final positions in
    // different orders. Do not spend the dynamic shortlist twice on them.
    std::map<string,json> destinations;
    std::map<string,unsigned> quotas;
    const auto counts=[](const json& option) {
        std::map<string,unsigned> result;
        for(const auto& pair:option.at("matched_pairs"))if(pair.at("allocated_profile").is_string())
            ++result[pair.at("allocated_profile").get<string>()];
        return result;
    };
    const auto propose=[&](const string& label,const Layout& x,const Board* packed=nullptr) {
        const auto describe=[&](const Occupancy& population) {
            return packed?packed_preview(h,*packed,population,h.evaluate(packed->slots,population)):
                preview(h,x,population,h.evaluate(x,population));
        };
        const auto v=packed?h.evaluate(packed->slots,h.population):h.evaluate(x,h.population);
        require(v.valid,"Invalid furniture search result");
        const auto rows=project(h,s,v);
        auto adapted=settings;
        for(size_t i=0;i<rows.size();++i) {
            const auto& r=h.rooms[i];
            for(auto& a:adapted.rooms)if(a.id==r.id) {
                a.stimulation=v.stats[i][1];
                a.exemption=v.caps[i]?"exempt":"limited";
                a.evidence="Offline furniture projection";
            }
            if(adapted.competition.contains(r.id))
                adapted.competition.at(r.id).comfort=rows[i].at("native_birth_rules").at("comfort_multiplier_for_population");
        }
        const auto plan=plan_rooms(house,policy,rules,adapted);
        require(plan.at("status")=="offline_feasible"&&plan.at("original").at("feasible")==true,
            "Repair original room constraints before furniture optimization");
        if(label=="original")quotas=counts(plan.at("original"));
        search[label]=describe(h.population);
        sequences[label]=review_sequence(s,search.at(label),settings.managed_rooms());
        if(label=="original")require(sequences.at(label).at("passed")==true,"Invalid baseline replay");
        auto& destination=destinations[label];
        for(const auto& change:search.at(label).at("changes"))
            destination[change.at("instance_id").get<string>()]={change.at("to"),change.at("to_xy")};
        Occupancy feedback=h.population;
        double best=-1e100;
        for(const string kind:{"original","greedy","annealed"}) {
            const auto& option=plan.at(kind);
            if(!option.is_object()||option.at("feasible")!=true||option.at("action_preview").at("sequence_feasible")!=true)continue;
            auto available=counts(option);
            if(std::any_of(quotas.begin(),quotas.end(),[&](const auto& q){return available[q.first]<q.second;}))continue;
            Occupancy pop;
            for(const auto& r:h.rooms)pop.residents.push_back(option.at("population").at(r.id).get<int>());
            pop.eligible.resize(h.rooms.size());
            for(const auto& entry:option.at("assignment"))
                if(h.eligible.contains(entry.at("cat_id").get<string>()))
                    ++pop.eligible.at(h.by_id.at(entry.at("room_id").get<string>()));
            const double proxy=number(option.at("score")[1]);
            if(proxy>best){best=proxy;feedback=pop;}
            const string key=kind=="original"?label:label+"_"+kind;
            bool duplicate=false;
            for(auto it=layouts.begin();it!=layouts.end();++it){
                const auto& prior=candidates.at(it.key()).at("furniture_strategy").get_ref<const string&>();
                if(it.value()==option.at("assignment")&&destinations.at(prior)==destination&&
                   sequences.at(prior).at("passed")==sequences.at(label).at("passed")){
                    duplicate=true;break;
                }
            }
            if(duplicate)continue;
            layouts[key]=option.at("assignment");models[key]=rows;
            candidates[key]={{"furniture",describe(pop)},
                {"cat_moves",option.at("action_preview").at("actions")},{"furniture_strategy",label},{"cat_strategy",kind}};
        }
        return feedback;
    };
    propose("original",h.original);
    propose("greedy",greedy);
    auto feedback=propose("annealed",annealed);
    propose("fixed_exemptions",control);
    auto joint=h.search(annealed,feedback,false,true);
    joint=h.search(joint,feedback,true,true);
    const auto planned=propose("feedback",joint);
    const int steps=std::max(cfg.value("scope","full")=="single"?128:0,
        integer(cfg.value("packing_iterations",json(0)),0,200000));
    if(steps) {
        auto packed=pack(h,Board(h),h.population,steps,seed);
        propose("packed",{},&packed);
        // Retain the original feasible controls. Start a second free search
        // from the strongest arrangement for the planned population.
        for(const auto* layout:{&greedy,&annealed,&joint}) {
            if(h.evaluate(*layout,planned).score>h.evaluate(packed.slots,planned).score)
                packed=seed_board(h,*layout);
        }
        auto improved=pack(h,packed,planned,steps,seed^0x745a1u);
        propose("packed_feedback",{},&improved);
    }
    const auto compare=[&](const json& cats,const json& rooms,unsigned draw) {
        return compare_beta_layouts(s,protected_policy,rules,cats,samples,draw,nullptr,{std::min(days,14u),0.,workers},&rooms);
    };
    auto screen=compare(layouts,models,seed);
    const double retained_limit=number(cfg.value("max_mean_retained",512.));
    const double baseline=number(search.at("original").at("attribute_value"));
    const double greedy_value=number(search.at("greedy").at("attribute_value"));
    const double floor_value=sequences.at("greedy").at("passed")==true?std::max(baseline,greedy_value):baseline;
    require(retained_limit>=0,"Negative retained offspring limit");
    const auto rate=[&](const json& mc,const string& key) {
        const auto& candidate=candidates.at(key);
        const double coverage=lower(mc,key,"window_goal_coverage");
        const double stock=lower(mc,key,"newborn_recovery_candidates");
        const double utility=number(candidate.at("furniture").at("utility"))-
            number(candidates.at("original").at("furniture").at("utility"));
        const double net=coverage+weight*utility-cat_cost*candidate.at("cat_moves").size();
        const auto& retained=mc.at("layouts").at(key).at("retained_offspring");
        const double upper=number(retained.at("mean"))+2.*number(retained.at("monte_carlo_standard_error"));
        const double value=number(candidate.at("furniture").at("attribute_value"));
        json reasons=json::array();
        if(!sequences.at(candidate.at("furniture_strategy").get<string>()).at("passed").get<bool>())reasons.push_back("sequence");
        if(value<floor_value-1e-9)reasons.push_back("attributes");
        if(upper>retained_limit)reasons.push_back("retained_limit");
        if(stock< -1e-9)reasons.push_back("stock");
        if(coverage< -1e-9)reasons.push_back("coverage");
        if(utility< -1e-9)reasons.push_back("utility");
        if(net<=1e-9)reasons.push_back("net");
        return json{{"retained_mean_upper",upper},{"coverage_lower",coverage},{"stock_lower",stock},{"utility_delta",utility},
            {"attribute_margin",value-floor_value},{"net",net},{"accepted",reasons.empty()},{"reasons",reasons}};
    };
    const auto effort=[&](const string& key){
        const auto& option=candidates.at(key);
        return option.at("cat_moves").size()+option.at("furniture").at("changes").size();
    };
    const bool minimal=cfg.value("minimal_moves",cfg.value("scope","full")!="full");
    auto prefer=[&](const string& a,const string& b,double gain,double prior){
        if(minimal&&b!="original"&&effort(a)!=effort(b))return effort(a)<effort(b);
        return gain>prior;
    };
    string winner="original";double high=0;
    for(auto it=candidates.begin();it!=candidates.end();++it)if(it.key()!="original") {
        auto evidence=rate(screen,it.key());
        if(evidence.at("accepted")==true&&prefer(it.key(),winner,number(evidence.at("net")),high)) {
            high=number(evidence.at("net"));winner=it.key();
        }
        it.value()["screen"]=std::move(evidence);
    }
    // Rank a shortlist on actual multi-generation trajectories. Keep both
    // furniture-only and joint proposals eligible for the same comparison.
    json dynamic=json::object();
    const bool multigen=cfg.contains("population");
    const auto dynamic_run=[&](const string& key,json options) {
        const auto& entry=candidates.at(key);
        const auto& moves=entry.at("cat_moves");
        const double capacity=number(entry.at("furniture").at("food_capacity"));
        require(capacity>=1&&capacity<=100000&&capacity==std::floor(capacity),"Bad projected capacity");
        const PopulationProjection projection{models.at(key),unsigned(capacity)};
        auto simulation=simulate_population(s,policy,settings,rules,options,&moves,&projection);
        const auto& comparison=simulation.at("branches").at("comparison").at(std::to_string(days));
        const double net=number(comparison.at("net_lower"))-2.*number(comparison.at("paired_standard_error"));
        const auto& means=simulation.at("branches").at("proposed").at(std::to_string(days)).at("means_through_stop");
        const bool complete=comparison.at("complete")==true&&comparison.at("resource_guard")==true;
        const double retained=means.value("retained",0.)/days;
        const double score=net+weight*number(entry.at("screen").at("utility_delta"));
        json reasons=json::array();
        if(!complete)reasons.push_back(comparison.at("complete")==true?"resources":"incomplete");
        if(retained>retained_limit)reasons.push_back("retained_limit");
        if(net<=1e-9)reasons.push_back("dynamic_net");
        return json{{"accepted",reasons.empty()},{"reasons",reasons},
            {"mean_retained",retained},{"net_lower_with_margin",net},{"score",score},{"simulation",std::move(simulation)}};
    };
    if(multigen) {
        const auto& opt=cfg.at("population");
        validate_population_scenario(opt);
        require(opt.value("days",14u)>=days,"Population simulation shorter than scoring horizon");
        const auto dynamic_seed=integer(opt.at("seed"),0,2147483647);
        require(dynamic_seed!=seed&&opt.at("move_cost")==cat_cost&&opt.at("trials")>=2,"Need distinct seeds, matching move cost and multiple trials");
        const int limit=integer(cfg.at("shortlist"),1,16);
        std::vector<string> ranked;
        for(auto it=candidates.begin();it!=candidates.end();++it)
            if(it.key()!="original"&&it.value().at("screen").at("accepted")==true&&
               it.value().at("cat_moves").size()<=opt.at("daily_moves").get<unsigned>())ranked.push_back(it.key());
        std::stable_sort(ranked.begin(),ranked.end(),[&](const string& a,const string& b) {
            return prefer(a,b,number(candidates.at(a).at("screen").at("net")),number(candidates.at(b).at("screen").at("net")));
        });
        winner="original";high=0;
        for(int i=0;i<std::min(limit,int(ranked.size()));++i) {
            const auto& key=ranked[i];
            auto result=dynamic_run(key,opt);
            if(result.at("accepted")==true&&prefer(key,winner,number(result.at("score")),high)) {
                high=number(result.at("score"));winner=key;
            }
            dynamic[key]=std::move(result);
        }
    }
    json confirmation=nullptr;
    const string screened=winner;
    if(winner!="original") {
        const auto subset=[&](const json& obj){return json{{"original",obj.at("original")},{winner,obj.at(winner)}};};
        auto validation=compare(subset(layouts),subset(models),seed^0x9e3779b9u);
        confirmation=rate(validation,winner);
        confirmation["seed"]=validation.at("seed");
        if(multigen&&confirmation.at("accepted")==true) {
            auto options=cfg.at("population");
            options["seed"]=options.at("seed").get<unsigned>()^0x35b9ecf1u;
            require(options.at("seed")!=seed,"Overlapping simulation seeds");
            options["trials"]=integer(cfg.at("confirmation_trials"),2,2000);
            auto repeated=dynamic_run(winner,options);
            confirmation["accepted"]=repeated.at("accepted");
            confirmation["reasons"]=repeated.at("reasons");
            confirmation["population"]=std::move(repeated);
        }
        if(confirmation.at("accepted")!=true)winner="original";
    }
    const auto& selected=candidates.at(winner);
    json relocations=json::array(),placements=json::array();
    for(const auto& change:selected.at("furniture").at("changes")) {
        if(change.at("from")!="")relocations.push_back(change.at("instance_id"));
        if(change.at("to")!="")placements.push_back(change);
    }
    const auto& furniture=selected.at("furniture");
    if(furniture.contains("store_order")) {
        relocations=furniture.at("store_order");placements=furniture.at("place_order");
    }
    json preview_steps={{"store_first",relocations},{"place_after_storage",placements},
        {"cat_moves_after_reobserve",selected.at("cat_moves")},{"native_placement_verified",false}};
    const auto selected_value=number(furniture.at("attribute_value"));
    json decision={{"original",baseline},{"greedy",greedy_value},{"required",floor_value},{"selected",selected_value},
        {"meets_floor",selected_value>=floor_value-1e-9},{"fallback",winner=="original"},
        {"independent_confirmation",!confirmation.is_null()&&confirmation.at("accepted")==true}};
    json impact={{"stores",relocations.size()},{"placements",placements.size()},
        {"cat_moves",selected.at("cat_moves").size()},{"food_floor",h.food_min},{"appeal_floor",h.appeal_min},
        {"capacity_gap",std::max(0.,h.food_goal-number(furniture.at("food_capacity")))},
        {"appeal_gap",std::max(0.,h.appeal_goal-number(furniture.at("appeal")))},
        {"retained_before",screen.at("layouts").at("original").at("retained_offspring")},
        {"retained_after",screen.at("layouts").at(winner).at("retained_offspring")},
        {"on_interruption","reobserve_before_replanning"}};
    return {{"impact",impact},{"preview",preview_steps},{"population_trials",std::move(dynamic)},{"model",steps||multigen?"offline_furniture_v2":"offline_furniture_v1"},{"execution_eligible",false},{"game_writes",false},{"calibrated",false},
        {"evolution_model",{{"version",1},{"field","Evolution"},{"attempt_value",h.evolution.attempt_value},
            {"full_pool_bonus",h.evolution.full_pool_bonus},{"legacy_weights_ignored",h.legacy_weights},
            {"eligible_only",h.evolution.eligible_only},{"scope","one night, projected opportunities; no target hits or simulated mutations"}}},
        {"save_id",s.at("save_id")},{"day",s.at("day")},{"source",s.at("source")},{"state_version",s.at("state_version")},
        {"game_build_id",rules.game_build_id},{"settings",cfg},{"compatible_swaps",h.pairs.size()},
        {"screened",screened},{"selected",winner},{"confirmation",confirmation},
        {"attribute_comparison",decision},{"sequence_checks",std::move(sequences)},
        {"donor_bottlenecks",std::move(bottlenecks)},
        {"search",std::move(search)},{"candidates",std::move(candidates)},{"mc",std::move(screen)}};
}
}
