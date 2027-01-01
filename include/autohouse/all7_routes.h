#pragma once
#include "autohouse/domain.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <tuple>

namespace autohouse {
inline int seven_mask(const Cat& c){
    int mask=0;
    for(int i=0;i<7;++i){
        if(!c.base_stats[i])return -1;
        if(*c.base_stats[i]==7)mask|=1<<i;
    }
    return mask;
}
struct SevenSource {std::string id;int mask,sex,age;bool fit;bool fresh=true,low=false;};
inline std::set<std::string> low_seven_ids(const House& h){
    std::set<std::string> low;
    for(const auto& entry:h.pedigree){
        const auto f=entry.native_coi?entry.native_coi:entry.own_coi;
        if(f&&*f>=0.&&*f<.125)low.insert(entry.id);
    }
    return low;
}
inline bool has_seven_founder(const House& h){
    return std::any_of(h.cats.begin(),h.cats.end(),[](const Cat& c){
        return c.alive==true&&c.managed&&!c.stray&&c.housed()&&seven_mask(c)==127;
    });
}
// Expected offspring COI is the parents' kinship. Retain a small fallback
// if every pair is related; no change to actual fertility or inheritance.
inline double outcross_weight(double k){
    return k<.125?1.-2.*k:.12*std::exp(-10.*(k-.125));
}

struct SevenLine {size_t a,b; double score;};
// The expected kinship of offspring of disjoint pairs is the mean of
// the four cross-parent kinships. Missing measurements are not zero.
template<class Kin>
std::vector<SevenLine> seven_lines(const std::vector<SevenSource>& pool,Kin kin){
    std::vector<SevenLine> main,other;
    for(size_t i=0;i<pool.size();++i)for(size_t j=0;j<i;++j){
        const auto& a=pool[i];const auto& b=pool[j];
        if(a.sex==b.sex||std::popcount(unsigned(a.mask|b.mask))<5)continue;
        const double k=kin(a.id,b.id);
        if(!(k>=0.&&k<1.))continue;
        const int donors=(a.mask==127&&a.low)+(b.mask==127&&b.low);
        const double merit=2.*std::popcount(unsigned(a.mask|b.mask))
            +1.35*std::popcount(unsigned(a.mask&b.mask))+.6*(a.fit+b.fit)-.07*(a.age+b.age)
            +donors*5.*outcross_weight(k);
        if(a.mask==127||b.mask==127)main.push_back({i,j,merit+5.*outcross_weight(k)});
        other.push_back({i,j,merit+10.*outcross_weight(k)});
    }
    if(main.empty())return {};
    for(auto* v:{&main,&other}){
        std::stable_sort(v->begin(),v->end(),[](auto a,auto b){return a.score>b.score;});
        if(v->size()>32)v->resize(32);
    }
    std::vector<SevenLine> lines{main.front()};
    double best=-1e9;
    for(auto x:main)for(auto y:other){
        if(x.a==y.a||x.a==y.b||x.b==y.a||x.b==y.b)continue;
        double cross=0.;
        bool known=true;
        for(auto i:{x.a,x.b})for(auto j:{y.a,y.b}){
            const double k=kin(pool[i].id,pool[j].id);
            if(!(k>=0.&&k<1.))known=false;
            cross+=.25*k;
        }
        if(!known)continue;
        const double value=x.score+y.score+9.*outcross_weight(cross)-8.*cross;
        if(value>best){best=value;lines={x,y};}
    }
    return lines;
}

// Two disjoint reservations, including next-day candidates. Not an authorization
// to breed or to remove any unreserved cat.
template<class Kin>
std::set<std::string> seven_reserve(const std::vector<SevenSource>& pool,Kin kin,bool wash=false,bool dual=false){
    std::set<std::string> result;
    if(wash&&dual){
        for(auto line:seven_lines(pool,kin)){
            result.insert(pool[line.a].id);result.insert(pool[line.b].id);
        }
        // Hold a small squad through maturation. Existing line members count too.
        std::vector<const SevenSource*> squad;
        for(const auto& x:pool)if(x.mask==127&&x.fit&&x.fresh)squad.push_back(&x);
        std::stable_sort(squad.begin(),squad.end(),[](auto a,auto b){
            return a->low!=b->low?a->low:a->age<b->age;
        });
        for(size_t i=0;i<std::min<size_t>(4,squad.size());++i)result.insert(squad[i]->id);
        if(!result.empty())return result;
    }
    for(int pass=0;pass<2;++pass){
        double best=-1.;
        size_t a=0,b=0;
        for(size_t i=0;i<pool.size();++i)for(size_t j=0;j<i;++j){
            const auto& x=pool[i];const auto& y=pool[j];
            if(x.sex==y.sex||result.contains(x.id)||result.contains(y.id))continue;
            const int cover=std::popcount(unsigned(x.mask|y.mask));
            if(cover<3)continue;
            const double f=kin(x.id,y.id);
            double score=cover*3.+std::popcount(unsigned(x.mask&y.mask))*1.5
                +.3*(x.fit+y.fit)-4.*f-.04*(x.age+y.age);
            if(wash){
                if(!(f>=0.&&f<1.))continue;
                // Anchor one perfect donor, then find a disjoint second line.
                if(!pass&&x.mask!=127&&y.mask!=127)continue;
                // Keep the disjoint backup close to the production objective.
                score+=(pass?2.:12.)*outcross_weight(f)+1.5*(x.fit+y.fit);
            }
            if(score>best){best=score;a=i;b=j;}
        }
        if(best<0.)break;
        result.insert(pool[a].id);result.insert(pool[b].id);
    }
    return result;
}

inline std::set<std::string> seven_reserve(const House& h,const nlohmann::json& snapshot,bool wash=false,bool dual=false){
    std::vector<SevenSource> pool;
    std::map<std::string,const nlohmann::json*> rows;
    wash=wash&&has_seven_founder(h);
    const auto low=wash&&dual?low_seven_ids(h):std::set<std::string>{};
    for(const auto& c:h.cats)if(c.managed&&c.housed()&&!c.stray&&c.alive==true&&c.age&&
        (c.breeding_eligible==true||c.kitten==true)&&c.sex_code&&*c.sex_code<2&&seven_mask(c)>=(wash?0:1))
        pool.push_back({c.id,seven_mask(c),int(*c.sex_code),*c.age,c.injured==false&&c.disorders_known&&c.disorders.empty(),!c.retired&&!c.locked,low.contains(c.id)});
    for(const auto& raw:snapshot.at("cats"))rows[raw.at("id").get<std::string>()]=&raw;
    auto lookup=[&](const auto& a,const auto& b){
        const auto& row=*rows.at(a);
        return row.contains("native_pair_kinship")?row.at("native_pair_kinship").value(b,1.):1.;
    };
    auto result=seven_reserve(pool,lookup,wash,dual);
    if(wash&&result.empty()){
        for(const auto& x:pool)if(x.mask==127)result.insert(x.id);
    }
    return result;
}

// Exact distribution of the child's max-stat mask conditional on birth.
// A future mate's availability is discounted, never assumed to be certain.
struct SevenForecast {double direct=0.,progress=0.;};
inline SevenForecast seven_forecast(int a,int b,double stim,const std::vector<std::pair<int,double>>& mates){
    if(a<0||b<0)return {};
    const double p=(1.+std::max(0.,stim*.01))/(2.+std::abs(stim*.01));
    const int shared=a&b,vary=a^b;
    const auto bits=[](int m){return std::popcount(unsigned(m));};
    double prob[8][8]{};
    const int n=bits(vary);
    for(int k=0;k<=n;++k)prob[n][k]=std::pow(p,k)*std::pow(1.-p,n-k);
    SevenForecast out;
    for(int sub=vary;;sub=(sub-1)&vary){
        const int m=shared|sub,rank=bits(m);
        double next=0.;
        for(auto [other,discount]:mates)if((m|other)==127)
            next=std::max(next,discount*std::ldexp(1.,-bits(m^other)));
        const double mass=prob[n][bits(sub)];
        if(m==127)out.direct+=mass;
        else out.progress+=mass*(std::ldexp(1.,rank-9)-1./512.+.5*next);
        if(!sub)break;
    }
    return out;
}
}
