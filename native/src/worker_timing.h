#pragma once
#include <algorithm>

// This is the configured queue estimate, NOT observation-to-effect latency.
// Do not clamp it to the model's target or use it as an engine acknowledgement.
struct WorkerTiming {
  static constexpr int trained_frames=4;
  static bool in_target(int frames){return frames>=3 && frames<=5;}
  static bool valid_rate(unsigned rate){return rate>=8 && rate<=24;}
  static unsigned effective_rate(unsigned rate){return valid_rate(rate)?rate:24u;}
  static unsigned turns(unsigned delay){return 2u+std::min(delay,2u);}
  static int estimate_frames(unsigned rate,unsigned delay) {
    const auto r=effective_rate(rate);
    return static_cast<int>((24u*turns(delay)+r-1)/r);
  }
  static int estimate_ms(unsigned rate,unsigned delay) {
    const auto r=effective_rate(rate);
    return static_cast<int>((1000u*turns(delay)+r-1)/r);
  }
};
