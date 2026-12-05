# Bluetooth download admission and validation

Status: implementation on `fix/ble-download-admission`; no pod flashing or merge.

## Confirmed root cause

The Bluetooth failure is a firmware-side pre-download workload, amplified by
the protocol timeout:

1. LIST succeeds using the fast provisional scanner. It reads reset/header/footer
   metadata and produces an exact candidate address range without traversing
   every data page.
2. The app sends VALIDATE for the selected provisional session.
3. The previous firmware discarded the fast candidate and switched to the full
   `Manifest` validator, starting at sector zero and validating prior recordings
   and unrelated pages before admitting the selected recording.
4. `bleService(16)` repeated that full work and slept/woke flash between cooperative
   foreground updates. A 77-minute or long-nearly-full-flash candidate could remain
   in VALIDATE beyond the app's 65-second command deadline.
5. No payload was received because the app correctly waits for VALIDATE completion
   before issuing GET.

This is not GPS wake or Bluetooth transport failure. The fast scanner and app
have already established the exact session identity, reset epoch and sector
boundaries. GPS state, flash ownership and flash deep power-down only affect
admission if they block the fast cache or GET; they do not require GPS wake.

## Correction

`bleBeginValidation()` now:

- Reuses the exact candidate already selected by LIST.
- Constructs the manifest entry immediately.
- Sets VALIDATION complete without a second sector-zero/full-flash pass.
- Leaves the existing strict TPX3/TCB3 CRC validation in the GET export and
  app import path.
- Preserves manifest identity, reset epoch and expected transfer boundaries.
- Invalidates this fast admission on cancel or invalidation.

The app has not changed. The existing 0x89 initial progress, 0x8a completion,
notification ACK, 65-second command protocol and 0x07/0x02 opcodes remain valid.
Corrupt or torn recording data is rejected by the GET/export and strict app
import after transfer, not by a speculative second pre-download flash scan.

## Preserved integrity

LIST's fast scanner still validates:

- Reset epoch and reset marker state.
- Session header/footer envelopes.
- Session/sector identity and continuation sequence.
- Footer accounting and incomplete-session handling.
- Candidate size and flash boundaries.

GET/export still:

- Wakes flash and rechecks status/JEDEC.
- Excludes active recording/flash/diagnostic owners.
- Exports only the selected session's exact address range.
- Emits existing TPX3 framing and CRC/page packet structure.
- Rejects transfer failures.

The app retains strict TPX3 and TCB3 import decoding and CRC/checksum checks.
No protocol-breaking change or app modification is required.

## Diagnostics

The existing serial BLE diagnostic queue now reports:

- `BLE validation: received/admitted ...`
- Session and reset epoch.
- Sector count.
- Flash/read/wake failures already report existing status/JEDC diagnostics.
- LIST/VALIDATE/GET ownership conflicts report existing `BLE flash:` lines.

The 176-byte BLE performance snapshot remains unchanged. No continuous
validation logging or periodic polling was added.

## Validation

Firmware:

- Latest-main 48-suite baseline was established before changes.
- Final feature run: **48/48 firmware suites pass**.
- Prompt admission cache suite passes.
- BLE transport suite passes.
- App read-only BLE download suite: **186/186 tests pass**.
- All **six firmware profile builds pass**.
- USB idle-GPS and automatic cold-boot GPS regressions remain passing.
- Manufacturing register remains unchanged and excluded from commits.

Emulator measurements are the only current timing evidence; no pod was flashed.
Physical 77-minute, 45-minute, 90-minute, multiple-session and nearly-full-flash
tests remain required.

## Remaining limitations

Long-recording progress is bounded by the existing 65-second app/connection
timeout only by prompt admission. Real flash throughput and physical BLE
notification ACK timing may still add transfer work.

If sector data is corrupt after fast discovery, transfer/import rejects it
instead of stopping before GET. This is incremental integrity, not a blind
download bypass.

Physical diagnostics should record LIST, VALIDATE, 0x89, 0x8a, GET and first
payload elapsed times. Serial BLE diagnostics and the performance snapshot
remain available without GPS wake.
