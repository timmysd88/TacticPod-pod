# Experimental 100 mA charging configuration

`tacticpod_reusable_ble_experimental_100ma` is an opt-in **software-testing
artifact only**. Do not upload or use it for charging without separate
authorization and the electrical and battery qualification below. Existing
environments retain their nominal 50 mA selection.

The experimental build inherits reusable BLE and selects P0.13 OUTPUT LOW,
preloading its output latch LOW first. Both `initVariant()` and
`BatteryRuntime::begin()` use the same helper. The normal mode remains INPUT
without pulls. These are nominal charger settings, not measured battery
current. Standby does not change the setting. No runtime rate command exists.
P0.14 remains LOW-before-OUTPUT, and the P0.31 ADC and battery policy are
unchanged. Neither application setting controls power ramp, reset or DFU.
See [Seeed's charging guidance](https://wiki.seeedstudio.com/XIAO_BLE/#battery-charging-current).

## Qualification gates

- Identify the individual XIAO Sense board revision, fitted charger part and
  ISET network; verify the 4.2 V charger revision, component tolerances and
  installed bootloader. The published schematic is not proof of this assembly.
- Supplier-listed Soshine 602030 specifications are 300 mAh, 3.7 V nominal,
  4.2 V charging, 1.2 A maximum charging current and overcharge, overdischarge,
  overcurrent and short-circuit protection. These are not independently
  verified manufacturer limits. The advertised 4C maximum is unusually high;
  obtain the exact manufacturer's charging-current, voltage, temperature and
  protection specifications. Permitted charging temperature remains unknown.
- Establish safe limits for the exact cell, charger and enclosure. Verify
  battery, charger and enclosure temperatures and confirm whether a battery
  thermistor is actually connected; charger junction thermal regulation is not
  battery temperature protection. Evaluate USB source capacity and system load.
- Electrically qualify P0.13, P0.14, P0.31 and supply rails across startup,
  USB insertion/removal, reset and DFU. Application GPIO tests do not qualify
  the preceding core/bootloader interval or actual voltages.

## Proposed supervised comparison

After the ongoing experiment is finished, all gates are satisfied, and a
separate physical test is authorized, compare the existing 50 mA firmware with
the experimental build using comparable starting charge, ambient conditions,
enclosure and GPS/system load. Preserve existing recordings and identify both
firmware artifacts.

Use independently calibrated instrumentation to log signed net battery-lead
current, USB input current, battery-terminal voltage, battery surface, charger
and enclosure temperatures, elapsed time, charging taper and termination or
timer fault. Use the Lab battery diagnostic logger, if available, for its
timestamped voltage, validity, VBUS and cached GPS context; it cannot measure
current or temperature. Do not infer charging current from voltage rise.
Check USB insertion/removal, reset and DFU transitions, battery-only standby
consumption, battery indicator and recording, BLE and USB transfers. Preserve
the existing P0.14 safety and P0.31 ADC behaviour throughout.

Supervise continuously and stop on manufacturer-limit violations, abnormal
temperature, voltage or current, swelling, smell, damaged wiring or unexpected
behaviour. Establish numerical limits and a safe response with the cell
manufacturer and test operator before the test. A firmware build or host test
does not constitute physical safety approval.
