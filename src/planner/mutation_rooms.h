#pragma once
#include "autohouse/planner.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace autohouse::nursery {
using Layout=std::vector<int>;
struct Pair {int a,b;std::string goal;};
struct Room {
    unsigned capacity,fixed,observed;
    double comfort;
    bool breed,manual,storage;
};
inline bool mutation_goal(const Profile& p){
    return p.minimum_breeders && std::any_of(p.allowed.begin(),p.allowed.end(),[](const auto& t){return !t.empty();});
}
inline unsigned goal_count(const Policy& policy){
    return static_cast<unsigned>(std::count_if(policy.profiles.begin(),policy.profiles.end(),mutation_goal));
}
// Choice-weight surrogate only. Native mating stays stochastic. Never alter the
// room, movement, protection or sex constraints to force a separation.
struct Quality {
    unsigned supported=0,distinct=0;
    double weakest=0.,total=0.;
    unsigned moves=0;
    bool better(const Quality& b)const {
        if(supported!=b.supported)return supported>b.supported;
        if(distinct!=b.distinct)return distinct>b.distinct;
        if(std::abs(weakest-b.weakest)>1e-10)return weakest>b.weakest;
        if(std::abs(total-b.total)>1e-10)return total>b.total;
        return moves<b.moves;
    }
};
template<class Weight,class Allowed,class Check>
Layout separate(const std::vector<Room>& rooms,const std::vector<Pair>& pairs,
                const Layout& initial,const Layout& base,const std::vector<bool>& fixed,
                unsigned budget,Weight weight,Allowed allowed,Check check){
    if(pairs.empty()||!budget)return base;
    const int n=static_cast<int>(base.size()),nr=static_cast<int>(rooms.size());
    auto moves=[&](const Layout& x){
        unsigned changed=0;
        for(int i=0;i<n;++i)changed+=x[i]!=initial[i];
        return changed;
    };
    auto population=[&](const Layout& x){
        std::vector<unsigned> counts;
        for(const auto& r:rooms)counts.push_back(r.fixed);
        for(int r:x)if(r>=0)++counts[r];
        return counts;
    };
    auto quality=[&](const Layout& x){
        auto counts=population(x);
        Quality result;
        result.moves=moves(x);
        std::set<int> used;
        for(const auto& p:pairs){
            const int r=x[p.a];
            if(r<0||r!=x[p.b]||!rooms[r].breed)continue;
            const auto& room=rooms[r];
            const double comfort=room.comfort+.1*(double(std::max(4u,room.observed))-std::max(4u,counts[r]));
            const double ab=weight(r,p.a,p.b),ba=weight(r,p.b,p.a);
            if(comfort<=1.e-8||ab<=0.||ba<=0.)continue;
            double ta=0.,tb=0.;
            for(int i=0;i<n;++i)if(x[i]==r){ta+=weight(r,p.a,i);tb+=weight(r,p.b,i);}
            const double f=std::sqrt(comfort);
            const double q=.5*(ab/ta+ba/tb)*std::min(1.,ab*f)*std::min(1.,ba*f);
            if(q<=0.)continue;
            used.insert(r);
            if(!result.supported++||q<result.weakest)result.weakest=q;
            result.total+=q;
        }
        result.distinct=static_cast<unsigned>(used.size());
        return result;
    };
    Layout best=base;
    auto optimum=quality(best);
    auto pinned=fixed;
    for(const auto& p:pairs)pinned[p.a]=pinned[p.b]=true;
    auto consider=[&](Layout x){
        auto counts=population(x);
        unsigned cost=moves(x);
        if(cost>budget)return;
        std::set<int> nurseries;
        for(const auto& p:pairs)if(x[p.a]==x[p.b]&&x[p.a]>=0&&rooms[x[p.a]].breed)nurseries.insert(x[p.a]);
        auto accept=[&](){
            for(int r=0;r<nr;++r)if(counts[r]>rooms[r].capacity)return;
            auto q=quality(x);
            if(q.better(optimum)&&check(x)){best=x;optimum=q;}
        };
        accept();
        // Clear the most obstructive resident from the weakest room first.
        // Never fill another selected nursery or transfer a cat twice.
        std::vector<double> competition(n);
        for(const auto& p:pairs){
            const int r=x[p.a];
            if(!nurseries.contains(r)||x[p.b]!=r)continue;
            for(int i=0;i<n;++i)if(x[i]==r&&!pinned[i])
                competition[i]+=weight(r,p.a,i)+weight(r,p.b,i)+weight(r,i,p.a)+weight(r,i,p.b);
        }
        while(cost<budget){
            int from=-1,to=-1;
            double score=0.;
            for(int i=0;i<n;++i)if(!pinned[i]&&x[i]==initial[i]&&nurseries.contains(x[i])){
                const int r=x[i];
                const double comfort=rooms[r].comfort+.1*(double(std::max(4u,rooms[r].observed))-std::max(4u,counts[r]));
                const double gain=(counts[r]>rooms[r].capacity?10000.:0.)+
                    (comfort<=1.e-8?100.:0.)+competition[i]/std::max(.05,comfort);
                if(gain<=score)continue;
                int dest=-1;
                for(int j=0;j<nr;++j){
                    if(nurseries.contains(j)||rooms[j].manual||counts[j]>=rooms[j].capacity||!allowed(i,j))continue;
                    if(dest<0||rooms[j].storage>rooms[dest].storage||
                       (rooms[j].storage==rooms[dest].storage&&rooms[j].capacity-counts[j]>rooms[dest].capacity-counts[dest]))dest=j;
                }
                if(dest>=0){from=i;to=dest;score=gain;}
            }
            if(from<0)break;
            --counts[x[from]];++counts[to];x[from]=to;++cost;
            accept();
        }
    };
    consider(base);
    if(initial!=base)consider(initial);
    // One pair at a time, then repeat from the improved layout. Capacity is
    // checked again after clearance, not only on the temporary trial layout.
    for(size_t pass=0;pass<=pairs.size();++pass){
        const Layout anchor=pass==0?initial:pass==1?base:best;
        if(pass==1&&base==initial)continue;
        for(const auto& p:pairs)for(int r=0;r<nr;++r){
            if(!rooms[r].breed||rooms[r].manual||!allowed(p.a,r)||!allowed(p.b,r)||
               (anchor[p.a]==r&&anchor[p.b]==r)||weight(r,p.a,p.b)<=0||weight(r,p.b,p.a)<=0)continue;
            Layout candidate=anchor;candidate[p.a]=candidate[p.b]=r;
            consider(std::move(candidate));
        }
        if(pass>0&&anchor==best)break;
    }
    return best;
}
}
