# USB idle GPS power policy

Base: merged main `5589217` (firmware PRs #27 and #28). Applies only to
`tacticpod_reusable_usb` and `tacticpod_reusable_ble`; engineering/test profiles
retain their existing GPS startup behaviour. No pod has been flashed.

## Root cause and trace

The demonstrated firmware wake path was:

1. `BatteryRuntime::usbPresent()` reads the nRF52840 VBUS detector (independent
   of CDC/DTR). `Standby::Policy::update()` exits standby on VBUS **or** open CDC.
2. `updateFieldControls()` called `leaveStandby()`, which unconditionally called
   `GpsReceiver::resume()` alongside flash, IMU and monotonic-clock resume.
3. GPS resume initialized Serial1 and started `GpsPower::Controller::beginWake()`.
   Its Edge state restarts UART and sends a sacrificial `FF` wake burst. This
   deliberately drives an edge on GPS RX, the enabled PMREQ wake source.
4. MON-VER, RAM baud verification and the existing complete recording-profile
   audit/reconfiguration followed. PR #27 admitted downloads during this work;
   it did not prevent the wake.

Boot had a second route: `setup()` always called `GpsReceiver::begin()`, which
initialized Serial1 and scheduled startup. After 1.5 seconds without valid NMEA,
the MCU-only-reset recovery path explicitly sent the same wake burst.

Other paths inspected:

| Path | Finding |
| --- | --- |
| USB CDC initialization/enumeration | `Serial.begin()` is separate from Serial1; no direct GPS command. |
| Flash initialization/discovery | Setup releases flash from deep power-down; recorder/cache discovery is read-only and has no GPS resume call. |
| DEVICE INFO | Reads MCU factory identity; no UART1 activity. |
| FACTORY DIAG / DIAG / DIAG ID | GPS factory evidence is cached; other probes access flash/MCU/IMU, not GPS UART. |
| Download admission/completion | TCB READ uses flash and existing export-conflict guards; neither starts GPS. |
| Deliberate recording | Button/system wake and `prepareRecording()` must explicitly resume GPS before fresh verification. |
| Periodic tasks | PR #27 already excludes periodic RAM audits on VBUS/open CDC. Suspended GPS service must not enter startup/recovery/audits. |
| Bluetooth | Entry deliberately suspends GPS; LIST/GET do not wake it. BLE exit resets the MCU, so the off-USB boot-recovery route also applies there. That existing behaviour is retained. |
| USB-induced hardware reset/power change | Cannot be established from code/emulation. Must measure MCU reset, receiver supply and GPS RX on real hardware. |

Thus a firmware-generated UART wake is proven in the model; it is not proof
that firmware is the *only* electrical cause on the physical pod.

Shutdown also had a potential unintended edge: UART released the pin before
the GPIO output latch was written HIGH. The installed `pinMode(OUTPUT)` sets
direction without preloading that latch. The fix preloads HIGH while UART still
owns TX, before `Serial1.end()` and output parking. The host pin model detects a
LOW latch at UART release/output enable; it does not measure the physical wire.

## Intended behaviour

USB wakes the system resources needed for communication, not GPS. An already
sleeping GPS stays suspended throughout idle USB connection, cached status
commands and downloads. An awake, identified GPS is suspended once its existing
owners and startup/diagnostic work become idle. Recording and preparation owners
are never suspended. USB removal permits the existing system standby policy;
it neither starts recording nor resumes GPS.

Deliberate recording from USB idle or battery standby retains the existing
bounded UART recovery and full fresh RAM-profile verification before any
capture/allocation/programming. Targets remain 38400 baud, 10 Hz RMC, 1 Hz GGA
and 100 Hz IMU; recording formats, CRCs, storage and battery gates are unchanged.
Starting from a sleeping GPS necessarily includes recovery/preparation time
which PR #27 previously paid automatically upon USB insertion.

GPS ON/OFF/STATUS are cached observers and do not wake the receiver. Explicit
RAW/RATE/SCAN/CONFIG/10HZ TEST/RESTORE requests from suspension are queued as
bounded foreground work until UART wake/baud verification completes, then run
their original diagnostic (without a preliminary full profile configuration).
A queued request is a manual export conflict and recording preparation is
refused until it drains. A failed wake reports an explicit diagnostic refusal.
RESTORE without a retained snapshot still refuses normally. Isolated UART
loopback initializes only the UART and sends only its original test pattern,
not a GPS wake burst or configuration. GPS factory freshness is false while
suspended; cached bytes are not presented as current reception.

### USB cold boot: user-approved fail-closed policy

With VBUS already present, leave Serial1 uninitialized and park TX HIGH. Do not
send identification, configuration, PMREQ or a wake pulse. Mark the receiver
state as **deferred / unmeasured**, not as confirmed sleep. Disconnecting USB
does not initiate GPS. A deliberate recording/GPS UART diagnostic may wake it.

This preserves a receiver left asleep by an MCU reset. A genuinely power-cycled
MAX-M10S/breakout may autonomously boot into navigation; firmware cannot guarantee
physical sleep in that case without identifying/communicating with it or
qualified power-control hardware. The user chose deferral rather than a new
identify-and-shutdown procedure. No blind PMREQ is sent to unknown firmware.

## Hardware acceptance (requires approval to flash)

Use the same pod, app build (including app PR #58), cable, stored recordings and
host as the merged-main baseline. Do not erase/reset production recordings.
Include both qualified XTX and Winbond flash where hardware is available.

1. Instrument GPS VCC/V_IO current, GPS RX/TX with a high-impedance logic probe,
   MCU reset indication and receiver supply voltage. Do not attach a UART
   transmitter or issue GPS commands during sleep measurements. The GPS LED is
   not evidence of lowest-power operation. Account for breakout LEDs/regulators,
   antenna circuitry and charging current separately.
2. Enter battery standby; establish baseline sleep current. Insert USB with CDC
   closed, then open it. Require no GPS RX wake burst, no renewed NMEA and no GPS
   current increase attributable to receiver wake. Repeat cable/CDC cycles.
3. Connect during awake idle. After existing work drains, observe the single
   supported PMREQ and stable GPS sleep. Verify charging continues.
4. Reset only the MCU while GPS is asleep and USB is connected: no UART1 startup
   or wake burst. Also test complete power removal/reapplication with USB; record
   autonomous GPS power-on separately as the documented hardware limitation.
5. Exercise DEVICE INFO, menu, BAT STATUS, TCB/RECORD STATUS, GPS STATUS/ON/OFF,
   FACTORY DIAG, DIAG ID and repeated/interrupted/replugged downloads. GPS must
   remain suspended; CRC-validate the decoded exports and compare historical
   session bytes with baseline. Do not issue GPS UART diagnostics in this step.
6. Compare insertion-to-enumeration, DEVICE INFO and first TCB READ admission
   distributions with merged main (including worst-case and repeated cycles).
   Emulator admission is gated at <=50 ms; it is not an electrical timing claim.
   Compare real end-to-end download throughput with the same session set.
7. Insert/remove USB during an active recording and preparation. Require no PMREQ
   or GPS shutdown, unchanged sampling cadence, clean finalization and valid CRC.
8. Disconnect after download, deliberately start using both the physical hold
   and TCB START, then record/stop/download. Verify fresh RAM readback precedes
   capture, baud/cadence and button/LED behaviour. No auto-start on unplug.
9. Exercise explicit GPS UART diagnostics and missing/unsupported receiver
   failures; diagnostics must remain available and failed preparation must not
   allocate/write recordings. Test isolated UART loopback only with GPS wires
   disconnected as required by the existing command.
10. Verify BLE double-tap/connect/LIST/GET/cancel/disconnect and subsequent button
    recording, battery low-voltage protections, reset-to-bootloader and DFU.

Existing limitation: installed `Serial1.end()` waits without a timeout for RXTO
and TXSTOPPED. PMREQ transmission uses the existing 20 ms completion guard, but
driver shutdown itself is not bounded. No BSP/driver hack or limit relaxation is
introduced. Qualify real shutdown and the TX parking transition electrically.

## Validation results

Merged-main baseline: **48/48 suites passed**, and all six environments built.
Final feature validation: **48/48 suites passed**, and all six environments
built. The GPS power suite passes **67 cases**, including **32 new USB cases**
across XTX and Winbond; one new deferred-USB/BLE integration case also passes.

Validation commands (host emulation/build only, no device ports or upload):

```powershell
$env:PYTHONPATH = Join-Path $PWD '.pio-core\test-python'
python tests\reusable\run_all_tests.py
pio run -e seeed_xiao_nrf52840_sense -e tcb3_first_write -e tcb3_append_30s -e tcb3_movement_120s -e tacticpod_reusable_usb -e tacticpod_reusable_ble
git --no-pager diff --check
```

Baseline logs are preserved in the session workspace; final runner evidence is
in ignored `.pio/reusable-regression-logs/`. No limits, tests or interlocks were
relaxed to make these results pass.

The focused tests already verify:

- Idle awake USB connection, standby connection, MCU-only USB reset, truly
  cold/unknown receiver deferral, repeated cable cycles and cached commands.
- No UART begin/end/writes or wake bursts during suspended commands/downloads;
  no LOW GPIO latch at TX release/parking.
- USB insertion during active recording and preparation: no GPS suspend,
  no missed IMU deadlines/rejected records, four CRC-valid sessions after export,
  historical prefix preserved and exported bytes identical to flash.
- Physical-button start after unplug and console TCB START from deferred USB
  boot, with fresh profile verification before capture.
- All explicit UART diagnostics, isolated loopback, normal missing-snapshot
  RESTORE refusal, and explicit queued-diagnostic failure for a missing receiver.
- BLE entry/LIST/GET/exit after deferred USB boot, with a CRC-valid download and
  no GPS initialization/wake. The existing BLE lifecycle suite also passes.

Reintroducing the old automatic standby wake and boot initialization makes the
new standby and USB-boot tests fail (negative controls). Test instrumentation
only observes mock state/counters; it does not send extra UART traffic.

### Comparison with merged PR #27 / #28 baseline

| Measurement (same ARM harness and three-session fixture) | Baseline | Feature |
| --- | ---: | ---: |
| First TCB READ admission after standby USB connect | 0 ms | 0 ms |
| GPS UART wake/audit on standby USB connect | Yes | None |
| Awake-idle fixture export admission | 0 ms | 0 ms |
| Awake-idle fixture export duration | 3230 ms | 3230 ms |
| Export bytes | 255424 | 255424 |
| Export FNV checksum | `d1c8a45d` | `d1c8a45d` |

The compared export SHA-256 is identical:
`03c489ffd50a17fb190b7c9d1603ec96c983b67e61136d80a2d7d18ac3eaf3a9`.
Standby admission remains gated at <=50 ms on both qualified flash models.
No transport, SPI clock, discovery algorithm or framing/CRC change is made.
These are emulator timings with the existing wire-cost model, not measured USB
enumeration latency or real throughput. Physical parity is still required.

| Environment | RAM baseline -> feature (bytes) | Flash baseline -> feature (bytes) |
| --- | ---: | ---: |
| seeed_xiao_nrf52840_sense | 118832 -> 118832 | 181672 -> 181720 |
| tcb3_first_write | 121444 -> 121444 | 212944 -> 212992 |
| tcb3_append_30s | 121444 -> 121444 | 214832 -> 214880 |
| tcb3_movement_120s | 121444 -> 121444 | 214864 -> 214912 |
| tacticpod_reusable_usb | 123308 -> 123316 | 240000 -> 245200 |
| tacticpod_reusable_ble | 147904 -> 147912 | 356820 -> 362116 |

RAM is `.data+.bss`; flash is the PlatformIO application size. All six feature
builds pass. Default RAM remains below the unchanged 119000-byte gate; PR #28's
packed GPS diagnostic records are untouched. Build identity still reports a
dirty tree because the preserved local manufacturing CSV is untracked.

### Changed files/functions

| File | Changes |
| --- | --- |
| `src/main.cpp` | `leaveStandby(now, wakeGps)` separates peripheral wake; `updateFieldControls()` resumes GPS only for deliberate button start and safely suspends idle GPS on VBUS after owners drain. |
| `src/gps_receiver.cpp` | `begin()` defers USB boot; `suspend()` preloads TX HIGH and accepts successful verified UART recovery as supported identity; `prepareRecording()` resumes suspended GPS; `update()` serves cached output/queued diagnostics; `handleCommand()`, `busy()` and `exportConflict()` retain diagnostic ownership; `buildStatus()`/`diagnosticStatus()` distinguish suspended cached data. |
| `src/gps_receiver.h`, `src/gps_power.h` | Document wake semantics and add explicitly unmeasured deferred/isolated-UART states. |
| `src/serial_console.cpp` | `printMenu()` explains reusable USB deferral and observer versus UART-diagnostic commands. |
| `tests/flash_write/Arduino.h` | Observe TX latch at UART release/output enable, without generating UART traffic. |
| `tests/reusable/idle_power_integration.cpp`, `idle_power_tests.py` | Update former automatic-wake expectations, preserve PR #27 admission/conflict tests, and add USB/recording/diagnostic/parking cases on both flash models. |
| `tests/reusable/ble_field_integration.cpp`, `ble_phase1_tests.py` | Add deferred USB boot -> BLE LIST/GET/exit regression with byte/CRC validation. |
| `README.md`, `docs/idle-power-phase1.md`, `docs/field-trial-fixes.md`, this report | Explain the current policy, limitations and acceptance procedure. |

Battery/charger pins, flash support/power helpers, recording/storage formats,
Bluetooth runtime/transport, button state machine, USB stack, bootloader/DFU,
PlatformIO environments and linker configuration are unchanged.

All physical acceptance remains outstanding; no current, battery-life or real
USB throughput improvement is claimed from emulator results.
