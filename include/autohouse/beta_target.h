#pragma once
#include <string_view>

namespace autohouse {
inline constexpr std::string_view beta_build_27136843 = "27136843";
inline constexpr std::string_view beta_build_27215874 = "27215874";

inline constexpr std::string_view beta_build_27388741 = "27388741";

inline constexpr std::string_view beta_build_27561992 = "27561992";

constexpr bool uses_two_pass_selection(std::string_view build) noexcept {
    return build == beta_build_27215874 || build == beta_build_27388741;
}

constexpr std::string_view beta_executable_sha256(std::string_view build) noexcept {
    if (build == beta_build_27136843)
        return "64579ad5c1c8759867edeff7bbfc7b482245db71260917c05c938e88fe3cc8b0";
    if (build == beta_build_27215874)
        return "2817c169ed2ff2e35a87a2ad010d45b0a163fe1bedf3a6b0bb9f4eadb6fef2c5";
    if (build == beta_build_27388741)
        return "f6cb94028a1c77fc29d48a0c6a1f5e1fd05dd810638913399e52b387c4f115b9";
    if (build == beta_build_27561992)
        return "75fd129bd50cb7fc056530032f8846166795baed48b3a0a745fc3e1ddb230428";
    return {};
}
}
