#pragma once
#include <stdint.h>

// Pre-recording storage policy for reusable builds. Pure arithmetic, no hardware access.
// A deliberate button start needs room for TargetSessionSeconds; otherwise the existing
// RECORD RESET runs once, then recording starts. See docs/automatic-pre-recording-reset.md.
namespace StoragePolicy {
constexpr uint32_t SectorBytes = 4096;
constexpr uint32_t DataBytesPerSector = 14 * 216;      // pages 1-14, 216 B fragments; page 0 header, page 15 footer
// Conservative record rate: 104 Hz IMU x 24 B + 10 Hz RMC x 44 B + 1 Hz GGA x 40 B, plus 36 B frame per 2 s block.
constexpr uint32_t WorstBytesPerSecond = (104 * 24 + 10 * 44 + 40) + 18;
constexpr uint32_t TargetSessionSeconds = 3600;        // 60 minutes
constexpr uint32_t FinalisationSectors = 1;
constexpr uint32_t ResetTimeoutMs = 60000;

static_assert(WorstBytesPerSecond == 2994, "record rate model changed");
static_assert(TargetSessionSeconds >= 60, "target session must be at least a minute");

constexpr uint32_t sectorsFor(uint32_t seconds) {
  return uint32_t((uint64_t(seconds) * WorstBytesPerSecond + DataBytesPerSector - 1) / DataBytesPerSector) + FinalisationSectors;
}
constexpr uint32_t secondsFor(uint32_t sectors) {
  return sectors <= FinalisationSectors ? 0 : uint32_t(uint64_t(sectors - FinalisationSectors) * DataBytesPerSector / WorstBytesPerSecond);
}
constexpr uint32_t RequiredSectors = sectorsFor(TargetSessionSeconds);

struct Capacity {
  uint32_t totalSectors, usedSectors, freeSectors;
};
// floor = first writable address, next = next free address, end = end of the recording window.
constexpr Capacity capacity(uint32_t floor, uint32_t next, uint32_t end) {
  return end <= floor ? Capacity{0, 0, 0}
       : Capacity{(end - floor) / SectorBytes,
                  next <= floor ? 0 : (next >= end ? (end - floor) / SectorBytes : (next - floor) / SectorBytes),
                  next >= end ? 0 : (next <= floor ? (end - floor) / SectorBytes : (end - next) / SectorBytes)};
}

enum class Action : uint8_t { Start, Reset };
// recoverable: the scan failed in a state RECORD RESET repairs (full partition or torn reset).
// resetFloor: first writable address after a reset. Returns Reset only when a reset can help.
constexpr Action decide(uint32_t floor, uint32_t next, uint32_t end, uint32_t resetFloor, bool recoverable,
                        uint32_t targetSeconds = TargetSessionSeconds) {
  return recoverable ? Action::Reset
       : (capacity(floor, next, end).usedSectors == 0) ? Action::Start  // empty pod: a reset cannot add space
       : (capacity(floor, next, end).freeSectors >= sectorsFor(targetSeconds)) ? Action::Start
       // Target above an empty pod's capacity: reset only when it frees more than is free now, so it never repeats.
       : (capacity(resetFloor, resetFloor, end).freeSectors > capacity(floor, next, end).freeSectors) ? Action::Reset
       : Action::Start;
}
}  // namespace StoragePolicy
