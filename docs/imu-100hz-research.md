# 100 Hz IMU research firmware

This branch defaults to `tacticpod_reusable_ble`: 100 Hz IMU recording with
10 Hz GPS, Bluetooth and USB downloads. It retains factory diagnostics, the
existing recording format and GPS charging/UART recovery. Do not publish this
research build as the normal production firmware.
The branch's workflow labels its artifacts `tacticpod-research-validation-*`;
it does not publish GitHub releases.

```powershell
git switch research/imu-100hz
pio run
pio run -e tacticpod_reusable_ble -t upload
```

Upload flashes the connected device and requires explicit authorisation.

To incorporate shared fixes, first preserve local changes, then merge main:

```powershell
git switch research/imu-100hz
git fetch origin
git merge origin/main
```

If `platformio.ini` conflicts, keep the research branch's
`default_envs = tacticpod_reusable_ble`, then complete the merge. Verify with
`pio project config` and `pio run`; do not merge the research default into main.
Keep research workflow runs separate from production-named artifacts.
