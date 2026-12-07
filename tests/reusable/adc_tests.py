import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tcb3'))
from native import Native,compile
cases=('real-backend register sequencing','ADC timeout without blocking',
    'existing ADC owner','existing ADC IRQ owner','rail reading invalid',
    'VBUS independent of serial','operator calibration and arming',
    'burst trimmed mean rejects a wild conversion','noisy burst discarded',
    'untrusted status reports UNKNOWN and honest flags',
    'standby ADC services real conversions, trust warms, stale admission refuses',
    'standby low battery never admits recording',
    'old 50ms ADC pacing still times out and fails closed',
    'disarmed cell drains pending conversion and returns to normal idle pace')

advisory_cases=('advisory burst is isolated from protection',
    'advisory timeout is isolated', 'invalid advisory reading is isolated',
    'noisy advisory burst is isolated', 'VBUS cancels advisory burst',
    'VBUS refuses request', 'cancelled burst cannot publish',
    'armed protection retains normal cadence and trust',
    'already running burst cannot supply an advisory sample',
    'newly armed protection preempts an advisory burst',
    'awake advisory waits for the scheduled protection burst',
    'implausible conversion rejects the advisory burst')

for enabled in (False,True):
    extra=('-DTACTICPOD_EXPERIMENTAL_CHARGE_100MA=1',) if enabled else ()
    elf=compile('tests/reusable/adc.cpp',f'battery-real-backend-tests-{int(enabled)}',
                ('tests/reusable/hw',),extra)
    mode='100mA' if enabled else '50mA'
    code=Native(elf).call('chargingStartupCase')
    assert code==0,('runtime charging startup',mode,code)
    print('PASS:',mode,'runtime charging startup',flush=True)
    for symbol,names in (('adcCase',cases),('advisoryAdcCase',advisory_cases)):
        for i,name in enumerate(names):
            code=Native(elf).call(symbol,i);assert code==0,(mode,name,code)
            print('PASS:',mode,name,flush=True)
