"""90-minute emulated GPS-only recording through the production loop, compressor and store; decoded in full."""
import sys,struct,time
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tcb3'))
from native import ROOT,Native,compile
from tcb3_decode import decode_image
seed=(ROOT/'tests/reusable/fixtures/physical-three-sessions.bin').read_bytes()
elf=compile('tests/reusable/integration_gps_only.cpp','reusable-gps-only-sustained',
    ('tests/recording','tests/flash_write','lib/TinyGPSPlus/src'),(ROOT/'lib/TinyGPSPlus/src/TinyGPS++.cpp',))
m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],seed)
t=time.time();code=m.call('gpsOnlySustainedCase',limit=400000000000);wall=time.time()-t
info=struct.unpack('<16I',m.get('gpsOnlySustainedInfo',64))
if code:print(m.get('Serial',30000)[8:].split(b'\0',1)[0].decode('utf-8','replace')[-600:])
assert code==0,(code,info)
end=info[0];image=bytes(m.m.mem_read(m.s['SPI'],end));assert image[:len(seed)]==seed
doc=decode_image(image);fresh=doc['sessions'][-1]
md=fresh['metadata'];f=fresh['footer']
assert md['imu_hz']==0 and md['imu_odr_hz']==0 and md['rmc_hz']==10 and md['gga_hz']==1
assert fresh['status']=='complete' and not fresh['issues'] and f['reason']==0 and not any(f['lost']) and f['missed']==0
assert f['committed']==[0,54000,5400,f['committed'][3]],f['committed']
assert not any(r['type_id']==1 for r in fresh['records'])
assert info[7]==0 and info[8]==0 and info[10]==0 and info[11]==0 # no IMU reads, IMU stays off, no flash violations
size=end-len(seed)
remaining_at_half=(4038//2)*4096  # smallest supported 16 MiB recording window, no reset marker
assert size<=remaining_at_half,(size,remaining_at_half)
print('PASS: 90-minute synthetic recording fits in %d bytes remaining at 50%% occupancy (used %d bytes)'%(remaining_at_half,size))
print('PASS: 90 min GPS-only: rmc=%d gga=%d imu=0 events=%d frames=%d flash_bytes=%d (%.1f KiB/min) max_block_ms=%d max_service_us=%d emulation=%.0fs'%(
    f['committed'][1],f['committed'][2],f['committed'][3],len(fresh['frames']),size,size/90/1024,info[3],info[5],wall))
