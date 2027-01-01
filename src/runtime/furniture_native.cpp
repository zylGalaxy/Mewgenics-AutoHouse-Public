#include "furniture_native.h"
#include "autohouse/furniture_target.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace autohouse::furniture_native {
namespace {
void need(bool value,const char* message) {
    if(!value)throw std::runtime_error(message);
}
template<class T=Address>T get(Address ptr,unsigned offset=0) {
    need(ptr!=0,"Null native furniture object");
    T result;
    std::memcpy(&result,reinterpret_cast<const void*>(ptr+offset),sizeof(result));
    return result;
}
std::string_view text(Address address) {
    const auto length=get(address,16),capacity=get(address,24);
    need(length<=capacity&&length<=65536,"Invalid furniture string");
    const auto data=capacity<16?address:get(address);
    need(data!=0,"Missing furniture string");
    return {reinterpret_cast<const char*>(data),length};
}
Address find_record(const Binding& api,std::uint64_t id) {
    const auto manager=get(api.manager_slot);
    const auto count=get<unsigned>(manager,0x3c);
    const auto records=get(manager,0x40);
    need(count<=100000,"Invalid furniture inventory");
    Address found=0;
    for(unsigned i=0;i<count;++i) {
        const auto candidate=get(records,i*8);
        if(get(candidate)!=id)continue;
        need(!found,"Duplicate furniture record");
        found=candidate;
    }
    need(found!=0,"Missing furniture record");
    return found;
}
}
Binding bind(Address base,std::string_view build,std::string_view hash) {
    need(base&&build==target::game_build_id&&hash==target::executable_sha256,
         "Unsupported furniture build");
    need(get(base,target::FurnitureGrid+target::room_effects_vtable_slot)==base+target::refresh_room_effects,"FurnitureGrid effects slot changed");
    return {base+target::FurnitureGrid,base+target::FurniturePiece,base+target::inventory_slot,
        reinterpret_cast<decltype(Binding::create_entity)>(base+target::create_entity),
        reinterpret_cast<decltype(Binding::create_piece)>(base+target::create_piece),
        reinterpret_cast<decltype(Binding::release)>(base+target::release),
        reinterpret_cast<decltype(Binding::detach)>(base+target::detach),
        reinterpret_cast<decltype(Binding::fits)>(base+target::fits),
        reinterpret_cast<decltype(Binding::place)>(base+target::place),
        reinterpret_cast<decltype(Binding::to_world)>(base+target::to_world),
        reinterpret_cast<decltype(Binding::cell)>(base+target::cell),
        reinterpret_cast<decltype(Binding::effects)>(base+target::refresh_room_effects),
        reinterpret_cast<decltype(Binding::comfort)>(base+target::refresh_population_comfort)};
}
void apply(const Binding& api,Address house,Address grid,std::span<const Address> placed,const Step& step) {
    need(!get<unsigned char>(house,0x4b0)&&get(grid)==api.grid_table&&get(get(grid,0x18),8)==house,
         "Foreign or closing furniture scene");
    need(!step.room.empty()&&text(grid+0x40)==step.room&&step.type!="poop"&&!step.type.empty(),"Invalid room or item");
    need(std::none_of(step.shape.begin(),step.shape.end(),[](auto z){return z>4;})&&
         std::any_of(step.shape.begin(),step.shape.end(),[](auto z){return z==1||z==2;}),"Unsupported footprint");
    const auto record=find_record(api,step.instance);
    need(text(record+8)==step.type,"Furniture type changed");
    Address piece=0;
    // Resolve the instance again on the game thread. Even with a valid
    // topological plan, another piece may have been added above this one.
    for(const Address other:placed) {
        need(get(other)==api.piece_table,"Invalid furniture list");
        if(get(other,0x320)==step.instance) {
            need(!piece,"Duplicate scene instance");
            piece=other;
            continue;
        }
        if(!step.store||get(other,0x48)!=grid)continue;
        const auto mask=get<Shape>(get(other,0x50));
        for(int i=0;i<576;++i)if(mask[i]==3||mask[i]==5) {
            XY pos{};
            api.cell(other,&pos,{i%24,i/24},grid);
            const auto x=std::int64_t(pos[0])-step.xy[0],y=std::int64_t(pos[1])-step.xy[1];
            if(x>=0&&x<24&&y>=0&&y<24)
                need(step.shape[size_t(y*24+x)]!=2,"Remove dependent or overlay first");
        }
    }
    const auto validate=[&] {
        need(get(piece)==api.piece_table&&get(piece,0x318)==record&&get(piece,0x320)==step.instance&&
             get(get(piece,0x18),8)==house&&get<Shape>(get(piece,0x50))==step.shape,"Changed piece");
        need(!get<unsigned char>(piece,0x2f0)&&!get<unsigned char>(piece,0x2f1)&&!get<unsigned>(piece,0x30c),
             "Furniture drag in progress");
        const auto transform=get(piece,0x38);
        need(get<double>(transform,0xa8)==0.&&get<Point>(transform,0xb8)==Point{1.,1.},"Unsupported transform");
    };
    if(step.store) {
        need(piece!=0,"Missing placed instance");
        validate();
        need(get(piece,0x48)==grid&&text(record+0x30)==step.room&&get<XY>(record,0x50)==step.xy,"Stale source");
        api.detach(piece);
        need(!get(piece,0x48)&&text(record+0x30).empty(),"Detach failed");
        api.release(piece); // Retire scene entity only. Never delete the inventory record.
    } else {
        need(!piece&&text(record+0x30).empty(),"Already placed");
        const Point local{double(step.xy[0])+12.,double(step.xy[1])+12.};
        Point world{};
        api.to_world(get(grid,0x38),&world,&local);
        const auto entity=api.create_entity(house);
        need(entity!=0,"Could not create furniture entity");
        piece=api.create_piece(house,entity,&step.instance);
        need(piece!=0,"Could not create furniture piece");
        try {
            validate();
            need(!get(piece,0x48),"Unexpected placed component");
            const std::array<double,3> position{world[0],world[1],0.};
            std::memcpy(reinterpret_cast<void*>(get(piece,0x38)+0x80),position.data(),sizeof(position));
            XY observed{};
            api.cell(piece,&observed,{0,0},grid);
            need(observed==step.xy&&api.fits(piece,grid,false),"Native coordinates or collision rejected");
        } catch(...) {
            if(!get(piece,0x48)&&!get<unsigned char>(entity,0x18))api.release(piece);
            throw;
        }
        api.place(piece,grid);
        need(get(piece,0x48)==grid&&text(record+0x30)==step.room&&get<XY>(record,0x50)==step.xy,
             "Native placement readback mismatch");
    }
    api.effects(grid);
    api.comfort(grid);
}
}
