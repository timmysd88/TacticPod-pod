"""GPS-only compile-time profile: production loop/session/store emulation, decoded by the reference decoder."""
import sys
sys.dont_write_bytecode=True
from native import ROOT,Native,compile
import json,struct
from tcb3_decode import decode_image
inc=('tests/recording','tests/flash_write','lib/TinyGPSPlus/src')
gps=(ROOT/'lib/TinyGPSPlus/src/TinyGPS++.cpp',)
elf=compile('tests/tcb3/gps_only_integration.cpp','tcb3-gps-only-tests',inc,gps)
names={0:'15 s GPS-only recording',1:'60 s recording with slow flash',2:'>20 ms stall trips the deadline watchdog',
       3:'IMU init failure does not block recording',4:'factory diagnostic wakes then re-powers the IMU; failure reported',
       5:'legacy RECORD START and IMU ON/OFF refused; IMU stays off',7:'short recording is retained'}
def run(case):
    m=Native(elf);code=m.call('gpsOnlyCase',case,limit=6000000000)
    info=struct.unpack('<24I',m.get('gpsOnlyInfo',96))
    if code:print(m.get('Serial',12000).split(b'\0',1)[0])
    assert code==0,(case,names.get(case),code,info)
    return m,info
for case in (0,1,2,3,4,5,7):
    m,info=run(case)
    if case in (4,5):print('PASS:',names[case],flush=True);continue
    image=bytes(m.m.mem_read(m.s['SPI'],65536));doc=decode_image(image);sessions=doc['sessions']
    assert sessions,case
    for s in sessions:
        md=s['metadata']
        assert md['imu_hz']==0 and md['imu_odr_hz']==0,md
        assert all(r['type_id']!=1 for r in s['records']),'fabricated IMU record'
        assert md['rmc_hz']==10 and md['gga_hz']==1,md
        assert md['accel_ug_per_lsb'] and md['gyro_udps_per_lsb']
    if case==2:
        f=sessions[0]['footer'];assert f and f['reason']==3 and f['missed']>=1,f
    else:
        s=sessions[0];assert s['status']=='complete' and not s['issues'] and s['footer']['reason']==0,s['status']
        assert s['footer']['committed'][0]==0 and not any(s['footer']['lost'])
        n=[sum(r['type_id']==k for r in s['records']) for k in (2,3)]
        assert n==[info[4],info[5]],(n,info)
    print('PASS:',names[case],flush=True)

# Compile-time selection: the default harness (100 Hz profile) must still declare and record the IMU.
default=compile('tests/tcb3/integration.cpp','tcb3-gps-only-default-profile',inc,gps)
m=Native(default);code=m.call('integration',0,limit=6000000000);assert code==0,code
s=decode_image(bytes(m.m.mem_read(m.s['SPI'],65536)))['sessions'][0]
assert s['metadata']['imu_hz']==100 and s['metadata']['imu_odr_hz']==104 and s['footer']['committed'][0]>1400,s['metadata']
print('PASS: default build still declares 100 Hz / 104 Hz ODR and records IMU observations',flush=True)
import re
ini=(ROOT/'platformio.ini').read_text();sections=dict(re.findall(r'^\[env:([^\]]+)\]\n(.*?)(?=^\[|\Z)',ini,re.S|re.M))
gps_only={k for k in sections if k.endswith('_gps_only')};assert gps_only=={'tacticpod_reusable_usb_gps_only','tacticpod_reusable_ble_gps_only','tacticpod_reusable_ble_50ma_gps_only'},gps_only
for k,v in sections.items():assert ('-DTACTICPOD_PROFILE_GPS_ONLY=1' in v)==(k in gps_only),k
print('PASS: only the explicit _gps_only environments select the GPS-only profile',flush=True)
