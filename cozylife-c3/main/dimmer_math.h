#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace dimmer {
constexpr uint32_t kMaxDuty=8191; // 13-bit PWM
// Matter level 1-254 to duty with a perceptual (square) curve. "On" is never fully dark.
inline uint32_t duty(uint8_t level,bool on){
    if(!on) return 0;
    const float l=std::min<uint8_t>(level,254)/254.f;
    return std::max<uint32_t>(1,static_cast<uint32_t>(std::lround(l*l*kMaxDuty)));
}
}
