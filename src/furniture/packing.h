#pragma once
#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>
#include <vector>

namespace autohouse::packing {
using Cell=std::array<int,3>;

// A grid has immutable terrain and a mutable layer of instance indices.
// Cell 3 requires code 2, including support from an already placed piece.
// Cell 4 only participates in bounds/terrain checks.
struct Grid {
    int width,height;
    std::vector<int> terrain,owner;
    Grid(int w,int h,std::vector<int> raw):width(w),height(h),terrain(std::move(raw)),owner(terrain.size(),-1) {
        if(w<=0||h<=0||size_t(w)*h!=terrain.size())throw std::runtime_error("Invalid furniture grid");
    }
    bool fits(const std::vector<Cell>& cells,int x,int y) const {
        for(auto [dx,dy,z]:cells) {
            const int u=x+dx,v=y+dy;
            if(u<0||u>=width||v<0||v>=height)return false;
            const int here=terrain[v*width+u];
            if(here<0||here>5||z<1||z>4)return false;
            if((z<=2&&here!=0)||(z==3&&here!=2))return false;
        }
        return true;
    }
    void place(const std::vector<Cell>& cells,int x,int y,int id) {
        if(!fits(cells,x,y))throw std::runtime_error("Unsupported or overlapping placement");
        for(auto [dx,dy,z]:cells)if(z<=2) {
            const int i=(y+dy)*width+x+dx;
            terrain[i]=z;owner[i]=id;
        }
    }
    void remove(const std::vector<Cell>& cells,int x,int y,int id) {
        for(auto [dx,dy,z]:cells)if(z<=2) {
            const int i=(y+dy)*width+x+dx;
            if(owner.at(i)!=id)throw std::runtime_error("Mismatched removal");
            terrain[i]=0;owner[i]=-1;
        }
    }
};

// A support with several children is removed after all of them. A child
// spanning two supports is placed after both. Reject cyclic arrangements.
inline std::vector<int> order(const std::vector<std::vector<int>>& parents) {
    std::vector<int> result,state(parents.size());
    auto visit=[&](auto& self,int id)->void {
        if(state.at(id)==2)return;
        if(state[id]==1)throw std::runtime_error("Cyclic furniture supports");
        state[id]=1;
        for(int p:parents[id])self(self,p);
        state[id]=2;
        result.push_back(id);
    };
    for(int i=0;i<int(parents.size());++i)visit(visit,i);
    return result;
}
}
