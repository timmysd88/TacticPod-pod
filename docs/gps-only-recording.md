# GPS-only recording profile

TacticPod can be built with a **compile-time** recording profile that records GPS only. The IMU hardware, driver,
sensor configuration, factory diagnostics and the 100 Hz recording path are all still compiled in; the profile only
changes what the production loop does with them. There is no runtime profile selection.

| | 100 Hz research profile | GPS-only production profile |
|---|---|---|
| Selected by | `tacticpod_reusable_ble` or `tacticpod_reusable_usb` | `-DTACTICPOD_PROFILE_GPS_ONLY=1` (`*_gps_only` environments) |
| GPS | 10 Hz RMC, 1 Hz GGA | unchanged |
| IMU sampling / recording | 104 Hz ODR, 100 Hz recorded | none; no `IMU_RAW` records are produced |
| IMU power | running while recording/observing | probed once at boot, then CTRL1_XL = CTRL2_G = 0 (power-down) |
| TCB3/TPX3 header | `imu_hz = 100`, `imu_odr_hz = 104` | `imu_hz = 0`, `imu_odr_hz = 0` |
| Format version | 3.2.0 | 3.2.0 (no change) |

## Building and uploading

On `main`, `pio run` selects `tacticpod_reusable_ble_gps_only`: 10 Hz RMC / 1 Hz GGA,
no IMU samples, zero IMU rate metadata, and the accelerometer and gyroscope powered down.
Bluetooth, USB download, factory diagnostics and GPS charging/UART recovery are retained.
The TCB3/TPX3 format remains compatible with existing and historical recordings.

On `research/imu-100hz`, `pio run` selects `tacticpod_reusable_ble`: the existing
100 Hz IMU recording profile with 10 Hz GPS and the same recovery and integrity protections.
The original environment names remain available explicitly on both branches.

PowerShell commands:

```powershell
git switch main
pio run                                      # production BLE, GPS only
pio run -e tacticpod_reusable_ble_gps_only -t upload

git switch research/imu-100hz
pio run                                      # research BLE, 100 Hz IMU
pio run -e tacticpod_reusable_ble -t upload

pio run -e tacticpod_reusable_usb_gps_only   # explicit GPS-only USB
pio run -e tacticpod_reusable_usb            # explicit 100 Hz IMU USB
pio run -e tacticpod_reusable_ble_50ma_gps_only  # GPS-only 50 mA fallback
pio run -e tacticpod_reusable_ble_50ma       # 100 Hz IMU 50 mA fallback
```

Upload commands flash a connected device; use only when explicitly authorised.
Use a clean worktree for release builds: factory firmware diagnostics report the
commit, dirty status and actual PlatformIO environment.

## Production artifacts and rollback

The GitHub firmware workflow builds both profiles. Only a successful manual run
on `main` uploads `tacticpod-firmware-<sha>` as a production artifact; PR and
other branch runs upload a separately named validation artifact. The existing
`tacticpod_reusable_usb-*`, `tacticpod_reusable_ble-*` and
`tacticpod_reusable_ble_50ma-*` filenames in the production artifact contain the
corresponding GPS-only builds, including DFU ZIPs. The workflow does not publish
GitHub releases or select a latest release. Do not manually publish research
builds as production releases.

The annotated tag `backup/pre-gps-only-2026-12-12` preserves original production
commit `424654806173aa3461ab38785b678ff82e8fb028`. To build or upload that
firmware without rewriting history, use a clean worktree:

```powershell
git fetch origin tag backup/pre-gps-only-2026-12-12
git switch --detach backup/pre-gps-only-2026-12-12
pio run -e tacticpod_reusable_ble
pio run -e tacticpod_reusable_ble -t upload
```

## Synchronising research from main

Commit or otherwise preserve local work first. Merge `main` into the research
branch without rebasing or force pushing, resolve conflicts, and verify that the
research default remains `tacticpod_reusable_ble` before building:

```powershell
git switch research/imu-100hz
git fetch origin
git merge origin/main
pio project config
pio run
```

If a merge changes `default_envs`, restore the research value before committing.
Do not merge that research-specific default into production.

## Design

* `src/recording_profile.h` is the only place that interprets the macro (`RecordingProfile::kImuRecording`).
* **Scheduling.** The main loop keeps its existing service tick (10 ms while recording or capturing, 100 ms idle), the
  compressor/session slack servicing and the missed-deadline watchdog (a pass of two ticks or more stops the session with
  the `Deadline` reason and records the miss count in the footer). Only the IMU acquisition that used to follow the tick is
  skipped. `GpsReceiver::update()` is unchanged and still runs first on every pass. The 10 ms tick was kept because
  the UART RX buffer, not the IMU, is the real latency constraint; relaxing it is a separate, bench-validated change.
* **START gating.** TCB START no longer requires a working IMU in this profile (`Tcb3Session::begin(recordingSensorsReady())`).
  The legacy V1 CSV `RECORD START` is refused ("GPS-only firmware has no IMU recording") because it cannot exist without
  IMU samples; no samples are ever fabricated. `RECORD READ`/export of stored legacy data still works.
* **Metadata.** `RecordingProfile::applyToMetadata()` overrides `imu_hz` and `imu_odr_hz` after `Tcb3::metadata()`.
  `tcb3_store.cpp`/`.h` are pinned by `standby_tests.py` and are intentionally untouched. All other metadata (GPS rates,
  scales, clock) is unchanged.
* **IMU power.** Boot calls `beginImu()` (it also initialises I2C and clears an IMU left running by an MCU warm reset),
  then powers both sensors down. Standby uses the same power-down; wake does not re-initialise the IMU in this profile.
  `FACTORY DIAG` temporarily initialises the IMU, reports PASS/FAIL accurately and powers it down again. An IMU failure
  does not block GPS-only recording. `IMU ON/OFF` console commands report that the IMU is unavailable.
* **Movement/short-recording rejection.** The firmware has no IMU-based movement detection or insignificant-recording
  rejection in either profile, so there is nothing to replace; recordings are never discarded by the profile.

## Tests

| Command | Covers |
|---|---|
| `python tests/tcb3/gps_only_tests.py` | metadata, zero IMU records, START gating, deadline watchdog, IMU failure, factory diagnostic wake/power-down, legacy refusal, short recording, default profile unchanged, environment selection |
| `TACTICPOD_IDLE_POWER_HARNESS=idle_power_gps_only_integration python tests/reusable/idle_power_tests.py` | every PR #38 charging/PMREQ/MON-VER/UART-recovery/USB/standby case under the GPS-only loop, plus an "IMU never powered or read" assertion after each case |
| `TACTICPOD_INTEGRATION_HARNESS=integration_gps_only python tests/reusable/integration_tests.py` | power interruption and append recovery, multiple sessions, capacity exhaustion, low battery, button until-stop, USB and BLE export decode |
| `python tests/reusable/gps_only_sustained_tests.py` | 90-minute emulated match, decoded in full by `tools/tcb3_decode.py` |
| `python tests/reusable/gps_only_tests.py` | all of the above (also part of `run_all_tests.py`) |

## Measured results (host emulation)

* 90-minute emulated GPS-only recording: 54,000 RMC + 5,400 GGA, 0 IMU records, 0 lost, 0 missed deadlines, footer clean,
  770,048 flash bytes (8.4 KiB/min, synthetic GPS); max block commit 174 ms; max service 544 us; decoded in full by
  `tools/tcb3_decode.py`.
* Earlier audit on a real 120 s TPX3 fixture: 130,348 B at 100 Hz vs 16,800 B GPS-only (about 12.9 %, not 25 %).
  Estimates only: 90 minutes is roughly 0.75 MB GPS-only vs roughly 5.8 MB at 100 Hz, i.e. about 21 vs 2.7 matches per 16 MB (66 matches per 64 MB GPS-only).
* A firmware export containing three legacy 100 Hz sessions and three GPS-only sessions decodes identically with the pod reference decoder and the unmodified TacticPod-app and TacticPod-lab decoders.
* Host-emulated test ELF `.text` shrinks about 1.3 % (339,389 to 334,909 B); this is relative and not a production binary size.

## Limitations

* Host emulation only. No device was flashed and no battery or power measurement was taken; **no battery saving is claimed**.
* Compile-time only: switching profiles requires a firmware update.
* `tests/compact/test_resources.py` gates the historical default ELF, not the BLE ELF.
  BLE link layout and GATT checks require complete PlatformIO builds.
* Apps and Lab that assume an IMU stream must handle `imu_hz = 0` (see the audit: GPS metrics are unaffected; IMU metrics must be
  hidden as unavailable rather than shown as zero).
