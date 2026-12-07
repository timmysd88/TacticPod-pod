import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tcb3'))
from native import Native,compile
elf=compile('tests/reusable/adc.cpp','battery-real-backend-tests',('tests/reusable/hw',))
for i,name in enumerate(('real-backend register sequencing','ADC timeout without blocking',
    'existing ADC owner','existing ADC IRQ owner','rail reading invalid',
    'VBUS independent of serial','operator calibration and arming',
    'burst trimmed mean rejects a wild conversion','noisy burst discarded',
    'untrusted status reports UNKNOWN and honest flags',
    'standby ADC services real conversions, trust warms, stale admission refuses',
    'standby low battery never admits recording',
    'old 50ms ADC pacing still times out and fails closed',
    'disarmed cell drains pending conversion and returns to normal idle pace')):
    m=Native(elf);code=m.call('adcCase',i);assert code==0,(name,code)
    print('PASS:',name,flush=True)

for i,name in enumerate(('advisory burst is isolated from protection',
    'advisory timeout is isolated', 'invalid advisory reading is isolated',
    'noisy advisory burst is isolated', 'VBUS cancels advisory burst',
    'VBUS refuses request', 'cancelled burst cannot publish',
    'armed protection retains normal cadence and trust',
    'already running burst cannot supply an advisory sample',
    'newly armed protection preempts an advisory burst',
    'awake advisory waits for the scheduled protection burst',
    'implausible conversion rejects the advisory burst')):
    m=Native(elf);code=m.call('advisoryAdcCase',i);assert code==0,(name,code)
    print('PASS:',name,flush=True)
