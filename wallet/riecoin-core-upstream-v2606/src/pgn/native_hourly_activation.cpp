#include <pgn/native_hourly_activation.h>
namespace pgn::core {
std::optional<NativeHourlyMeritActivation> ConfiguredNativeHourlyMerit(const uint256& chain) {
    static const auto epoch3=*uint256::FromHex("710b38654faa9f45a759ef589e818839dcc775ceebe16f7830a306ed6f8fd314");
    if(chain==epoch3)return NativeHourlyMeritActivation{epoch3,1794614400};
    // Activate the Gold hourly policy at the scheduled median chain time.
    static const auto gold=*uint256::FromHex("2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b");
    if(chain==gold)return NativeHourlyMeritActivation{gold,1796241600};
    return std::nullopt;
}
}
