#include "../src/runtime/furniture_native.h"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace autohouse::furniture_native;
namespace {
struct Object {
    std::array<unsigned char,1280> data{};
    operator Address() const {return reinterpret_cast<Address>(data.data());}
    template<class T>void set(unsigned off,T value){std::memcpy(data.data()+off,&value,sizeof(value));}
    void str(unsigned off,const char* value) {
        std::memcpy(data.data()+off,value,std::strlen(value)+1);
        set(off+16,std::strlen(value));set(off+24,Address(15));
    }
};
Object house,grid,entity,piece,record,transform,manager;
Address records=record,slot=manager;
bool legal=true;
std::vector<int> calls;
void check(bool ok){if(!ok)throw std::runtime_error("bad native furniture sequence");}
template<class F>void reject(F test) {
    try{test();}catch(const std::runtime_error&){return;}
    throw std::runtime_error("accepted invalid operation");
}
}
int main() try {
    reject([]{bind(1,"27388741","");});
    Step step{77,"lamp","A",{-9,-8},{},false};
    step.shape[12*24+12]=2;
    manager.set(0x3c,1u);manager.set(0x40,Address(&records));
    entity.set(8,Address(house));
    record.set(0,step.instance);record.str(8,"lamp");record.str(0x30,"");
    grid.set(0,Address(1));grid.set(0x18,Address(entity));grid.str(0x40,"A");grid.set(0x38,Address(transform));
    piece.set(0,Address(2));piece.set(0x18,Address(entity));piece.set(0x318,Address(record));
    piece.set(0x320,step.instance);piece.set(0x50,Address(&step.shape));piece.set(0x38,Address(transform));
    transform.set(0xb8,Point{1.,1.});
    Binding api{1,2,Address(&slot),
        [](Address h)->Address {check(h==house);calls.push_back(1);return entity;},
        [](Address h,Address e,const std::uint64_t* id)->Address {check(h==house&&e==entity&&*id==77);calls.push_back(2);return piece;},
        [](Address p){check(p==piece);calls.push_back(3);},
        [](Address p){check(p==piece);piece.set(0x48,Address(0));record.str(0x30,"");calls.push_back(4);},
        [](Address p,Address g,bool permissive){check(p==piece&&g==grid&&!permissive);calls.push_back(5);return legal;},
        [](Address p,Address g){check(p==piece&&g==grid);piece.set(0x48,g);record.str(0x30,"A");record.set(0x50,XY{-9,-8});calls.push_back(6);},
        [](Address t,Point* out,const Point* xy){check(t==transform&&*xy==Point{3.,4.});*out=*xy;return out;},
        [](Address,XY* out,XY xy,Address){check(xy==XY{});*out={-9,-8};return out;},
        [](Address g){calls.push_back(7);return g;},[](Address g){calls.push_back(8);return g;}};
    const auto place=[&]{apply(api,house,grid,{},step);};
    place();check(calls==std::vector<int>{1,2,5,6,7,8});
    calls.clear();reject(place);check(calls.empty());
    std::array<Address,1> placed{piece};
    step.store=true;step.xy[0]++;
    reject([&]{apply(api,house,grid,placed,step);});check(calls.empty());
    --step.xy[0];
    Object dependent;
    Shape child{};child[0]=3;
    dependent.set(0,Address(2));dependent.set(0x48,Address(grid));dependent.set(0x50,Address(&child));
    std::array<Address,2> stack{piece,dependent};
    step.shape[0]=2;
    reject([&]{apply(api,house,grid,stack,step);});check(calls.empty());
    step.shape[0]=0;
    apply(api,house,grid,placed,step);
    check(calls==std::vector<int>{4,3,7,8});
    calls.clear();step.store=false;legal=false;reject(place);
    check(calls==std::vector<int>{1,2,5,3});
    calls.clear();++step.instance;reject(place);check(calls.empty());
    return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
