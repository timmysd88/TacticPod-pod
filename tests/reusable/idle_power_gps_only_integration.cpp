// GPS-only compile-time profile: reruns every PR #38 idle/charging/PMREQ/UART-recovery case without IMU sampling.
#define TACTICPOD_PROFILE_GPS_ONLY 1
#include "idle_power_integration.cpp"

// Idle, charging, USB, BLE-cache and standby paths must never power or read the IMU in this profile.
extern "C" unsigned gpsOnlyImuQuiet(){return !mockImuOn && !mockImuCtrl1Xl && !mockImuCtrl2G && !mockImuAxisReads && !mockImuOffReads;}
