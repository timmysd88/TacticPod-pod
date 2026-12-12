"""Off-device production protocol/ADC integration; never opens a serial device."""
from pathlib import Path
import os,struct,sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tcb3'))
from native import Native,compile,ROOT
from tcb3_decode import decode_image,decode_packets
elf=compile('tests/reusable/gps_power.cpp','gps-power-tests')
names=('normal 38400 wake','9600 RAM-only baud recovery with lost ACK','missing receiver bounded failure',
       'unsupported firmware fails closed','wrong baud readback fails closed','baud NAK fails closed',
       'short TX fails closed','stuck DMA bounded failure','missing readback fails closed',
       'wrong layer/key cannot verify wake','golden PMREQ packet','timer wrap','repeated wake cycles')
for c,name in enumerate(names):
    m=Native(elf);code=m.call('powerCase',c);assert code==0,(name,code)
    print('PASS:',name,flush=True)
# The GPS-only runner selects the compile-time profile harness; the default stays the 100 Hz production build.
harness=os.environ.get('TACTICPOD_IDLE_POWER_HARNESS','idle_power_integration')
elf=compile('tests/reusable/'+harness+'.cpp',harness.replace('_','-'),
            ('tests/recording','tests/flash_write','lib/TinyGPSPlus/src'),
            (ROOT/'lib/TinyGPSPlus/src/TinyGPS++.cpp',))
if harness.endswith('gps_only_integration'):
    # GPS-only profile: after every successful case the IMU must have stayed powered down and never been read.
    _call=Native.call
    def call(self,name,arg=0,limit=2000000000):
        result=_call(self,name,arg,limit)
        if result==0 and isinstance(name,str) and name.endswith('Case') and name!='powerCase':
            assert _call(self,'gpsOnlyImuQuiet')==1,('IMU not quiet',name,arg)
        return result
    Native.call=call
seed=(ROOT/'tests/reusable/fixtures/physical-three-sessions.bin').read_bytes()
names=('actual PMREQ, flash sleep and full profile admission','factory baud and lost RAM profile recovery',
       'failed wake blocks capture, explicit retry recovers','baud rejection blocks capture, explicit retry recovers',
       'admission/recording/export/reset/identity owners refuse standby','RAW diagnostic refuses standby','stuck sleep TX rolls back flash sleep',
       'short sleep TX rolls back flash sleep','deliberate preparation after a sleeping MCU reset wakes GPS safely',
       'repeated sleep/wake preserves idle and stored prefix','unidentified firmware refuses PMREQ',
       'UART recovery excludes competing diagnostics',
       'stale one-byte DMA completion cannot mask a stuck wake TX',
       'boot wake recovery respects a latched UART diagnostic fault',
       'USB connect from standby keeps GPS asleep and admits TCB READ; record after download',
       'USB charging with port closed runs no periodic GPS audits; download admitted immediately',
       'manual GPS 10HZ TEST/RESTORE/CONFIG/SCAN refuse TCB READ with export conflict',
       'diagnostics muted during repeated, interrupted and reconnected downloads')
seed_doc=decode_image(seed+b'\xff'*(-len(seed)%4096))
cases=list(enumerate(names))+[(c+64,names[c]) for c in range(14,len(names))]
for c,name in cases:
    chip='Winbond' if c&64 else 'XTX'
    m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],seed)
    code=m.call('idlePowerCase',c,limit=4000000000)
    if code:print(m.get('Serial',30000)[8:].split(b'\0',1)[0].decode('utf-8','replace'))
    assert code==0,(chip,name,code)
    assert bytes(m.m.mem_read(m.s['SPI'],len(seed)))==seed
    assert bytes(m.m.mem_read(m.s['SPI']+0xfff000,4096))==b'\xa5'*4096
    if c&63>=14:
        info=struct.unpack('<8I',m.get('downloadInfo',32))
        data=m.get('usbBytes',m.word('usbSize'));assert len(data)==info[0]
        image,issues=decode_packets(data);assert not issues
        # Every exported page is byte-identical to the emulated flash contents.
        flash=bytes(m.m.mem_read(m.s['SPI'],len(image)));assert image==flash
        sessions=decode_image(image)['sessions']
        assert [s['raw'] for s in sessions[:len(seed_doc['sessions'])]]==[s['raw'] for s in seed_doc['sessions']]
        if c&63==14:
            # Admitted on the first TCB READ after USB connect, without a GPS wake.
            assert info[5]<=50,info[5]
            print('  admission %d ms after USB connect'%info[5],flush=True)
        if c&63==15:assert info[2]==0
        if c&63==17:assert info[3]==2 and 0<info[4]<info[0]
        print('  export',info[0],'bytes,',len(sessions),'sessions; checksum %08x'%info[1],flush=True)
    print('PASS:',name+(' [%s]'%chip if c>=14 else ''),flush=True)
usb_cases=((0,'USB connected during awake idle'),(1,'standby, cached commands, downloads and repeated cable cycles'),
           (2,'USB MCU reset preserves sleeping GPS'),(3,'USB cold power-on identifies and suspends awake GPS'),
           (4,'USB connection/disconnection during active recording'),(5,'button recording after USB disconnection'),
           (6,'USB connection during deliberate GPS preparation'),(7,'TCB START from USB-deferred boot'))
usb_cases+=tuple((16+i,'explicit '+name+' from deferred USB boot') for i,name in
                 enumerate(('GPS RAW','GPS RATE','GPS SCAN','GPS CONFIG','GPS 10HZ TEST','GPS RESTORE','UART LOOPBACK TEST')))
usb_cases+=((23,'queued GPS diagnostic fails explicitly when receiver is missing'),)
for chip in (0,64):
    for c,name in usb_cases:
        m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],seed)
        code=m.call('usbIdleCase',c+chip,limit=4000000000)
        if code:print(m.get('Serial',30000)[8:].split(b'\0',1)[0].decode('utf-8','replace'))
        assert code==0,(name,'Winbond' if chip else 'XTX','line',code)
        assert bytes(m.m.mem_read(m.s['SPI'],len(seed)))==seed
        assert bytes(m.m.mem_read(m.s['SPI']+0xfff000,4096))==b'\xa5'*4096
        if m.word('usbSize'):
            image,issues=decode_packets(m.get('usbBytes',m.word('usbSize')));assert not issues
            assert image==bytes(m.m.mem_read(m.s['SPI'],len(image)))
            sessions=decode_image(image)['sessions']
            assert [s['raw'] for s in sessions[:len(seed_doc['sessions'])]]==[s['raw'] for s in seed_doc['sessions']]
            assert all(not s['issues'] for s in sessions)
        print('PASS:',name,'[Winbond]' if chip else '[XTX]',flush=True)
boot_cases=('battery cold boot suspends awake GPS without a fix/profile',
            'USB cold boot suspends awake GPS without a fix/profile',
            'MCU reset preserves sleeping GPS without TX',
            'factory-baud autonomous startup is suspended',
            'missing GPS remains unknown without TX',
            'silent awake GPS remains unknown without TX',
            'unsupported firmware receives no PMREQ',
            'unsupported protocol receives no PMREQ',
            'bad passive checksum does not authorize TX',
            'recording preempts boot and later sleeps normally',
            'download during boot preserves baseline bytes and checksum',
            'USB unplug during boot does not cancel safe suspension',
            'repeated sleeping resets and timer wrap never transmit',
            'recording after unplug verifies profile and returns to sleep',
            'explicit GPS CONFIG preempts boot suspension',
            'isolated UART loopback preempts boot without GPS wake',
            'RX start timeout fails closed and preserves USB download',
            'RX stop timeout fails closed and preserves USB download',
            'RX flush timeout fails closed and preserves USB download',
            'stale DMA amount cannot verify stuck boot TX',
            'TX stop timeout fails closed and preserves USB download',
            'unresponsive MON-VER remains unknown without PMREQ',
            'disabled output causes no active fallback',
            'cached USB commands during boot never transmit to GPS',
            'repeated cable changes during boot do not start recording',
            'late normal-baud autonomous startup is suspended',
            'unexpected baud remains unknown without TX',
            'checksum-valid empty/unknown sentence cannot authorize TX',
            'late factory-baud startup caught in second passive window',
            'startup after the passive window remains unknown without TX',
            'continued valid NMEA after PMREQ is reported without retry',
            'invalid bytes after PMREQ remain unknown')
for chip in (0,64):
    for c,name in enumerate(boot_cases):
        m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],seed)
        code=m.call('bootSleepCase',c+chip,limit=4000000000)
        if code:print(m.get('Serial',30000)[8:].split(b'\0',1)[0].decode('utf-8','replace'))
        assert code==0,(name,'Winbond' if chip else 'XTX','line',code)
        assert bytes(m.m.mem_read(m.s['SPI'],len(seed)))==seed
        assert bytes(m.m.mem_read(m.s['SPI']+0xfff000,4096))==b'\xa5'*4096
        if m.word('usbSize'):
            image,issues=decode_packets(m.get('usbBytes',m.word('usbSize')));assert not issues
            assert image==bytes(m.m.mem_read(m.s['SPI'],len(image)))
            assert all(not s['issues'] for s in decode_image(image)['sessions'])
        info=struct.unpack('<4I',m.get('bootInfo',16))
        print('  boot completed %d ms; RX %d bytes; MON-VER %d; PMREQ %d'%info,flush=True)
        print('PASS:',name,'[Winbond]' if chip else '[XTX]',flush=True)
verify_cases=('silence after normal standby request', 'continued NMEA after normal request',
              'invalid output after normal request', 'recording preempts passive verification',
              'USB transitions and cached Lab commands during verification',
              'passive UART shutdown fault quarantines ownership without blocking READ')
for c,name in enumerate(verify_cases):
    m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],seed)
    code=m.call('passiveVerifyCase',c,limit=4000000000)
    if code:print(m.get('Serial',30000)[8:].split(b'\0',1)[0].decode('utf-8','replace'))
    assert code==0,(name,'line',code)
    assert bytes(m.m.mem_read(m.s['SPI'],len(seed)))==seed
    assert bytes(m.m.mem_read(m.s['SPI']+0xfff000,4096))==b'\xa5'*4096
    print('PASS:',name,flush=True)
charging_cases=('sleeping GPS sends no commands', 'immediate activity is suspended',
                'delayed activity is suspended', 'charger cycling recovers',
                'RX stop fault quarantines and USB READ works',
                'recording preempts charging observation', 'unplug cancels observation',
                'recovery attempts are bounded', 'TX stop fault quarantines and USB READ works',
                'invalid receiver checksums send no commands', 'no periodic battery-only observation',
                'recording preempts receiver identification',
                'USB READ preempts charging observation')
for c,name in enumerate(charging_cases):
    m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],seed)
    code=m.call('chargingWatchCase',c,limit=4000000000)
    assert code==0,(name,'line',code)
    assert bytes(m.m.mem_read(m.s['SPI'],len(seed)))==seed
    if c in (4,8,12):
        image,issues=decode_packets(m.get('usbBytes',m.word('usbSize')))
        assert not issues and image==bytes(m.m.mem_read(m.s['SPI'],len(image)))
        sessions=decode_image(image)['sessions']
        assert [s['raw'] for s in sessions]==[s['raw'] for s in seed_doc['sessions']]
    print('PASS: charging observer',name,flush=True)
m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],seed)
assert m.call('chargingFrameClockCase',limit=4000000000)==0
print('PASS: delayed PMREQ across callback clock tick',flush=True)
tx_cases=('MON-VER timeout and safe retry','PMREQ timeout and safe retry',
          'short MON-VER and safe retry','short PMREQ and safe retry',
          'missing TXSTOPPED quarantines and USB READ works',
          'missing ENDTX after STOPTX quarantines and USB READ works',
          'TX retries respect cooldown and cap','recording preempts in-flight TX',
          'USB READ after safe TX failure','late TX and stop acknowledgement before service')
for c,name in enumerate(tx_cases):
    m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],seed)
    code=m.call('chargingTxFailureCase',c,limit=4000000000)
    if code:print(m.get('Serial',30000)[8:].split(b'\0',1)[0].decode('utf-8','replace'))
    assert code==0,(name,'line',code)
    assert bytes(m.m.mem_read(m.s['SPI'],len(seed)))==seed
    if c in (4,5,8):
        image,issues=decode_packets(m.get('usbBytes',m.word('usbSize')))
        assert not issues and image==bytes(m.m.mem_read(m.s['SPI'],len(image)))
    print('PASS: charging observer',name,flush=True)
m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],seed)
code=m.call('chargingReconnectCyclesCase',limit=4000000000)
assert code==0,('20 USB recoveries and phase cancellations','line',code)
assert bytes(m.m.mem_read(m.s['SPI'],len(seed)))==seed
print('PASS: 20 USB recoveries plus disconnects in five observer phases',flush=True)
for external in (0,1):
    m=Native(elf);m.call('reusableInit');m.m.mem_write(m.s['SPI'],seed)
    code=m.call('postRecordUsbIdleCase',external,limit=4000000000)
    assert code==0,('post-recording USB idle',external,'line',code)
    assert bytes(m.m.mem_read(m.s['SPI'],len(seed)))==seed
    print('PASS: 180 s USB idle after recording; external wake=',bool(external),flush=True)
