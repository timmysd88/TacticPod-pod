# Fast recording reset (`RECORD RESET`)

## Stage 3 production integration

The current reusable firmware integrates the redundant reset markers and the
permanent provisioning record. Automatic reset before recording remains
disabled. TCB3/TPX3 encoding and USB/BLE wire protocols are unchanged.

### Storage authority and layout

The firmware reads the permanent transaction record before accepting the two
reset markers. Normal provisioned operation requires a valid COMPLETE record
and a valid marker namespace with the same device identity and epoch range.
Interrupted, corrupt, exhausted, or ambiguous state is fail-closed; it is
never reinterpreted as legacy storage.

| Range | Use |
|---|---|
| `0x000000-0x000FFF` | Reset marker A |
| `0x001000-0x001FFF` | Reset marker B |
| `0x002000-0x002FFF` | Permanent provisioning transaction record |
| `0x003000-0xFFEFFF` | Recording allocation: 4,092 sectors / 16,760,832 bytes |
| `0xFFF000-0xFFFFFF` | Protected diagnostic sector |

Provisioning is one-time. The transaction sector is not erased by reset,
recording preparation, boot recovery, or the legacy erase command. Normal
`RECORD RESET` advances the redundant marker and preserves lazy erase; it
does not reprovision the namespace. Epoch exhaustion or ambiguous metadata
refuses reset and recording rather than reusing an epoch.

### Explicit provisioning and recovery

Obtain the target UID with `DEVICE INFO`; use its 16-character `uid_hex`.
Choose and retain a random valid first epoch outside the device. Its complete
10,000-value range must not include 0 or `0xFFFFFFFF`; the firmware validates
the range but does not generate a replacement. Recovery must use the exact
UID and first epoch stored in the durable BEGIN record.

Commands are two-step, and confirmation must repeat the exact target and epoch
within 30 seconds:

```
TCB STORAGE INIT <16-hex-device-id> <8-hex-first-epoch>
TCB STORAGE INIT CONFIRM <16-hex-device-id> <8-hex-first-epoch>
TCB STORAGE RECOVER <16-hex-device-id> <8-hex-first-epoch>
TCB STORAGE RECOVER CONFIRM <16-hex-device-id> <8-hex-first-epoch>
```

`INIT` is accepted only for legacy/unprovisioned storage. `RECOVER` is accepted
only for an interrupted transaction and with its original UID and epoch range.
Both require the actual FICR device identity, idle recorder/flash, and no
recording, finalisation, validation, USB export, or BLE list/download owner.
The destructive work begins only on the matching `CONFIRM`. Boot never
initializes or recovers storage automatically. A provisioned namespace cannot
be initialized again; factory reprovisioning is unsupported.

### Legacy, upgrade, and downgrade behavior

Legacy/unprovisioned recordings remain readable through the legacy reader, but
legacy `RECORD START` and `RECORD ERASE` are refused in reusable firmware.
New recordings require `TCB START` after successful explicit provisioning.
Provisioning is destructive to prior recording contents; download anything
needed first. The default/non-reusable firmware does not provide this storage
authority and must not be used to write a provisioned pod. Downgrading can
ignore the reserved metadata and expose stale recordings or overwrite marker
sectors. Do not downgrade or use any firmware that does not honor the three
reserved sectors and `0x003000` allocation floor.

The app and Lab formats need no changes: TCB3 session identity and externally
visible reset epoch are preserved, and TPX3 and BLE payload formats are
unchanged. Host decoder validation uses the existing TCB3/TPX3 decoder.
Automatic reset, factory reprovisioning, circular allocation, and physical
power-cut qualification remain out of scope.

The sections below preserve the original Stage 1/2 investigation history;
their descriptions of unintegrated components, two-sector layouts, old reset
semantics, and old allocation floors are historical, not current firmware
behavior.

**Historical single-marker implementation defects (not the provisioned path):** the single-marker reset is not crash-safe in all
states. If power fails while sector 0 is erased, a later reset can reuse a
previously issued epoch, and a reboot can expose recordings hidden by an
earlier reset. Both outcomes have been reproduced in the NOR simulator.
Do not use this mechanism for automatic reset before recording until a
separately reviewed correction has been implemented and validated.

## Stage 1: isolated redundant-marker component

`src/reset_markers.{h,cpp}` is a separate, **not integrated** storage engine.
The commands and single-marker behavior documented below remain unchanged.
There is no production instance, initializer, recording-start hook or automatic
reset. This component must not be used on an existing pod before a separately
authorized initialization has erased stale recording headers and reserved its
two sectors.

### Storage and page layout

The component requires exactly two independently erasable 4 KiB sectors:
`0x000000-0x000FFF` and `0x001000-0x001FFF`. This is 8,192 B total, one
additional 4,096 B sector compared with the current marker. Future integrated
recording allocation must begin at `0x002000`, leaving 4,093 recording sectors
(16,764,928 physical bytes) below the unchanged diagnostic sector at `0xFFF000`.
This allocation change is **not enabled** in Stage 1.

Each sector uses one preparation page at offset 0 and a separate commit page
at offset 256; all remaining bytes must be erased. Each page is programmed
once per erase, avoiding reliance on partial-page reprogramming:

| Offset | Bytes | Contents, little-endian |
|---:|---:|---|
| 0 | 4 | Preparation `RMP1` or commit `RMC1` magic |
| 4 | 4 | Metadata schema 1 |
| 8 | 4 | First epoch of the explicitly provisioned range |
| 12 | 4 | Range length, exactly 10,000 |
| 16 | 4 | Generation, 0 through 9,999 |
| 20 | 228 | Erased padding |
| 248 | 4 | Existing CRC-32/IEEE over bytes 0-247 |
| 252 | 4 | Existing `0xc0dec0de` page seal |

Generation parity selects the sector. The externally visible epoch is
`firstEpoch + generation`; the range must exclude 0 and `0xFFFFFFFF`.
The marker store does not generate epochs or provision itself during recovery.
The simulator can seed a committed generation zero; the explicit Stage 2
initializer below is the only component allowed to request initial provisioning.
An erased device is reported uninitialized, never provisioned implicitly.

### Transactions and recovery

1. Read both complete sectors in at most 64-byte slices; validate every
   nonblank page, padding, range, schema, generation and matching commit.
   Two present records must have the same range and adjacent generations.
2. Select the greatest committed generation. A fully valid preparation for
   exactly its successor with a blank commit is known not to have issued an
   epoch; keep the predecessor authoritative. Do not expose provisional epochs.
3. On explicit `advance`, erase only the inactive sector, poll completion and
   verify all 4 KiB blank. Even if it reads blank, issue a fresh erase rather
   than assuming an interrupted previous erase was electrically complete.
4. Program, poll and byte-verify the preparation page, then program, poll and
   byte-verify the separate commit page. Only then report the new epoch.
   A valid commit recovered after power loss is authoritative even when the
   caller never received success. The predecessor stays intact until it is
   the inactive sector of a subsequent transaction.
5. A malformed/torn nonblank page, mismatched range, impossible generation,
   missing authority, read/program/erase failure or timeout faults explicitly.
   No mutation is accepted in that state. Corruption is not silently treated
   as an interrupted tail and no fallback to a possibly stale epoch is offered.
   Both sectors erased means uninitialized. Generation 9,999 is readable but
   exhausted; advancing cannot wrap or start a fresh range.

Recovery itself performs **no writes or erases**. Some interrupted programs
or erases deliberately fault instead of automatically repairing an ambiguous
sector. A separate authorized recovery/provisioning design is still needed for
those states. Under the modeled operation-local NOR faults, every previously
committed epoch remains authoritative or access fails closed; only an epoch
that was never committed may be retried.

CRC is accidental-corruption detection, not authentication or an absolute
guarantee. The fault model excludes unrelated operations erasing the authoritative
sector, arbitrary corruption producing another valid CRC, and loss of both
authorities. Complete metadata erase cannot preserve history; it disables this
component until explicit reprovisioning. Integration must not fall back to the
legacy blank-flash path. Downgrading to firmware that does so is unsafe.

### Endurance, resources and compatibility

Simple alternation costs one sector erase and two full-page programs per
advance. A 10,000-epoch range consumes at most 5,000 advancement erases per
sector, plus initialization and failed/retried erases. With an **illustrative**
100,000-cycle rating, ideal metadata endurance is about 200,000 advances;
the range exhausts much earlier (about 5.48 years at five advances/day, or
2.74 years at ten/day). Exact-part endurance still needs qualification.
Append-only pairs could fit eight transactions per sector and reduce erase
wear, but require additional torn-slot/rollover recovery. They are unnecessary
for one approved range; Stage 1 uses the simpler alternating design.

The ARM simulator measures a 428-byte component object, without stack or port
context; no object is instantiated in production. Neither recording/compressor
data nor USB/BLE/TPX3 fields change. Existing app tuple-based duplicate detection
and Lab decoding need no change for the same externally visible epoch.
Statistical separation from historical downloads comes from future explicit
random provisioning, not from redundant markers: for a uniformly selected
10,000-epoch window and 1,000 historical epochs for the same session ID, the
union-bound collision probability is at most about 0.233%. The historical
count is unknown, so this is not a fleet-wide guarantee. Within an intact
provisioned authority, committed generations never recur.

### Targeted validation and remaining integration

`tests/reusable/reset_markers_tests.py` compiles the real isolated engine for
ARM and executes it through the existing Unicorn/NOR infrastructure. It tests
100 repeated advances/reboots, every state-machine cut in one transaction,
all byte-prefix tears of preparation and commitment, interrupted inactive
erases, corruption, conflicting ranges/generations, range bounds/exhaustion,
duplicate requests, one-program-per-page operation and explicit I/O faults.
Canaries and mutation traces protect both recording data outside the marker
region and the diagnostic sector. It is included in `run_all_tests.py`.

Remaining work: production ownership and port
guards; adapting all scans/exports to the shared marker authority and new floor;
cache invalidation; integration of reset/recording/full-capacity paths; app/Lab
end-to-end fixtures; qualified flash timing and physical power-cut validation.
Stage 1 alone does not fix the legacy reset defects, enable production reset,
prove download compatibility end to end, or authorize any physical operation.

## Stage 2: explicit storage provisioning (simulator only)

`src/recording_storage_init.{h,cpp}` is an isolated, caller-driven, one-time
provisioning engine. It is not called by boot, firmware update, recording
startup, USB, or BLE, and no engineering command is wired to it. Authorization,
the confirmed device UID and the idle assertion are caller-supplied and are not
yet bound to runtime ownership, so it must not be used on a pod.

### Layout (16 MiB, 4 KiB sectors)

| Range | Use |
|---|---|
| `0x000000` | reset marker A |
| `0x001000` | reset marker B |
| `0x002000` | provisioning transaction record (never erased once BEGIN is durable) |
| `0x003000-0xFFEFFF` | recording region, 4,093 sectors |
| `0xFFF000-0xFFFFFF` | diagnostic sector, never touched |

The transaction sector adds 4 KiB over the two-marker design (recording
capacity falls by one sector). Page 0 holds a CRC-sealed BEGIN record (device
UID, first epoch, range 10,000). Pages 1-15 are write-once slots for the
COMPLETE record; torn pages are skipped, never reprogrammed.

### Lifecycle

- **Initial provisioning** (no durable BEGIN, no marker-page magic in sectors
  0/1): erase sector 2 if nonblank, program and verify BEGIN, erase and
  blank-verify sectors 0, 1 and 3 onward (skipping blank ones), provision and
  re-read generation 0 through the marker store, program and verify COMPLETE.
- **Interrupted provisioning**: a durable BEGIN without COMPLETE means the
  markers are not authoritative. Only an explicitly authorized call with the
  same device and range may continue; a different device or range fails. The
  recording region and markers are re-cleared and generation 0 is
  re-provisioned (safe, since recording was fenced and no epoch was issued).
  A BEGIN that was torn before it was durable has done nothing destructive and
  is simply restarted. The 15 spare pages bound repeated failures; exhaustion
  fails closed.
- **Provisioned** (valid COMPLETE, or any marker page magic with no
  transaction record): every request, including recovery and a different range,
  returns `AlreadyProvisioned` without any write or erase. This is what prevents
  epoch rollback and reuse. Normal reset uses `ResetMarkers::Store::advance`.
- **Factory reprovisioning** is rejected (not implemented).
- Ambiguous records (COMPLETE without BEGIN, BEGIN beyond page 0, data after a
  blank page, mismatched COMPLETE) fail closed with no legacy fallback.

A production consumer must consult sector 2 first: markers count only when a
valid COMPLETE exists. The component never uses whole-chip erase.

### Known limitation

If a hardware fault leaves all 15 spare pages consumed without COMPLETE, only
a factory operation (out of scope) can recover the pod.

### Tests

`tests/reusable/recording_storage_init_tests.py` runs the real engine and marker
store on ARM against simulated NOR. It keeps the rollback (newest marker in
either sector) and already-used-epoch reprovisioning regressions, and covers
refusals, blank/occupied storage, protected diagnostic sector, torn
erase/program, power cuts after every program/erase boundary, repeated
interruption, torn/exhausted/ambiguous transaction records and refusal of any
re-initialization. It is registered in `tests/reusable/run_all_tests.py`.

## Command

```
RECORD RESET            arms a 30 s confirmation window and prints what will be hidden
RECORD RESET CONFIRM    runs the reset
```

Refused while recording, scanning, exporting, GPS-busy, or if JEDEC `0B 40 18` / status checks fail.
It never starts a recording.

## Format addition

* Sector 0 holds a 256-byte reset marker: `TPR3`, epoch (u32), CRC at 248, commit word `0xc0dec0de` at 252.
* Sessions written while a marker is active carry the epoch in the TCB3 header page at offset 120
  (metadata offset 104, previously reserved `0xFF`). Sessions without a marker are byte-identical to before.
* Epochs are never 0 or `0xFFFFFFFF`. A new epoch is `max(any epoch seen in a header or marker) + 1`.
* Block/record format is unchanged. `tools/tcb3_decode.py` accepts the epoch word and reports `reset_epoch`.

## Reset sequence and power-loss states

1. Scan every header for the highest epoch.
2. If sector 0 is blank, skip to step 5. Otherwise zero the old magic (legal NOR program) and verify.
3. Erase sector 0 and verify blank.
4. (merged with 3)
5. Program the marker and verify readback.

A power cut before step 2 leaves the old recordings intact. Later cuts often
fail closed, but a blank sector 0 can also be mistaken for fresh storage,
exposing previously hidden recordings. Repeating `RECORD RESET` is not a safe
identity-recovery guarantee: erased headers may no longer contain the highest
previously issued epoch.

## Allocation after reset

* With a marker the append floor is sector 1 (0x1000); live data is the contiguous run of current-epoch headers.
* Stale sectors are erased lazily, one sector at a time, immediately before being written (blank-verified after).
  The simulator models torn erases as non-blank and re-erases them on the next boot; a blank read alone does not
  prove that a power-interrupted physical erase completed electrically.
* The final reserved sector (0xFFF000) is never programmed or erased.

## Fresh / fully erased flash

Without a marker, the reusable firmware keeps its protected lower boundary `WriteStart=0x39000`.
A fully erased-looking chip may have lost its history; current firmware nonetheless
allocates from exactly `0x39000` (previously the scan left
`next=0`, which failed with "reusable append boundary" and the three-red-flash fault). Candidate sectors are
blank-checked before writing. Blank sector 0 with data below `0x39000` is treated as an interrupted reset and fails closed.
`RECORD RESET` on fresh flash writes only the marker and then records from sector 1.

## Diagnostics

* Status lines are now streamed in the USB room available instead of waiting for the whole line to fit, so a
  long fault report can no longer wedge the console.
* `DIAG ID` is blocked by genuinely busy flash (pending/recording/exporting/resetting/open page). After a fault
  or failed reset it additionally requires the chip to report idle (no busy, no WEL) before reading the identity.
* A text status line that is only partly sent keeps ownership of the line buffer: new status text is dropped and
  `TCB READ` binary packets start only after the line's newline, so exports are never spliced with text.

## Integrity rules added after review

* The live-sector walk requires a sealed header page (CRC and commit word), not just magic plus epoch. An unsealed
  header with blank data behind it is a torn head and is reused; with non-blank data behind it the scan fails closed.
* Sector 0 counts as fresh only if the whole 256-byte page is blank. Blank first bytes with later programmed bytes
  is a torn marker and fails closed in the scan, in `TCB READ` and in `RECORD READ`. This check does not
  resolve the blank-sector ambiguity described above.
* The lazy erase hook only accepts the exact head sector (`stats.next`) while the store is probing or preparing it.

## 0x39000 protection policy and rollback

* Unreset flash keeps the protected lower boundary 0x39000 (fresh flash starts at 0x39000).
* After `RECORD RESET` the append floor is sector 1 (0x1000): the marker proves everything older was intentionally
  discarded, so the low region is reused.
* Do not flash older firmware onto a reset device. It does not understand the marker or epochs and can treat old,
  still-physically-present sessions as live again. A full erase also destroys epoch history and is not sufficient
  by itself to preserve download identity uniqueness on later reuse.

## Timing and limitations (not yet measured on hardware)

* Marker work is under 0.5 s; the epoch scan reads ~4095 sector headers, simulated at ~4.2 s at 1 ms/tick; real time is expected to be about 1-5 s.
* Old data stays physically present until reused (not a secure erase).
* First lap after a reset can stall about 45-400 ms per sector for lazy erases. The erase is polled, not blocking, and the
  compressor holds two input and two output buffers (about 9 s at the raw worst case of ~3.7 KB/s). A paced simulation
  (below) shows no sample loss with modelled erase times up to 1000 ms. It uses a modelled, fixed erase time, so it does
  not prove sample-loss safety on silicon: the real erase latency distribution, real IMU/GPS timing, USB on a real
  host and bit-level power-cut behaviour must be measured on hardware.
* A latched fault (`locked`) refuses `RECORD RESET` until reboot, even though some store messages say "repeat RECORD RESET".
  Reboot, then repeat the reset. `DIAG ID` is allowed while latched (it waits for an idle chip).
* Session numbers are address-derived, so the first session after a reset is session 2.
* Scans and exports are slightly longer (extra sector-0 classification).
* Needs hardware validation before use.

## Tests

`tests/reusable/reset_tests.py` (in `run_all_tests.py`): reset, reboot, repeated reset, torn marker/revoke/erase,
power cut at 151 points, interrupted lazy erase, fresh flash, repeated recording, legacy seed unchanged, torn live-sector
headers (epoch word without a valid CRC fails closed; unsealed header with blank data is reused) and partly written
reset markers (fail closed, `RECORD RESET` recovers).

`tests/reusable/reset_integration_tests.py` (in `run_all_tests.py`) drives the real console, session, compressor and store:

* Paced run after a real reset: 100 Hz IMU (incompressible worst case), 10 Hz GPS for 30 s, erase 20/45/400 ms
  (required) and 1000/2500 ms (margin probes). Required: zero loss, no rejected samples, input/output queue
  high-water at most 2, no main-loop pass over 20 ms. Measured: 0 lost samples at 20, 45, 400 (noisy and quiet) and 1000 ms;
  queue high-water input 2 / output 1; longest loop pass 0.8 ms; 14 lazy erases in the noisy run. At 2500 ms the store
  latches a fault (1 IMU sample lost) as expected; that is far outside any NOR erase specification.
  The numbers are written to `.pio/reset-integration.json`.
* Serial sequence: confirm without arming, arming warning, 30 s timeout, refusal while recording or exporting,
  reset, hidden `RECORD READ`, empty export, new recording; a latched fault refuses the reset until reboot.
* Power cut at 19 points of the real reset command, then reboot (old data intact, fail closed, or reset complete),
  and a repeated reset plus new recording from each.
* USB: 256 B FIFO, 31 B room, random room with console noise, and a partly sent status line before `TCB READ`
  give a byte-identical binary export. `DIAG ID` after a latched fault works when idle, waits when the flash is
  busy, and never splices into a half-sent fault line.
