# Automatic pre-recording storage reset

Reusable builds only (`tacticpod_reusable_*`). Policy: `src/storage_policy.h`; integration: `src/tcb3_session.cpp`.

## Policy
On a deliberate physical-button start the session checks free recording space against a named target,
`StoragePolicy::TargetSessionSeconds = 3600` (60 min).

* Conservative worst-case rate: 104 Hz x 24 B IMU + 10 Hz x 44 B GPS + overhead = 2994 B/s; 3024 data bytes per 4 KiB sector.
* Required free space: 3566 sectors (60 min + 1 finalisation sector).
* Capacity (16 MiB, the only supported flash): 4094 sectors with a reset marker (about 68 min worst case, ~4134 s),
  4038 without. 90 min is **not** guaranteed for incompressible data; typical compressed data records longer.
* Free >= required: start normally, recordings preserved. Empty pod (nothing used): start, never reset.
* Otherwise reset only if the reset frees more than is free now (no repeated or impossible resets if the target
  exceeds hardware capacity). A scan that is repairable by `RECORD RESET` (repeat-reset / partition full) also resets.
* Reset runs once per accepted start (`autoResetUsed`), via the existing `Tcb3::Reset` engine, polled by
  `Tcb3Session::update`; it needs no serial connection. A rescan follows, then recording starts with no second press.

## Never resets
USB/charging, boot, standby, BLE activation or transfer, downloads, active recording, rejected starts
(battery, ownership, GPS UART scan, BLE active), serial/diagnostic `TCB START` (unchanged, non-destructive),
or any capacity threshold alone. Resetting is gated by ownership/dump/lock/BLE/battery checks again in `beginAutoReset`.

## Failure and power loss
Reset failure or timeout (60 s backstop) -> no recording, red fault LED, `resetFailed` latch: further button starts are
refused until reboot or a manual reset, so there are no reset loops. Power cut at any stage: a cut before revoke keeps
old data; after revoke the scan fails closed (epoch + sealed headers; old recordings cannot reappear) and the next press
repeats the reset once. Nothing resumes at boot. Recording format and BLE protocol are unchanged.

## LED
Fast green, 125 ms on / 125 ms off, while preparing storage. Priority: fault > events > recording > storage prep >
1 Hz preparing > off. Normal recording LED appears only once recording has started.

## Diagnostics: `STORAGE STATUS`
Read-only (scans when idle). Example:
```
STORAGE source=scan sector_bytes=4096 total_sectors=4094 used_sectors=300 free_sectors=3794 total_bytes=16769024 used_bytes=1228800 free_bytes=15540224 est_remaining_s=3831 empty_pod_s=4134 target_s=3600 required_sectors=3566 fits_target=1 auto_resets=0 auto_reset_failures=0 manual_resets=0 manual_reset_failures=0 prep_failures=0 last_reset=none last_reason=none last_result=none last_reset_ms=0 counters=ram_only
```
Counters (auto/manual resets, failures, last reason/result/duration) are RAM-only and reset at reboot.

## Reset duration
Simulated (not hardware measured): about 1.2-1.4 s including the rescan. Hardware estimate 1-5 s (per-op limits:
revoke 1 s, erase 3 s, marker 1 s).

## Unverified on hardware
Real erase timing, LED visibility, power-cut physics, BLE and GPS interplay.

## Tests
`tests/reusable/auto_reset_tests.py` (Unicorn simulation; `AUTO_FAST=1` shortens the power-cut sweep).
