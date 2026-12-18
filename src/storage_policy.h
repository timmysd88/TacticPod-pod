#pragma once
#include <stdint.h>

// Pre-recording storage policy for reusable builds. Pure arithmetic, no hardware access.
// A deliberate button start with more than AutoResetPercent of the recording window occupied runs the existing
// RECORD RESET once, then recording starts. See docs/automatic-pre-recording-reset.md.
namespace StoragePolicy {
constexpr uint32_t SectorBytes = 4096;
constexpr uint32_t DataBytesPerSector = 14 * 216;      // pages 1-14, 216 B fragments; page 0 header, page 15 footer
// Informational worst-case record rate: 104 Hz IMU x 24 B + 10 Hz RMC x 44 B + 1 Hz GGA x 40 B, plus 36 B frame per 2 s block.
// Used for STORAGE STATUS estimates only; it plays no part in the reset decision.
constexpr uint32_t WorstBytesPerSecond = (104 * 24 + 10 * 44 + 40) + 18;
constexpr uint32_t AutoResetPercent = 50;               // reset when occupied > 50% of usable recording sectors
constexpr uint32_t FinalisationSectors = 1;
constexpr uint32_t ResetTimeoutMs = 60000;

static_assert(WorstBytesPerSecond == 2994, "record rate model changed");
static_assert(AutoResetPercent > 0 && AutoResetPercent < 100, "threshold must be a percentage");

constexpr uint32_t secondsFor(uint32_t sectors) {
  return sectors <= FinalisationSectors ? 0 : uint32_t(uint64_t(sectors - FinalisationSectors) * DataBytesPerSector / WorstBytesPerSecond);
}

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

// Exact integer test: used/total > AutoResetPercent/100  <=>  used*100 > total*AutoResetPercent (no rounding).
constexpr bool overThreshold(uint32_t used, uint32_t total) {
  return uint64_t(used) * 100 > uint64_t(total) * AutoResetPercent;
}
// Utilisation in hundredths of a percent (rounded down) for display only.
constexpr uint32_t utilisationBasisPoints(uint32_t used, uint32_t total) {
  return total == 0 ? 0 : uint32_t(uint64_t(used) * 10000 / total);
}

enum class Action : uint8_t { Start, Reset };
// recoverable: the scan failed in a state RECORD RESET repairs (full partition or torn reset).
// Only live current-epoch sectors count as used; revoked/stale sectors are outside [floor, next).
constexpr Action decide(uint32_t floor, uint32_t next, uint32_t end, bool recoverable) {
  return recoverable ? Action::Reset
       : (capacity(floor, next, end).usedSectors == 0) ? Action::Start  // empty pod: a reset cannot add space
       : overThreshold(capacity(floor, next, end).usedSectors, capacity(floor, next, end).totalSectors) ? Action::Reset
       : Action::Start;
}
}  // namespace StoragePolicy
