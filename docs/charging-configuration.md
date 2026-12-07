# Reusable charging-current configuration

The reusable production environments `tacticpod_reusable_usb` and
`tacticpod_reusable_ble` select nominal 100 mA charging: P0.13 is driven LOW,
with the output latch cleared before OUTPUT is enabled. The selectable
`tacticpod_reusable_ble_50ma` fallback leaves P0.13 as INPUT without pulls for
nominal 50 mA. `initVariant()` and `BatteryRuntime::begin()` share the same
implementation. P0.14 remains LOW-before-OUTPUT, P0.31 ADC setup and battery
protection/calibration policy are unchanged, and no runtime charge-rate command
exists. See [Seeed's charging guidance](https://wiki.seeedstudio.com/XIAO_BLE/#battery-charging-current).

The historical `seeed_xiao_nrf52840_sense` and `tcb3_*` environments retain the
vendor variant and its nominal 50 mA P0.13 INPUT/no-pull selection. The
`FACTORY DIAG` firmware line reports `charge_current_nominal_mA`; this is the
firmware's selected nominal mode, not a measurement of battery current.

## Compatibility and rollback

The production USB and BLE environment names, USB/BLE package paths, and
production artifact filenames are unchanged. Existing upload workflows can
continue to consume the production artifacts; no Lab or web-app protocol change
is required. CI also publishes a separately named 50 mA BLE artifact.

For BLE rollback or comparison, build `tacticpod_reusable_ble_50ma` and verify
its artifact hash before any separately authorized upload. This fallback is
BLE-only. For a USB rollback, retrieve and hash-verify the last approved 50 mA
USB release artifact; do not use the BLE artifact as a substitute. If that
artifact is unavailable, stop and request a reviewed USB fallback rather than
improvising a build. No firmware should be uploaded or deployed without
independent authorization.

## Qualification gates

- Identify the individual XIAO Sense board revision, fitted charger part,
  current-programming resistor network, component tolerances and installed
  bootloader. The published schematic is not proof of this assembly.
- Supplier-listed Soshine 602030 specifications are 300 mAh, 3.7 V nominal,
  4.2 V charging, 1.2 A maximum charging current and overcharge, overdischarge,
  overcurrent and short-circuit protection. These are not independently
  verified manufacturer limits. The advertised 4C maximum is unusually high;
  obtain the exact manufacturer's charging-current, voltage, temperature and
  protection specifications. Permitted charging temperature remains unknown.
- Establish safe limits for the exact cell, charger and enclosure. Verify
  battery, charger and enclosure temperatures and confirm whether a battery
  thermistor is connected. Charger junction thermal regulation is not battery
  temperature protection. Evaluate USB-source capacity and parallel system
  load.
- As a simplified linear-charger estimate, at 5 V USB input and 3.0 V battery
  voltage, the charger pass-element dissipation is about 0.10 W at 50 mA and
  0.20 W at 100 mA. At 4.2 V battery voltage, these estimates are about
  0.04 W and 0.08 W. These are not measurements or guaranteed worst-case
  values; actual input voltage, charge current, IC thermal regulation,
  quiescent loss and enclosure temperature must be measured.
- Qualify P0.13, P0.14, P0.31 and supply rails across startup, USB
  insertion/removal, reset and DFU. Application GPIO tests do not qualify the
  preceding core/bootloader interval or actual voltages. Verify pre-charge,
  termination and safety-timer behavior on the fitted charger revision.

## Owner-reported observations and measured results

The owner reported that the 50 mA Lab logger run produced 80 diagnostic
samples: 38 fresh and 42 stale, with no firmware-invalid samples; battery and
GPS readings became stale together. The owner later reported similar graph gaps
during a 100 mA run. These are observations of diagnostic-sample freshness,
not measurements of charging current, battery/charger/enclosure temperature,
charge duration, capacity, taper or full-cycle termination.

No independently measured charge-current, temperature, electrical
qualification or complete-cycle termination results are available. The stale
sample counts must not be used to infer charging performance or safety.

## Supervised physical comparison

Only after the ongoing Lab experiment is finished, all qualification gates are
satisfied, and a separate physical test is authorized, compare the existing
50 mA baseline against the production 100 mA build under comparable starting
charge, ambient conditions, enclosure and GPS/system load. Record artifact
hashes; do not change production firmware on a connected pod as part of this
software change.

Use calibrated instrumentation to log signed net battery-lead current, USB
input current, battery-terminal voltage, battery surface temperature, charger
IC and enclosure temperatures, elapsed time, charging taper, termination and
any timer fault. Use the Lab diagnostic logger for timestamped voltage,
validity, VBUS and cached GPS context only; it cannot measure current or
temperature. Do not infer actual battery current from voltage rise.

Check GPS power state and system load, USB insertion/removal, reset and DFU
behavior, battery-only standby consumption, battery indicator behavior,
recording, and BLE/USB transfers. Supervise continuously and stop on
manufacturer-limit violations, abnormal temperature, voltage or current,
swelling, odor, damaged wiring or unexpected behavior. Establish numerical
limits and a safe response with the cell manufacturer and test operator before
testing. A firmware build or host test is not physical safety approval.
