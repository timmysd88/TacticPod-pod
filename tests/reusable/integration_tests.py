import os,sys,json,struct,hashlib
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tcb3'))
from native import ROOT,Native,compile
from tcb3_decode import decode_packets,decode_image
seed=(ROOT/'tests/reusable/fixtures/physical-three-sessions.bin').read_bytes()
assert len(seed)==0x39000 and hashlib.sha256(seed).hexdigest()=='b9ad38d83ac27a61a79bf58cbbba68cc44a03d6dddeebcf287d9166eb76fb6f6'
# TACTICPOD_INTEGRATION_HARNESS=integration_gps_only reruns the lifecycle cases under the GPS-only profile.
harness=os.environ.get('TACTICPOD_INTEGRATION_HARNESS','integration')
GPS_ONLY=harness.endswith('gps_only')
elf=compile('tests/reusable/'+harness+'.cpp','reusable-'+harness.replace('_','-')+'-tests',
    ('tests/recording','tests/flash_write','lib/TinyGPSPlus/src'),(ROOT/'lib/TinyGPSPlus/src/TinyGPS++.cpp',))
def machine(data=seed):
    m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],data);return m
results=[]
for c,name in enumerate(('USB-only three consecutive bounded sessions','calibrated low drain and finalisation',
    'calibrated hard threshold finalisation','uncalibrated cell start refuses','hidden occupied initial sector faults',
    'insufficient capacity refuses before programming','power interruption and append recovery',
    'finalisation watchdog without flash slack','TIMER4 rollover','USB-only low phantom ignored','acquisition fault finalises and locks',
    'USB battery status while recording and export isolation','power interruption after a committed block','until-stop session ignores the timed cap and stops cleanly')):
    m=machine();code=m.call('reusableCase',c,limit=4000000000);assert code==0,(c,name,code)
    info=struct.unpack('<24I',m.get('reusableInfo',96))
    assert bytes(m.m.mem_read(m.s['SPI'],len(seed)))==seed
    if c in (0,1,2,8,9,11):
        image=bytes(m.m.mem_read(m.s['SPI'],info[0]));doc=decode_image(image);assert not doc['issues']
        assert [s['session_id'] for s in doc['sessions'][:3]]==[1,3,12]
        fresh=doc['sessions'][3:];assert len(fresh)==(3 if c==0 else 1)
        assert all(s['status']=='complete' and not s['issues'] and s['footer']['lost']==[0]*4 for s in fresh)
        raw=b''.join(s['raw'] for s in fresh);non_events=bytearray();at=0
        while at<len(raw):
            n=struct.unpack_from('<H',raw,at+2)[0]
            if raw[at]!=4:non_events+=raw[at:at+n]
            at+=n
        assert non_events==m.get('newWire',info[2])
        packets=m.get('usbBytes',info[6]);exported,issues=decode_packets(packets);assert not issues
        assert decode_image(exported)['sessions'][-1]['raw']==fresh[-1]['raw']
        for s in doc['sessions']:
            isolated=bytearray(b'\xff'*len(image))
            for a in s['sectors']:isolated[a:a+4096]=image[a:a+4096]
            d=decode_image(bytes(isolated));assert not d['issues'] and len(d['sessions'])==1 and d['sessions'][0]['raw']==s['raw']
        if c in (1,2):
            events=[r for r in fresh[0]['records'] if r['type_id']==4]
            assert any(r['code']==0x100 and r['argument']==(2 if c==1 else 3) for r in events)
            end=next(r for r in events if r['argument']==(2 if c==1 else 3))
            assert ((end['detail']>>32)<=3500 if c==1 else (end['detail']&0xffffffff)<=3300)
        if c==0:
            (ROOT/'.pio/reusable-example.tpx3').write_bytes(packets)
            (ROOT/'.pio/reusable-example.v2wire').write_bytes(b''.join(s['raw'] for s in doc['sessions']))
    if c in (6,12):
        interrupted=bytes(m.m.mem_read(m.s['SPI'],info[0]));assert interrupted[:len(seed)]==seed
        restarted=machine(interrupted);assert restarted.call('reusableCase',9,limit=4000000000)==0
        after=struct.unpack('<24I',restarted.get('reusableInfo',96));assert after[5]>58
        assert bytes(restarted.m.mem_read(restarted.s['SPI'],len(interrupted)))==interrupted
        doc=decode_image(bytes(restarted.m.mem_read(restarted.s['SPI'],after[0])))
        assert doc['issues'] and doc['sessions'][-1]['status']=='complete'
        if c==12:assert any(s['session_id']==58 and s['frames'] for s in doc['sessions'])
    results.append({'case':name,'metrics':info});print('PASS:',name,info,flush=True)

m=machine();code=m.call('reusableFull',limit=4000000000);assert code==0,('full termination',code)
info=struct.unpack('<24I',m.get('reusableInfo',96))
assert bytes(m.m.mem_read(m.s['SPI'],len(seed)))==seed
image=bytes(m.m.mem_read(m.s['SPI'],0x1000000))
decoded=decode_image(image[:0xfff000]);assert not decoded['issues']
session=decoded['sessions'][-1]
assert session['session_id']==info[3] and not session['issues']
assert session['footer']['reason']==1 and session['footer']['full']==1
assert session['footer']['lost']==[0,0,0,0] and session['raw']==m.get('newWire',info[2])
packets=m.get('usbBytes',info[6]);exported,issues=decode_packets(packets)
assert not issues and decode_image(exported)['sessions'][-1]['raw']==session['raw']

manifest_elf=compile('tests/reusable/manifest.cpp','reusable-full-manifest-tests')
ble=Native(manifest_elf);ble.put('nor',image)
assert ble.call('manifestBegin',0xfff000)==0
assert ble.call('manifestUpdate',100000,limit=4000000000)==1
assert not ble.call('manifestFailed') and ble.call('manifestCount')==4
assert ble.call('manifestEntry',3)==1
entry=struct.unpack('<21I',ble.get('entryData',84))
assert entry[0]==info[3] and entry[5]&3==3 and entry[6]==1
assert ble.call('exportEntry',3)==1
ble_packets=bytearray()
for _ in range(100000):
    n=ble.call('exportStep')
    if n:
        ble_packets.extend(ble.get('exportPacket',n));ble.call('exportRelease')
    if ble.call('exportDone'):break
else:raise AssertionError('BLE export did not finish')
ble_image,issues=decode_packets(bytes(ble_packets))
assert not issues and not ble.call('exportFailed')
ble_session=decode_image(ble_image)['sessions'][0]
assert not ble_session['issues'] and ble_session['footer']['reason']==1 and ble_session['raw']==session['raw']
ble_elf=compile('tests/reusable/ble_cache.cpp','reusable-full-ble-tests',
    ('tests/recording','tests/flash_write','lib/TinyGPSPlus/src'),(ROOT/'lib/TinyGPSPlus/src/TinyGPS++.cpp',))
transport=Native(ble_elf);transport.call('reusableInit');transport.m.mem_write(transport.s['SPI'],image)
code=transport.call('cacheFullDownloadCase',limit=4000000000);assert code==0,('BLE full download',code)
length=transport.word('usbSize')
actual_ble_image,issues=decode_packets(transport.get('usbBytes',length))
assert not issues and decode_image(actual_ble_image)['sessions'][0]['raw']==session['raw']
print('PASS: Full termination drains pending queues; strict manifest, USB and BLE export decode',info,flush=True)
(ROOT/'.pio/reusable-integration.json').write_text(json.dumps(results,indent=2)+'\n')
