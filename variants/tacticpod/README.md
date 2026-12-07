# Reusable-build startup correction

`env:tacticpod_reusable_usb` selects this project-owned variant directory;
the reusable BLE production and 50 mA fallback environments inherit it. Other
environments select the vendor variant. The variant name, board ID, header/pin
map, QSPI CS and LED defaults are unchanged.

Copied from `framework-arduinoadafruitnrf52-seeed` **1.10101.0**,
`variants/Seeed_XIAO_nRF52840/`. Original SHA-256:

| File | SHA-256 |
| --- | --- |
| variant.cpp | `e4293e433980627dfe871a5c46115462774ec36a4efbf61fd1f025e7c66dab90` |
| variant.h | `a74818f54005de7f6002b6e2b143686edb9d99a6b98411f469a50960c9d31a0d` |

The executable change replaces P0.14 OUTPUT/HIGH with LOW-latch preload followed
by OUTPUT. Production USB/BLE builds configure P0.13 LOW-before-OUTPUT for the
nominal 100 mA selection. The BLE fallback leaves it INPUT/no-pull for nominal
50 mA. Variant and runtime use the same configuration helper. A compile-time
guard rejects use without the reusable profile. Vendor package files and
bootloader are not patched.
Review upstream changes before updating this copy.

This runs after core `init()`, before scheduler/tasks/USB/setup. It cannot control
power ramp, reset, bootloader, constructors or preceding core OUTSET. It does
**not** clear battery connection. See
[battery-startup-safety.md](../../docs/battery-startup-safety.md) and
[charging-configuration.md](../../docs/charging-configuration.md).
