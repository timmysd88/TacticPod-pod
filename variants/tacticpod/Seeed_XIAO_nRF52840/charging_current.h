#pragma once

inline void configureChargingCurrent() {
#if TACTICPOD_EXPERIMENTAL_CHARGE_100MA
  digitalWrite(PIN_CHARGING_CURRENT, LOW);
  pinMode(PIN_CHARGING_CURRENT, OUTPUT);
#else
  pinMode(PIN_CHARGING_CURRENT, INPUT);
#endif
}
