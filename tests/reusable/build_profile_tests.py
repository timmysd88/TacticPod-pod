"""Verify resolved firmware profiles and production artifact selection."""
import json
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
production = "tacticpod_reusable_ble_gps_only"
research = "tacticpod_reusable_ble"
assert len(sys.argv) == 2 and sys.argv[1] in (production, research), (
    "Pass the expected default BLE environment"
)
config = dict(json.loads(subprocess.check_output(
    ["pio", "project", "config", "--json-output"], cwd=root, text=True
)))
default = dict(config["platformio"])["default_envs"]
assert default == [sys.argv[1]], (default, sys.argv[1])

def flags(name):
    return set(dict(config["env:" + name])["build_flags"])

gps = "-DTACTICPOD_PROFILE_GPS_ONLY=1"
ble = "-DTACTICPOD_BLE=1"
reusable = "-DTACTICPOD_REUSABLE=1"
charge_50 = "-DTACTICPOD_CHARGE_50MA=1"
for name in ("tacticpod_reusable_usb", research, "tacticpod_reusable_ble_50ma"):
    assert gps not in flags(name), name
for name in ("tacticpod_reusable_usb_gps_only", production,
             "tacticpod_reusable_ble_50ma_gps_only"):
    assert {gps, reusable} <= flags(name), name
assert ble not in flags("tacticpod_reusable_usb_gps_only")
assert ble in flags(production)
assert {ble, charge_50} <= flags("tacticpod_reusable_ble_50ma_gps_only")
assert {ble, reusable} <= flags(research)

workflow = (root / ".github" / "workflows" / "firmware-build.yml").read_text()
for generated in ("dist/", ".pio/build.log", ".pio/ble-build.log", ".pio/tests.log"):
    assert subprocess.run(
        ["git", "check-ignore", "-q", "--no-index", generated], cwd=root
    ).returncode == 0, generated
assert workflow.count('if (git status --porcelain) { git status --short; throw') == 2
for variable, source, destination in (
    ("build", "tacticpod_reusable_usb_gps_only", "tacticpod_reusable_usb"),
    ("ble", production, "tacticpod_reusable_ble"),
    ("fallback", "tacticpod_reusable_ble_50ma_gps_only", "tacticpod_reusable_ble_50ma"),
):
    assert f"${variable} = '.pio/build/{source}'" in workflow
    loop = re.search(rf"foreach \(\$f in [^\n]+\) \{{[^\n]+dist/{destination}-\$f", workflow)
    assert loop and f'if (-not (Test-Path "${variable}/$f")) {{ throw' in loop.group()
    assert f"pio run -e {source}" in workflow or source in re.search(
        r"pio run -e tacticpod_reusable_usb_gps_only[^\n]+", workflow
    ).group()

production_upload = workflow.split("name: tacticpod-firmware-${{ github.sha }}")[0]
production_upload = production_upload.rsplit("- uses: actions/upload-artifact@v4", 1)[1]
assert ("if: ${{ success() && github.event_name == 'workflow_dispatch' && "
        "github.ref == 'refs/heads/main' }}") in production_upload
assert "name: tacticpod-validation-${{ github.sha }}" in workflow
print("PASS: default profile, explicit IMU/GPS profiles and main-only production artifact policy")
