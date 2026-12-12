#pragma once

#include <stdint.h>

// Compile-time recording profile; exactly one is selected per firmware build.
//   default                      100 Hz IMU + 10 Hz GPS (existing behaviour).
//   -DTACTICPOD_PROFILE_GPS_ONLY=1   10 Hz GPS only; the IMU stays powered down.
// There is deliberately no runtime selection. The TCB3/TPX3 format is unchanged: a GPS-only
// session declares imu_hz=0 / imu_odr_hz=0 and simply contains no IMU_RAW records.
#if defined(TACTICPOD_PROFILE_GPS_ONLY) && TACTICPOD_PROFILE_GPS_ONLY
#define TACTICPOD_RECORD_IMU 0
#else
#define TACTICPOD_RECORD_IMU 1
#endif

namespace RecordingProfile {
constexpr bool kImuRecording = TACTICPOD_RECORD_IMU != 0;

// Header metadata offsets (payload bytes) of the declared IMU rate and sensor output data rate.
constexpr unsigned kMetadataImuHzOffset = 28, kMetadataImuOdrOffset = 32;

// Tcb3::metadata() (a pinned, reviewed file) declares 100 Hz / sensor ODR. A GPS-only session declares 0/0
// and carries no IMU_RAW records; every other metadata field (GPS rates, scales, clock) is unchanged.
inline void applyToMetadata(uint8_t* metadata) {
  if (kImuRecording) return;
  for (unsigned i = 0; i < 4; ++i) metadata[kMetadataImuHzOffset + i] = metadata[kMetadataImuOdrOffset + i] = 0;
}

// Main-loop service tick. With the IMU recording, each tick is the 100 Hz sample deadline. Without it the
// same deadlines still pace compressor/flash slack and the missed-deadline watchdog, so recording-integrity
// protections keep their validated timing (see docs/gps-only-recording.md).
constexpr unsigned long kIdleTickMs = 100;
constexpr unsigned long kRecordingTickMs = 10;
}  // namespace RecordingProfile
