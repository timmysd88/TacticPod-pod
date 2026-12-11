# GPS standby investigation

The original investigation and Phase 1 baseline below describe main commit
`90b7649b62f2c476b9235cb79a5e74303c369e22`. The separate charging-only
prototype is described at the end. Neither is evidence that the physical issue
is fixed.

## Original findings (baseline)

- The previous USB wake path and its correction are described in
  [USB idle GPS policy](usb-idle-gps.md). Current code leaves standby on VBUS
  without deliberately resuming GPS. This is a source-code finding, not proof
  about the electrical behaviour of a particular device.
- `GpsReceiver::suspend()` returns immediately when its `suspended` flag is
  already set. If the receiver subsequently wakes independently, this cached
  flag does not change and that call will not request standby again. After its
  bounded post-request observation, the firmware does not continue listening.
- Boot passively listens at 38400 and 9600 baud, then, only after recognized
  checksum-valid NMEA, polls MON-VER and sends PMREQ to the supported receiver.
  Silence, unsupported output and activity outside the boot windows remain
  unknown. Existing post-request observation is also bounded.
- The supported PMREQ requests indefinite software standby with UART RX as
  its only enabled wake source. The firmware preloads and parks MCU TX high.
  Receiver reset, power disturbance and a transition or noise on GPS RX remain
  plausible hardware causes; none has been established on the reported pods.
  Bootloader/reset pin states and the breakout's LED and power circuitry are
  not established by the application GPIO configuration.
- VBUS is read from the nRF power peripheral, independently of USB CDC
  connection. USB initialization uses `Serial`, not GPS `Serial1`. Battery
  monitoring and the board's charge-current configuration contain no GPS
  resume call. No charge-current setting was changed.
- Explicit recording preparation and active GPS UART diagnostics deliberately
  wake GPS. A failed normal PMREQ transmission starts existing wake recovery.
  Automatic 15-second GPS profile audits exclude VBUS and an open CDC port and
  do not run while the receiver is marked suspended. BLE entry suspends GPS;
  BLE exit resets the MCU and repeats boot observation. Cached GPS status
  commands do not initiate a GPS wake.
- The existing raw UARTE controller owns its DMA buffer until RXTO, FLUSHRX
  and TXSTOPPED are acknowledged; faulted shutdown quarantines ownership.
  The installed `Serial1.end()` instead waits without a timeout. Any watchdog
  must preserve recording preemption, USB/BLE transfer integrity and these
  ownership rules; simply reopening or stopping Serial1 periodically is not a
  safe implementation.

The [MAX-M10S integration manual](https://content.u-blox.com/sites/default/files/MAX-M10S_IntegrationManual_UBX-20053088.pdf)
and [M10 SPG 5.10 interface description](https://content.u-blox.com/sites/default/files/u-blox-M10-SPG-5.10_InterfaceDescription_UBX-21035062.pdf)
describe software standby and PMREQ. Existing protocol details and the exact
packet are recorded in [idle power phase 1](idle-power-phase1.md).
An illuminated LED alone does not establish receiver navigation, wake cause,
or receiver current. UART silence is not proof of sleep.

## Original baseline and outstanding work

All seven PlatformIO environments built successfully, without upload, from the
baseline using the locally cached platform at
`a6fd41debbbcda13b5340fff50c9092ed3289194`. The regression runner completed
23 suites successfully before it was stopped during
`tests/reusable/reset_integration_tests.py`; the full baseline suite is not
validated. No new watchdog tests have been added.

The requested monitoring schedule, checksum-validated NMEA/UBX detection,
bounded recovery and cooldown, counters, reset-reason reporting, and
read-only standby diagnostics remain unimplemented. Current consumption
impact is therefore not estimated or measured. A single UART cannot receive
both supported baud rates simultaneously, and monitoring windows and RX
shutdown timing must be checked against the foreground standby and BLE loops.

Physical qualification must correlate GPS rail current, VCC/V_IO, MCU reset,
GPS RX and GPS TX with the LED through repeated USB/dock power cycles, delayed
wake, MCU-only reset, and long charging periods. Test both a wall charger and a
host, with and without CDC activity, then verify recording start/stop and USB
and BLE downloads. Use a high-impedance probe; do not infer receiver state from
the LED or cached status alone. No hardware was flashed or measured here.

## Phase 1 UART shutdown investigation (historical)

Status: **not implemented**. Neither an indefinitely blocking GPS shutdown
nor the BLE admission issue described below is fixed by this document.

The installed Seeed/Adafruit `Uart::end()` disables the UARTE interrupt,
clears RXTO and TXSTOPPED, starts STOPRX and STOPTX, and then loops in `yield()`
until both fresh events are set. There is no deadline. If either event is
missing, the caller never reaches driver cleanup. The same driver owns private
RX and TX DMA buffers, a ring buffer, a TX semaphore and its `_begun` flag.
The application cannot complete that cleanup through a supported public API.

Normal reusable standby calls `Serial1.end()` after PMREQ. Wake recovery also
calls it for every baud change, including the failure-restoration path.
`GPS SCAN` instead temporarily masks RX interrupts, stops RX with a deadline,
changes the baud after RXTO and restarts the core receiver; it latches a fault
if it cannot confirm restoration. Boot and the post-standby observer use raw
UARTE ownership separately from the core driver, with bounded RXTO, FLUSHRX
and TXSTOPPED handling. If shutdown is not acknowledged, they retain their
DMA buffer and quarantine UART ownership. Recording preparation requests
passive cancellation and waits for that cleanup before calling `Serial1.begin()`.

The Nordic [UARTE specification](https://infocenter.nordicsemi.com/topic/ps_nrf52840/uarte.html)
requires RXTO and TXSTOPPED after the corresponding stop tasks before disabling
the peripheral. FLUSHRX uses an RX buffer longer than four bytes, and its
ENDRX acknowledges completion. A timeout is not permission to disable the
peripheral, reuse a DMA buffer, or hand the UART to a different owner.

The technical obstacle is that merely checking for both events before calling
the existing `Serial1.end()` cannot bound it: `end()` clears those events and
starts a second stop operation. Bypassing the core method and reinitializing
registers directly would leave its private semaphore, ring-buffer and begun
state inconsistent; this is not a supported ownership transfer. No such
shortcut has been introduced.

Viable approaches requiring implementation and verification are:

1. Maintain a project-owned, appropriately licensed adaptation of the pinned
   UART driver with cooperative stop, explicit deadline and quarantine. Its
   build integration must replace exactly the intended core implementation
   without editing installed framework files, and must preserve IRQ, DMA,
   semaphore and normal Serial1 behaviour.
2. Replace GPS Serial1 use with a project-owned or supported Nordic UARTE
   driver that provides the same bounded ownership protocol. This requires
   integrating the IRQ vector, all GPS readers/writers and scan/baud paths,
   while keeping buffer lifetimes and USB/BLE ownership separate.

Both alternatives require a state-machine integration rather than treating an
asynchronous stop as an immediate `end()`: recording, diagnostics, standby and
baud recovery must await a successful handoff or report a quarantined fault.
A quarantined DMA buffer and its driver state must remain valid until reset.
The installed framework's `readResetReason()` returns its boot-time snapshot;
reading the hardware register later is not equivalent because core startup
clears it. Interpretation also depends on bootloader and reset handling.

Existing `GpsReceiver::busy()` includes passive and scan faults, and BLE gesture
admission and standby entry use that busy status. Consequently a pre-existing
GPS UART fault can prevent entering BLE; USB READ has separate admission. BLE
after a fault needs its own tested, flash-safe admission path rather than an
assumption that a UART quarantine is automatically download-safe.

No ownership counters, shutdown changes or new diagnostics were added. The
required shutdown-fault and BLE-download cases and modified-firmware regressions
therefore remain outstanding. Phase 2 is not ready.

### Phase 1 baseline verification

The existing `tests/reusable/idle_power_tests.py` passed in full, including
passive boot/observation RX and TX stop faults, recording preemption and USB
READ during a passive UART fault. Its simulated Serial1 implementation does
not reproduce the installed driver's unbounded `end()` wait and does not
establish BLE admission after a fault.

The separate baseline runner completed 24 suites successfully and was stopped
during `tests/reusable/auto_reset_tests.py`; the full regression suite remains
incomplete. No modified-firmware run exists because no firmware was changed.

All seven unchanged firmware environments built successfully, without upload:

| Environment | Result |
| --- | --- |
| `seeed_xiao_nrf52840_sense` | PASS |
| `tcb3_first_write` | PASS |
| `tcb3_append_30s` | PASS |
| `tcb3_movement_120s` | PASS |
| `tacticpod_reusable_usb` | PASS |
| `tacticpod_reusable_ble` | PASS |
| `tacticpod_reusable_ble_50ma` | PASS |

No receiver, board, current, reset or electrical timing was physically tested.
Do not treat these unchanged-baseline builds as qualification of a fix.

## Charging-only raw-controller prototype (historical PR #37)

This section describes the merged prototype; subsequent changes are described
in the next section.

The prototype does not replace the recording driver. It starts the existing
bounded boot controller only with VBUS present, GPS marked suspended,
`Serial1` not begun, and UARTE disabled. Recording, diagnostics, transfers,
other receiver owners and a quarantined UART prevent admission. A button
press, disconnect, recording request or transfer cancels an active observation;
recording waits for acknowledged DMA shutdown. If shutdown cannot be confirmed,
the controller retains its buffer and UART, blocks GPS use until reset, and does
not retry. USB export and BLE discovery/download have separate, tested
admission while this particular observer is quarantined. No installed
framework files or charging-current settings are changed.

An observation starts no sooner than one second after a USB transition or
completion of boot/post-standby observation, then at least ten seconds after
the preceding start; competing work may delay it.
It listens for up to four 1.4-second alternating 38400/9600-baud windows.
The existing controller recognizes checksum-valid RMC/GGA sentences containing
time, not all NMEA or UBX output. It does not transmit on silence or invalid
checksums. Valid output authorizes one MON-VER poll; only a supported SPG 5.10,
protocol 34.10 response authorizes PMREQ. It then observes output passively.
Unsupported firmware, disabled output, other baud rates and silence remain
inconclusive. At most three MON-VER polls are attempted per MCU boot, including
unsuccessful identification; after that the observer stops until reset.
Button activity also postpones another observation for ten seconds.

`GPS STATUS` reports the observer state, last controller status and completed
MON-VER poll count. The count is RAM-only, resets on reboot, and is not a count
of confirmed standby requests or verified recoveries. It does not prove that
the receiver sleeps. The remaining general-purpose shutdown counters and
reset-reason diagnostics described in Phase 1 are not implemented.

The normal driver's `Serial1.end()` remains unbounded during ordinary recording
shutdown and baud transitions; this prototype cannot correct that risk. The
passive controller can keep UARTE enabled for much of each ten-second interval
while charging. No current increase is measured or reliably estimated, and no
battery-only periodic monitoring is added. Hardware testing must include the
electrical measurements and functional checks listed above, plus invalid or
disabled output, receiver baud changes, recording during an observation,
rapid power cycling, and BLE/USB downloads after a UART fault. Confirm TX/RX
levels and current directly; do not infer sleep from the LED.

### Prototype verification

All seven firmware environments built successfully. The reusable/default
regressions passed across multiple invocations: the full runner initially
stopped at the standby source check because `enterStandby` gained an argument;
that check was updated and the remaining suites were run separately. The GPS
power and BLE integration suites passed, with additional focused checks for
recording preemption during receiver identification and byte-identical USB and
BLE exports during observation and UART quarantine. These are modeled tests;
no firmware was uploaded and no physical current or electrical tests were run.
The historical baseline full regression remains incomplete as noted above.

## Repeated charging recovery and raw TX fault investigation

The reported `boot TX incomplete` can originate from either the MON-VER or
PMREQ transmission; the original message does not identify which. A
reproducible timing defect affects the latter: a MON-VER response can start
PMREQ in a callback using a later `millis()` than the time captured by the
outer update. If the tick advances, unsigned elapsed-time arithmetic wraps,
and an asynchronous PMREQ is declared incomplete immediately. The boot
controller and charging observer share this code. The regression model now
allows asynchronous TX and advances the clock within that callback. This is
an established firmware defect and a plausible explanation, not proof of the
physical fault: the original pod log lacks the needed phase/event snapshot.

Another independent limitation explains why even a pod that initially
recovers can cease doing so: the previous three-poll budget accumulated
until MCU reset, including across USB disconnect/reconnect cycles. This is
an established source-code behavior, not proof that it explains every physical
failure. The budget now resets on a new observed USB connection. It remains
limited to three completed polls per connection, so a continuously connected
pod can still exhaust its budget. A canceled observation from an older
connection cannot consume the new connection's budget.

The controller refreshes time after parsing, clears ENDTX, TXSTARTED and
TXSTOPPED before each new transmission, and checks ENDTX as well as AMOUNT. A short completed
TX or a 50 ms TX timeout is recorded and stopped; the receiver state remains
unknown. A charging retry is permitted only after RX stop/flush, fresh
TXSTOPPED, and, for an in-flight TX, ENDTX have all been confirmed and UARTE
has been disabled. The controller retains its DMA buffers and quarantines
the UART if shutdown cannot be confirmed. RX/handoff faults remain conservative
UART faults. There is no forced release or reset.
If the loop resumes after the shutdown deadline and all required acknowledgements
are already present, the controller releases the UART rather than falsely
quarantining an already stopped peripheral; missing acknowledgements still
cause an immediate fault at the deadline.

Every completed observation that issued MON-VER starts a ten-second cooldown
at shutdown completion, including cancellations and disconnects. Rapid USB
power cycling does not bypass this cooldown. Thus the first observation still
starts after at least one second, but a reconnect following a recent poll can
take more than five seconds to recover. It will only transmit again after
fresh checksum-valid receiver output; the cooldown does not itself send
anything. Recording and download requests still preempt observation and wait
for safe shutdown where applicable.

`GPS UART STATUS` is read-only and does not wake the receiver. It reports the
current phase and the most recent failure snapshots for the boot, standby and
charging controllers. Example fields:

```
GPS UART charging op=PMREQ-TX phase=sleep-tx elapsed_ms=50 requested=24 amount_raw=8 amount_valid=0
GPS UART charging TXSTARTED=1 ENDTX=0 TXSTOPPED=0 RXTO=0 ENDRX=0 released=1 stop_ENDTX=1 stop_amount_raw=0 stop_amount_valid=1
```

`amount_raw` is not valid until ENDTX, and can be stale from an earlier
transmission. The post-stop amount is valid only when explicitly marked valid;
it indicates UART DMA completion, not receiver acceptance. A second SHUTDOWN
snapshot records a failed stop if the original operation also failed. All
snapshots and counters are RAM-only and reset on reboot. The normal
`GPS STATUS` poll count is now per current USB connection. USB binary export
suppresses diagnostic text.

The nRF52840 [UARTE specification](https://infocenter.nordicsemi.com/topic/ps_nrf52840/uarte.html)
describes ENDTX, short transfers on STOPTX, TXSTOPPED and the required stop
acknowledgements. The installed normal `Serial1.end()` remains unbounded;
this change does not replace or modify that driver. The test peripheral
models delayed TX and deliberately stale events, but is not electrical
validation of the board or a substitute for the installed driver.

Before release, physically repeat at least 20 USB/dock cycles on multiple pods,
including unplugging during observation and TX, delayed receiver activity,
charger and host supplies, and long continuous charging. Capture `GPS STATUS`
and `GPS UART STATUS`, GPS TX/RX, VBUS, reset and receiver rail current; correlate
with LED behavior. Exercise recording and USB/BLE downloads after successful
and failed recovery, and verify 100 mA charging and battery behavior. Test
both supported baud rates and confirm retry/cooldown and power draw. An LED or
UART silence alone does not establish receiver power state. Do not treat the
modeled tests as physical qualification.
