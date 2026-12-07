#pragma once

#include "charging_current_config.h"

namespace TacticPodCharging {
#if TACTICPOD_CHARGE_CURRENT_NOMINAL_MA == 50
inline void configure() {
  pinMode(PIN_CHARGING_CURRENT, INPUT);
}
#else
inline void configure() {
  digitalWrite(PIN_CHARGING_CURRENT, LOW);
  pinMode(PIN_CHARGING_CURRENT, OUTPUT);
}
#endif
}
