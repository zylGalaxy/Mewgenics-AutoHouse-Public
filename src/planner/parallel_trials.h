#pragma once
#include "autohouse/runtime_schedule.h"
#include <algorithm>
#include <future>
#include <thread>
#include <vector>

namespace autohouse::night {
// Independent trials own disjoint slots. Join before reducing in sample order.
// A worker failure propagates after the remaining tasks release their references.
template<class Function>
void parallel_trials(unsigned count,unsigned limit,const Function& trial) {
    const unsigned workers=std::min({count,limit,trial_limit,std::max(1u,std::thread::hardware_concurrency())});
    if(!workers)return;
    const auto run=[&](unsigned start) {
        for(unsigned i=start;i<count;i+=workers)trial(i);
    };
    std::vector<std::future<void>> jobs;
    for(unsigned i=1;i<workers;++i)jobs.push_back(std::async(std::launch::async,run,i));
    run(0);
    for(auto& job:jobs)job.get();
}
}
