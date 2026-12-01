# Flash startup resilience: paused work

Status as of 2026-12-01: **implementation not started**. This is a checkpoint,
not a completed or hardware-qualified firmware change.

## Repository and builds

- Branch: `feature/flash-startup-resilience`, created from `origin/main` at
  `0ee9a80682f8acb39369adc52f1e317b6f3a38b3`.
- The worktree was clean before this document; no firmware source was changed.
- Baseline PlatformIO builds succeeded:
  - `seeed_xiao_nrf52840_sense`: RAM 119,088 bytes; flash 181,384 bytes.
  - `tacticpod_reusable_usb`: RAM 123,572 bytes; flash 239,288 bytes.
  - `tacticpod_reusable_ble`: RAM 148,168 bytes; flash 356,020 bytes.
- No device was accessed or firmware uploaded during implementation work.
  Previous hardware qualification closed its serial connection.

## Baseline tests

The umbrella runner passed GPS, recording, flash-write, recorder-v2,
storage-benchmark, compact, compact decoder and compact timing tests, then
stopped at the **pre-existing** compact resource limit: static RAM was 119,088
bytes against the 119,000-byte limit. Do not change the limit to conceal this.

An independent baseline run passed TCB3 unit, integration, console, sustained,
long integration, first-write, append 30 s, movement 120 s and movement-controls
tests; flash-identity, recording erase-review, reusable policy, store and reset
tests also passed. The reusable reset-integration test was interrupted; its
partial log contains passes, but the suite has **not** been confirmed complete.
All subsequent baseline suites remain unverified. The test process was stopped
when the previous turn was interrupted; no task test process remains running.

The baseline logs are local, not committed:
`.pio/reusable-regression-logs/` and
`C:\Users\timot\.copilot\session-state\b59a8d5d-912a-432d-b97f-77200ce92add\files\flash-baseline-regressions`.

## Audit findings and safety notes

- Startup asserts CS inactive, starts SPI in mode 0 at 1 MHz, and releases
  reusable-build flash from deep power-down with `0xAB` and a 100 us wait.
  There is no explicit VCC settling interval before the release.
- JEDEC qualification reads five times but stops on the first invalid,
  unsupported or inconsistent read; a startup identification failure latches
  the legacy recorder fault. Later read-only diagnostic success does not clear
  that fault.
- XTX `0B4018` is currently admitted by JEDEC; Winbond `EF4018` additionally
  requires repeated compatible SFDP. Preserve manufacturer-specific write
  protection rules. Verify any proposed new XTX SFDP policy against supported
  devices and actual hardware evidence before introducing it.
- Winbond W25Q128FV Rev I section 9.3 specifies `tVSL` 20 us and `tPUW` 5 ms;
  section 9.6 specifies `tRES1` maximum 3 us. An XTX XT25F128F datasheet
  specifies `tVSL` 100 us; exact XT25F128B timing still needs verification.
  A software wait cannot prove VCC is valid or keep CS high during bootloader
  execution; review rail and CS waveforms and the need for an external pull-up.
- `Tcb3::Store::begin()` is **not** a read-only recovery validator: with a reset
  epoch, its probe can lazily erase a stale sector. `Tcb3::Manifest` is read-only
  but skips some legacy content and can stop at an epoch boundary. Recovery must
  fail closed on ambiguous, interrupted or corrupt contents and must not assume
  this manifest validates the entire flash.
- The previous pod eventually passed 20 identification checks and three
  recording/download checks after a normal restart. The underlying intermittent
  fault, cold-start electrical timing, and physical battery-powered standby are
  not established by those tests.
- Hardware transcripts and the previous audit are in the session state:
  `C:\Users\timot\.copilot\session-state\b59a8d5d-912a-432d-b97f-77200ce92add\files`.
  Relevant files include `flash-baseline-transcript.txt`,
  `flash-after-restart-transcript.txt`, `flash-20-checks.txt`,
  `flash-usb-idle-rechecks.txt` and `recording-qualification-{1,2,3}.json`.
  XTX SFDP evidence is in `logs/phase3b4-hardware/`.

## Original implementation requirements

1. Preserve local changes; work from latest fetched `origin/main` on
   `feature/flash-startup-resilience`. Run relevant regression baselines and
   review the completed audit and hardware transcripts before source changes.
2. Implement shared, bounded flash startup qualification: keep CS inactive
   during initialization, preserve GPIO mapping and SPI configuration, add a
   conservative datasheet-backed power-up settle, retain `0xAB` and sufficient
   wake delay, retry complete identification with bounded spacing, attempts and
   overall deadline. Preserve manufacturer-specific qualification and support
   XTX `0B4018` and Winbond `EF4018`; reject invalid, unsupported or
   inconsistent responses rather than bypassing checks.
3. Recover only transient identification faults before the initial storage
   scan. Require exclusive flash ownership, stable supported identification,
   complete read-only storage rescan, valid geometry and recorder readiness;
   preserve existing recordings and original fault history, and never auto-start
   recording. Keep write, erase, interrupted-operation, ambiguous-storage and
   integrity faults latched.
4. Report first and final raw JEDEC, attempt count, qualification duration, raw
   status registers, original fault, recovery outcome and recorder readiness.
   `FACTORY DIAG`, `DIAG ID`, `RECORD STATUS` and `TCB STATUS` must distinguish
   communication from readiness; repeated invalid IDs are not qualification.
5. Qualification and recovery must never issue WREN, program, erase, status
   writes, software reset, `RECORD RESET` or lazy erase. Preserve recording
   formats, layout and download protocols.
6. Add tests for normal Winbond and XTX, one and multiple transient failures,
   persistent zero and FF, unsupported or inconsistent identities, invalid
   SFDP, BUSY/WEL, valid pre-scan recovery, refusal after write/erase faults,
   recording preservation, ownership conflicts, standby/wake and USB/BLE
   download compatibility. Use storage canaries and command traces to prove
   qualification and recovery do not mutate flash. Run relevant existing suites
   and build `tacticpod_reusable_ble`.
7. Prepare a hardware qualification procedure for application-only DFU, normal
   restart, cold boot, battery startup, repeated standby/wake, recording and
   download integrity, and existing-recording preservation.
8. Once implementation and validation are complete, commit and push and open a
   pull request. Report root weaknesses, changed files, exact timings and retry
   policy, safeguards, tests, build size changes and remaining hardware work.
   Do not merge or deploy. **Do not upload to any pod without approval.**

## Resume

1. Check status and fetch `origin/main` without overwriting local work. Re-run
   the interrupted reset-integration baseline and the remaining relevant
   suites, recording the existing resource-budget failure separately.
2. Finish the safe recovery design, including a complete fail-closed read-only
   validation of all relevant occupied, legacy, reset-epoch and ambiguous
   storage; establish exclusive ownership and prevent any lazy-erase path.
   Verify datasheet assumptions and the supported XTX compatibility policy.
3. Implement qualification, safe recovery and reporting; add the requested
   focused tests and hardware procedure.
4. Run relevant regressions and build the production BLE environment, compare
   its size with the baseline, review the changes, and only then create a PR.
   Hardware qualification and any upload require separate approval.
