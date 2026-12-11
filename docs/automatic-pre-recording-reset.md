# Automatic pre-recording storage reset

Reusable builds only (`tacticpod_reusable_*`). Policy: `src/storage_policy.h`; integration: `src/tcb3_session.cpp`.

> **Data loss warning.** Starting a new recording with **more than 5% of recording storage occupied permanently
> deletes (hides, then overwrites) all previous recordings.** Recordings that have not been downloaded are **not**
> protected. Coaches must download the previous match before starting another session. The pod is a single-match device.

## Policy
On a deliberate physical-button start the pod measures how much of the usable recording window is occupied:

* `used` = sectors of the current-epoch live run, `[floor, next)`; `total` = sectors in `[floor, 0xFFF000)`.
  `floor` is 0x1000 once a reset marker exists (4094 sectors on the 16 MiB part) or 0x39000 on a legacy pod without
  a marker (4038). Sector 0, the legacy protected area and the final reserved sector are excluded.
  Logically revoked (old-epoch) sectors lie outside the live run and are never counted, even though they are still
  physically programmed until lazily erased.
* Threshold constant: `StoragePolicy::AutoResetPercent = 5`. Reset if and only if
  `used * 100 > total * 5` (64-bit integer arithmetic, no rounding). `used == 0` never resets.
  16 MiB: 204 sectors (4.983%) preserves, 205 sectors (5.007%) resets.
* At or below 5%: previous recordings are preserved and the new session is appended.
* Above 5%: the existing `RECORD RESET` engine (`Tcb3::Reset`) runs once, the store is rescanned, and recording
  starts automatically; no second press. A scan that fails in a state `RECORD RESET` repairs (torn reset, partition
  full) also resets, once.
* The threshold is a pre-recording admission policy only. It never limits recording duration and never deletes
  anything while recording.

## Never resets
USB or charging, boot/restart, standby, BLE activation or transfer, a finished download, storage growing past 5% during
a recording, a rejected start (battery, ownership, BLE active, GPS busy or unverified), serial/diagnostic `TCB START`
(unchanged, non-destructive), or any other condition. All admission gates, including GPS profile verification (which
runs before the store scan) and the battery check, are evaluated before any destructive step; `beginAutoReset`
checks ownership, download, lock, BLE, battery and flash identity again. GPS is only woken by the normal accepted-start
sequence; the reset code never touches GPS.

## Failure and power loss
Reset failure or timeout (60 s backstop) -> no recording, red fault LED, `resetFailed` latch: further button starts are
refused until reboot or a manual reset, so there are no reset loops. A power cut before the revoke keeps old data; after
it the scan fails closed (epoch + sealed headers; old recordings cannot reappear) and the next press repeats the reset
once. Nothing resumes at boot. Recording format and BLE protocol are unchanged. Recording after a reset writes into
lazily erased sectors; see `docs/fast-record-reset.md` for the erase-throughput margins.

## LED
Fast green, 125 ms on / 125 ms off, **means storage is being prepared**. The normal recording LED appears only once
recording has actually started. Priority: fault > events > recording > storage prep > 1 Hz preparing > off.

## Capacity and duration
16 MiB is the only supported flash: 4094 usable sectors with a marker (3024 data bytes per sector).
Estimates use the informational worst-case rate 2994 B/s (about 68 min); this plays no part in the reset decision.
Measured evidence in `logs/` (120 s captures, 100 Hz IMU, 10 Hz RMC, 1 Hz GGA): 23 sectors/min (46 sectors in 120 s)
for the current compressed format and 30 sectors/min for older one-block-per-sector captures. That extrapolates to about
178 min and 136 min for an empty pod. **About 120 minutes is plausible but not verified**: no long session has been
recorded, the evidence is two-minute captures, and real football motion and GPS data may compress worse.
Do not treat 120 minutes as guaranteed.

## Diagnostics: `STORAGE STATUS`
Read-only (scans when idle). `utilisation_bp` is hundredths of a percent (732 = 7.32%); `auto_reset_next=1` means the
next accepted button start would reset. `est_remaining_s` and `empty_pod_s` use the worst-case rate (informational).
```
STORAGE source=scan sector_bytes=4096 total_sectors=4094 used_sectors=300 free_sectors=3794 total_bytes=16769024 used_bytes=1228800 free_bytes=15540224 est_remaining_s=3831 empty_pod_s=4134 utilisation_bp=732 auto_reset_pct=5 auto_reset_next=1 auto_resets=0 auto_reset_failures=0 manual_resets=0 manual_reset_failures=0 prep_failures=0 last_reset=none last_reason=none last_result=none last_reset_ms=0 counters=ram_only
```
Counters are RAM-only and reset at reboot. The 60-minute fields (`target_s`, `required_sectors`, `fits_target`) were
removed. `STORAGE STATUS` is introduced by this PR (unreleased), so no released tool consumes them; TacticPod Lab was
not changed.

## Reset duration
Simulated (not hardware measured): about 1.2-1.4 s including the rescan. Hardware estimate 1-5 s.

## Unverified on hardware
Real erase timing, LED visibility, power-cut physics, BLE and GPS interplay, long-session capacity.

## Tests
`tests/reusable/auto_reset_tests.py` (Unicorn simulation; `AUTO_FAST=1` shortens the power-cut sweep).
