# USB idle GPS power policy

The original policy below was based on merged main `5589217` (firmware PRs
#27 and #28). The passive-observation follow-up starts from `d9bbcd5`. Applies only to
`tacticpod_reusable_usb` and `tacticpod_reusable_ble`; engineering/test profiles
retain their existing GPS startup behaviour. No pod has been flashed by the passive-observation workflow; the user flashed
the initial PR #29 revision for physical testing.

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
| Bluetooth | Entry deliberately suspends GPS; LIST/GET do not wake it. BLE exit still resets the MCU; the new passive boot procedure preserves an already sleeping receiver on that reset. |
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

### Cold boot/reset: automatic passive identification and suspension

The initial PR #29 revision deferred USB boot entirely. Physical feedback from
the user: after flashing/unplugging, GPS remained active; recording start/stop
successfully suspended it; subsequent USB insertion did not wake it; Lab
connection and downloading worked. These are reported observations, not current
measurements by this workflow. Deferring host UART cannot suspend a receiver
that starts autonomously when its own supply is restored.

Reusable battery **and** USB boot now run one cooperative state machine:

1. Before `Serial1.begin()`, preload TX HIGH and park it as GPIO. UARTE0 owns
   **RX only**, with TX disconnected. Observe at 38400, 9600, 38400, then 9600,
   with 1400 ms windows. Changing MCU receive baud does not transmit to GPS.
2. Reuse RAW's static buffer and fresh TinyGPSPlus validator; checksum-valid
   RMC/GGA output establishes recent awake communication without requiring a fix.
   Empty/unknown sentence types cannot authorize transmission.
   UBX bytes use the existing bounded checksum parser. Idle-gap STOPRX/RXTO,
   DMA draining and FLUSHRX collect partial buffers without per-byte polling
   or a second full parser. Parser work is capped at 64 bytes per loop.
3. Only after fresh awake evidence, stop and drain RX and stop TX, disable UARTE,
   select UART TX, and restart RX before issuing **one** empty MON-VER poll at
   the detected baud. TX is preloaded HIGH throughout the handoff. Require the
   existing supported SPG 5.10 identity predicate **and** protocol 34.10. This
   identifies the compatible firmware/protocol family, not the physical module
   label.
4. Only that checksum-valid identity authorizes the **existing exact PMREQ**
   packet, shared with post-recording suspension: indefinite software standby,
   backup|force flags and UART RX wake source. No baud VALSET, satellite-fix
   wait, recording-profile configuration, persistent write or receiver reset.
5. Verify fresh ENDTX and exact DMA AMOUNT, stop and drain RX and stop TX, disable
   UARTE, disconnect TX, and restart RX. Discard at least 300 ms of residual
   data, flush the receiver FIFO and observe RX for up to 1500 ms. Cooperatively
   acknowledge RXTO, flush/drain the FIFO, and acknowledge TXSTOPPED before
   disabling UARTE and releasing its pins.
   `Serial1` was never begun, so automatic boot never calls `Serial1.end()`.
6. Stop boot work permanently. No output, continued valid output and inconclusive
   invalid bytes are distinct observations, not proof of receiver power state.

MON-VER response timeout is 650 ms; each TX has a 50 ms completion bound.
RX start/stop/flush handshakes have 100 ms guards; boot TX handoffs have a
500 ms cooperative guard. At 6200 ms elapsed, stop
further identification/transmission. Passive post-request work has a separate
3500 ms bound, and cleanup has a 200 ms deadline. These are cooperative
deadlines: service must continue, and existing
blocking setup/framework operations or a stalled main loop can exceed wall-clock
targets. The extra receive window increases one-time boot energy and delays idle
and BLE admission; it does not guarantee discovery of late or silent receivers.

Silence, missing/unresponsive GPS, invalid output, unsupported identity/protocol,
unexpected baud or startup outside the observation windows remain explicitly
**unknown**. There is no active fallback, continuous retry or periodic wake.
The user selected this policy after the trade-off was explained: an active
MON-VER probe without prior RX evidence could wake an already sleeping receiver
on every MCU reset. Passive RX cannot distinguish that sleep from silence.

Recording preparation and explicit UART diagnostics cancel boot work and queue
their intentional wake until DMA ownership is safely released. A pending start
still cannot allocate/write before the unchanged fresh 10 Hz profile and
recording admission checks pass. Already transmitted bytes cannot be retracted.
Unacknowledged shutdown quarantines the DMA buffer/UART and reports **reset
required**, instead of disabling active DMA or handing it to another owner.
Recording/diagnostics refuse safely; USB discovery, status and READ remain
available. Boot is UART-only and is not a READ export conflict.

Cached `GPS STATUS` includes boot outcome, received-byte count, MON-VER polls and
PMREQ requests without additional GPS UART traffic. Existing GPS-busy interlocks
apply while the boot owner drains. A normal post-recording suspension also starts
one passive RX-only observation after `Serial1.end()`. BLE entry can occur during
that observation; the BLE loop services its bounded UART cleanup without starting
GPS or interfering with flash ownership.

### Post-request diagnostics and later wake

The power line distinguishes active output, request pending, no output observed,
continued valid output, unknown and UART fault. Completed observations are marked
historical: a receiver can wake independently after observation has stopped.
Silence is not a sleep confirmation, and continued output after the discard
interval is evidence of output, not proof of why standby was not maintained.
No blind PMREQ retry, periodic receiver wake or continuous RX monitoring is added.
If cleanup cannot acknowledge DMA shutdown, ownership stays quarantined and
recording/receiver diagnostics fail closed; USB READ remains available.

The owner reported that the breakout LED went out after recording stopped and
later illuminated again during uninterrupted USB charging. This is compatible
with a subsequent wake but does not establish receiver current or its cause.
The earlier boot controller changed `PSEL.TXD` while UARTE was enabled, contrary
to the nRF52840 UARTE pin-selection requirement. Its boot TX handoffs now stop
and disable UARTE before changing that register. The normal post-recording path
already used the BSP's disable-before-disconnect sequence. This corrects a
specific boot-path defect, but there is no physical evidence that it caused the
reported LED behaviour or that it prevents later independent wake.
Existing emulation does not model the electrical UART handoff or enforce the
hardware's disabled-only pin-selection restriction; validate those on hardware.
The unchanged PMREQ encodes duration zero, backup|force and UART RX as the sole
configured wake source; either RX edge can wake the receiver. After suspension
the firmware preloads and parks its TX GPIO HIGH. The reviewed automatic paths
for USB insertion/removal, cached Lab status polling, battery ADC sampling and
periodic audits do not transmit or deliberately resume the suspended GPS.
Recording preparation and explicit UART diagnostics deliberately wake it; a
failed PMREQ transmission invokes existing bounded wake recovery. BLE exit resets
the MCU and reruns passive boot. An MCU reset, line glitch, receiver reset,
receiver supply disturbance or breakout LED circuitry remains an electrical
hypothesis requiring measurement, not an identified software cause.

The bounded raw-UARTE cleanup cannot simply replace `Serial1.end()`: Serial1's
BSP maintains its own interrupt, ring-buffer and semaphore state. Normal suspend
and deliberate baud changes therefore retain the existing unbounded BSP stop;
the raw controller is used only after that driver releases ownership, or before
Serial1 starts at boot.

Primary register/protocol evidence: [nRF52840 UARTE product specification](https://infocenter.nordicsemi.com/topic/ps_nrf52840/uarte.html)
(RXTO/ENDRX ordering, FIFO flushing and disabled-only pin selection), installed BSP
`cores/nRF5/Uart.cpp`, and [MAX-M10S integration manual](https://content.u-blox.com/sites/default/files/MAX-M10S_IntegrationManual_UBX-20053088.pdf)
section 3.6.3.2. Existing PMREQ evidence remains in
[idle-power-phase1.md](idle-power-phase1.md).

## Hardware acceptance (requires approval to flash)

Use the same pod, Lab/app build, cable, stored recordings and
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
4. Reset only the MCU while GPS is asleep, on battery and USB: MCU receive-only
   observation is allowed, but GPS RX must remain HIGH with no transmitted
   bytes/wake burst. Require zero boot MON-VER/PMREQ counters and unknown power
   status, with unchanged measured sleep current. Repeat resets and cable cycles.
   Completely power-cycle on battery and on USB: record autonomous GPS output,
   one supported MON-VER exchange followed by PMREQ, and measured stable sleep.
   Record first-service, receiver-start, request and passive-observation times.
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
11. After recording/stop on USB, capture GPS VCC/V_IO current, both UART lines
    and MCU reset continuously for long enough to reproduce the reported LED
    reillumination. Correlate any edge, reset or supply disturbance with receiver
    current, receiver TX and the breakout LED. Repeat with wall charger and PC,
    with Lab polling both enabled and disabled, and compare separately authorized
    50 mA and 100 mA firmware on the same qualified hardware. Do not infer the
    result from a cached GPS power line.

Additional boot acceptance: delay autonomous startup, disconnect GPS, suppress
output, try unsupported identity/protocol, request recording/GPS CONFIG during
observation, download while identification/suspension runs, and unplug USB
during it. Verify the cached unknown/error outcomes, no later retries, safe
preemption, unchanged READ admission/integrity, and successful subsequent
recording/stop. Probe receiver current and TX parking; do not infer sleep from
LEDs, silence or PMREQ counters. A receiver starting late/outside its baud window
can remain awake and unknown under the selected passive-only policy.

The prior software verification and timings below document the original PR #29
revision, not the later passive-observation follow-up.

Remaining driver limitation: deliberate recording/diagnostic baud changes and
post-recording suspension still use installed `Serial1.end()`, which waits
without a timeout for RXTO/TXSTOPPED. Automatic boot avoids it with the bounded
register-owned state machine; this does **not** make every firmware UART path
bounded. No BSP patch or timeout/limit relaxation is introduced.

## Validation results

Merged-main baseline: **48/48 suites passed**, and all six environments built.
Initial PR #29 validation: **48/48 suites passed**, and all six environments
built. Its GPS power suite passed **67 cases**, including **32 new USB cases**
across XTX and Winbond; one new deferred-USB/BLE integration case also passes.

Automatic-boot follow-up: **48/48 existing suites passed**, including **123 GPS
cases** (the previous 67 plus 56 boot cases on XTX/Winbond), and **all six final
firmware builds passed**. Final linked GATT, ELF and startup invariants were also
rechecked after boot-only review fixes.

Boot tests cover battery/USB awake cold boot, sleeping MCU reset, autonomous
factory/late startup, missing/silent/noisy/unresponsive/unsupported receivers,
unexpected baud, recording/diagnostic/isolated-loopback preemption, downloads and
cached commands during boot, unplug/replug, repeated resets/wrap, later verified
recording and post-recording sleep. RX start/stop/flush and TX/stop faults have
explicit outcomes; shutdown faults preserve USB READ and prevent unsafe UART
handover. Empty checksum-valid sentences cannot authorize GPS transmission.

Model boot completion: normal awake receiver **512 ms**, delayed factory
startup **1810 ms**, late normal-baud startup **3210 ms**, silent/sleeping
receiver **4200 ms with zero TX**. Every boot case checks the <=5000 ms bound.
These are emulator scenarios, not measured receiver readiness/current guarantees.

Validation commands (host emulation/build only, no device ports or upload):

```powershell
$env:PYTHONPATH = Join-Path $PWD '.pio-core\test-python'
$env:PLATFORMIO_BUILD_DIR = Join-Path $PWD '.pio\boot-build'
$env:PYTHON_JIT = '0'
pio run -e seeed_xiao_nrf52840_sense -e tcb3_first_write -e tcb3_append_30s -e tcb3_movement_120s -e tacticpod_reusable_usb -e tacticpod_reusable_ble
python tests\reusable\run_all_tests.py
git --no-pager diff --check
```

An initial Python 3.15 host-interpreter abort required an isolated retry; the
final validation used `PYTHON_JIT=0`. The full runner's other 46 suites and final
GPS/throughput reruns together produce the 48-success results file. No dependency,
firmware limit or existing safety interlock was changed to work around this.

Baseline logs are preserved in the session workspace; final runner evidence is
in ignored `.pio/reusable-regression-logs/`. No limits, tests or interlocks were
relaxed to make these results pass.

The focused tests already verify:

- Idle awake USB connection, standby connection, MCU-only USB reset, truly
  cold/unknown receiver handling, repeated cable cycles and cached commands.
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

The automatic-boot download case admits READ immediately while factory-baud
identification/suspension runs. It exports the same **255424 bytes**, FNV and
SHA-256 above, with full frame/page/session CRC and flash-byte checks. Duration is
**3230 ms on XTX / 3232 ms on Winbond**, gated exactly for that cold fixture.
Additional instrumentation of the preserved merged-main harness measured
**3232 ms on both parts** for a fresh standby-to-USB export. This small cold-path
pacing distinction is recorded rather than incorrectly assuming the 3230 ms
awake-idle result applies to every admission state. No USB framing, admission,
SPI clock, discovery or download transport code changes in this follow-up.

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

Follow-up build sizes compared with initial PR #29 (`944d217`):

| Environment | RAM before -> after (bytes) | Flash before -> after (bytes) |
| --- | ---: | ---: |
| seeed_xiao_nrf52840_sense | 118832 -> 118832 | 181720 -> 181720 |
| tcb3_first_write | 121444 -> 121444 | 212992 -> 212992 |
| tcb3_append_30s | 121444 -> 121444 | 214880 -> 214880 |
| tcb3_movement_120s | 121444 -> 121444 | 214912 -> 214912 |
| tacticpod_reusable_usb | 123316 -> 123420 | 245200 -> 249784 |
| tacticpod_reusable_ble | 147912 -> 148016 | 362116 -> 366700 |

The boot controller adds 104 bytes in reusable builds; RX DMA reuses existing
RAW RAM. Engineering/test builds and the default RAM budget are unchanged.

### Changed files/functions

| File | Changes |
| --- | --- |
| `src/main.cpp` | `leaveStandby(now, wakeGps)` separates peripheral wake; `updateFieldControls()` resumes GPS only for deliberate button start and safely suspends idle GPS on VBUS after owners drain. |
| `src/gps_receiver.cpp` | `begin()` starts passive boot work; `update()` services it before suspended cached output; `resume()`/`prepareRecording()`/`handleCommand()` preempt it safely; `busy()` retains boot ownership; `buildStatus()` reports cached boot evidence. Existing normal suspension and fresh recording preparation are preserved. |
| `src/gps_boot.h`, `src/gps_config.cpp` | Boot-only RX/identity/PMREQ/shutdown state machine; dispatch checksum-valid MON-VER through the shared UBX parser. |
| `src/gps_receiver.h`, `src/gps_power.h` | Document wake semantics and add explicitly unmeasured deferred/isolated-UART states. |
| `src/serial_console.cpp` | `printMenu()` explains passive boot, unknown silence and deliberate UART wake. |
| `tests/flash_write/Arduino.h` | Model raw RX/TX DMA, stop/flush events and faults; observe TX latch without measurement traffic. |
| `tests/reusable/integration.cpp`, `field_integration.cpp` | Independent passive receiver/identity/sleep model; awake-profile fixtures now request deliberate preparation rather than assume boot configuration. |
| `tests/reusable/idle_power_integration.cpp`, `idle_power_tests.py` | Update former automatic-wake expectations, preserve PR #27 admission/conflict tests, and add USB/recording/diagnostic/parking cases on both flash models. |
| `tests/reusable/ble_field_integration.cpp`, `ble_phase1_tests.py` | Add deferred USB boot -> BLE LIST/GET/exit regression with byte/CRC validation. |
| `README.md`, `docs/idle-power-phase1.md`, `docs/field-trial-fixes.md`, this report | Explain the current policy, limitations and acceptance procedure. |

Battery/charger pins, flash support/power helpers, recording/storage formats,
Bluetooth runtime/transport, button state machine, USB stack, bootloader/DFU,
PlatformIO environments and linker configuration are unchanged.

Automatic-boot physical acceptance remains outstanding. The reported initial
PR #29 USB/recording results are retained above; no current, battery-life or real
USB throughput improvement is claimed from emulator results.
