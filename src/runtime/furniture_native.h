#pragma once
#include <array>
#include <cstdint>
#include <string_view>
#include <span>

namespace autohouse::furniture_native {
using Address=std::uintptr_t;
using XY=std::array<std::int32_t,2>;
using Point=std::array<double,2>;
using Shape=std::array<unsigned char,576>;
struct Step {
    std::uint64_t instance;
    std::string_view type,room;
    XY xy;
    Shape shape;
    bool store;
};
// One game-thread operation after resolving a fresh, approved preview. Scene
// addresses must be discarded between steps. This library has no loader entry.
struct Binding {
    Address grid_table,piece_table,manager_slot;
    Address (*create_entity)(Address);
    Address (*create_piece)(Address,Address,const std::uint64_t*);
    void (*release)(Address);
    void (*detach)(Address);
    bool (*fits)(Address,Address,bool);
    void (*place)(Address,Address);
    Point* (*to_world)(Address,Point*,const Point*);
    XY* (*cell)(Address,XY*,XY,Address);
    Address (*effects)(Address);
    Address (*comfort)(Address);
};
Binding bind(Address base,std::string_view build,std::string_view verified_sha256);
void apply(const Binding&,Address house,Address grid,std::span<const Address> placed,const Step&);
}
