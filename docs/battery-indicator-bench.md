# Experimental battery indicator: bench validation

This reusable-firmware prototype is advisory only. Its nominal, uncalibrated
4020 mV and 3840 mV boundaries are experimental, not validated state-of-charge
or protection thresholds. Host tests do not establish electrical safety,
accuracy, brightness, battery runtime or acceptable standby current. Do not
deploy until the following work is separately authorised and reviewed.

After 30 continuous seconds without physical VBUS, an idle single short tap
requests a fresh battery-only sample. After the double-tap window, green means
at least 4020 mV, yellow at least 3840 mV, and red below 3840 mV; the colour
lasts three seconds. USB, recording, BLE, faults and busy states suppress or
cancel it. An unavailable or invalid reading produces no battery colour.
The existing `BAT STATUS` report includes the last advisory sample as
historical and untrusted; it is not reused for protection or a later display.

## Physical functional acceptance

On 7 December 2026, the pod owner reported that all 10 physical functional
acceptance tests for PR #31 passed on the test pod. Individual test results and
measurement records were not supplied here, so this report does not establish
which measurement-based checks below have been completed.

The previously reported intermittent GPS activity after upload and USB
transitions has not recurred and is currently not reproducible. This does not
establish the cause of the earlier observation or measure GPS power.

Battery percentage accuracy, electrical qualification, and standby current
measurements remain outstanding. The advisory thresholds and existing battery
protection configuration are unchanged.

## Remaining qualification checklist

- Establish board revision, battery and bootloader provenance; follow the
  approved safety procedure and [startup review](stock-board-battery-startup.md).
  Measure P0.14 and P0.31, supply rails and charge current across power-up,
  reset, USB insertion/removal, charging and relevant bootloader transitions.
  Verify P0.13 and P0.14 behaviour without changing charger control.
- Compare the nominal ADC reading with a calibrated multimeter at the battery
  over multiple voltages and several pods, after charge/load relaxation.
  Quantify divider, ADC, temperature and board-to-board errors.
- Test computer USB, wall charger, power bank, fully charged and USB-only
  operation. Confirm no battery indication on VBUS and immediate cancellation
  when it appears during a gesture, measurement or display. After removal and
  on battery-only boot, check the full 30-second quiet interval.
- Verify red, combined red/green yellow, and green colour and brightness; each
  indication lasts three seconds and returns to the current LED owner.
- Measure standby current with no interaction and during/repeatedly after taps;
  verify the pod returns to standby without waking GPS, IMU, BLE or flash.
- Perform controlled discharge across several pods, comparing voltage and
  actual remaining capacity around the proposed 80% and 50% boundaries.
  Measure recording runtime starting in each band and document uncertainty.
- Exercise short taps, bounce, double-tap BLE, held-at-boot, recording start,
  recording stop, faults and USB transitions; verify priority and isolation.

Passing these checks does not itself qualify unverified calibration for battery
protection or change existing protection configuration.
