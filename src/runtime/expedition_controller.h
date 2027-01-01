#pragma once
#include "autohouse/daily_plan.h"
#include <functional>
#include <future>
#include <filesystem>

namespace autohouse {
// Explicitly enabled third-slot test mode. No persistent entity pointers.
class PoolController {
    using Json=nlohmann::json;
    DailyPlanConfig config;
    Json options,preview,baseline,journal,status;
    std::future<Json> worker;
    std::filesystem::path output;
    unsigned long long next_step=0,next_poll=0,preview_id=0;
    unsigned long long hide_after=0;
    void* notice=nullptr;
    bool pressed=false;
    bool preview_only=false,box_enabled=false,strip=false;
    std::string running,awaiting;
    void publish(std::string phase,const std::string& error="");
public:
    bool right_strip() const noexcept {return strip;}
    bool box_transfers() const noexcept {return box_enabled;}
    bool read_only() const noexcept {return preview_only;}
    const Json& panel_status() const noexcept {return status;}
    PoolController(const Json& input,const Catalog& catalog,std::filesystem::path path);
    void tick(std::uintptr_t base,std::uintptr_t house,const Catalog& catalog,
        const std::function<Json()>& capture,const std::function<void()>& mark_write,Json& verified_readback);
};
}
