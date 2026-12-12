"""GPS-only compile-time profile regression: new GPS-only cases plus the PR #38 recovery and lifecycle suites rerun under it."""
import os,subprocess,sys
from pathlib import Path
root=Path(__file__).resolve().parents[2]
runs=((('tests/tcb3/gps_only_tests.py',),{}),
      (('tests/reusable/idle_power_tests.py',),{'TACTICPOD_IDLE_POWER_HARNESS':'idle_power_gps_only_integration'}),
      (('tests/reusable/integration_tests.py',),{'TACTICPOD_INTEGRATION_HARNESS':'integration_gps_only'}),
      (('tests/reusable/gps_only_sustained_tests.py',),{}))
for (script,),extra in runs:
    print('RUN',script,extra or '',flush=True)
    result=subprocess.run([sys.executable,script],cwd=root,env={**os.environ,**extra})
    if result.returncode:sys.exit(result.returncode)
print('PASS: GPS-only profile suite')
