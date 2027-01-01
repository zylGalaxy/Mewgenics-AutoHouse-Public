#pragma once
#include "autohouse/runtime_schedule.h"
#include <windows.h>
namespace autohouse {
// One heavy search per Windows session. Never block a game tick waiting for another process.
struct PlanningBusy:std::runtime_error{using std::runtime_error::runtime_error;};
class PlanningSlot {
    HANDLE handle=nullptr;
    int priority=THREAD_PRIORITY_NORMAL;
    unsigned previous=trial_limit;
public:
    PlanningSlot(){
        handle=CreateMutexW(nullptr,FALSE,L"Local\\AutoHouse-Planning-v1");
        if(!handle)throw std::runtime_error("Cannot open planning mutex");
        const auto result=WaitForSingleObject(handle,0);
        if(result!=WAIT_OBJECT_0&&result!=WAIT_ABANDONED){
            CloseHandle(handle);
            throw PlanningBusy("Another AutoHouse search is running. Please wait for completion.");
        }
        priority=GetThreadPriority(GetCurrentThread());
        if(priority!=THREAD_PRIORITY_ERROR_RETURN)SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        trial_limit=1;
    }
    PlanningSlot(const PlanningSlot&)=delete;
    PlanningSlot& operator=(const PlanningSlot&)=delete;
    ~PlanningSlot(){
        trial_limit=previous;
        if(priority!=THREAD_PRIORITY_ERROR_RETURN)SetThreadPriority(GetCurrentThread(),priority);
        ReleaseMutex(handle);CloseHandle(handle);
    }
};
}
