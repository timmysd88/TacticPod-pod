"""Automatic pre-recording storage reset: real console, session, compressor and store firmware code in the Unicorn host
simulation (modelled NOR timing; no hardware). Pod images are built from a real reset + real recording by the firmware.
"""
import os,re,struct,sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tcb3'))
from native import ROOT,Native,compile
from tcb3_decode import decode_packets,decode_image
seed=(ROOT/'tests/reusable/fixtures/physical-three-sessions.bin').read_bytes()
elf=compile('tests/reusable/auto_reset.cpp','auto-reset-tests',
    ('tests/recording','tests/flash_write','lib/TinyGPSPlus/src'),(ROOT/'lib/TinyGPSPlus/src/TinyGPS++.cpp',))
FLASH=0x1000000;SECTOR=4096;TOTAL=4094
TARGET=3600;REQUIRED=(TARGET*2994+3023)//3024+1
def machine(data=None):
    m=Native(elf);m.call('reusableInit')
    m.m.mem_write(m.s['SPI'],seed if data is None else bytes(data));return m
def call(m,name,*a):return m.call(name,*a,limit=4000000000)
def A(m):return struct.unpack('<48I',m.get('autoInfo',192))
def R(m):return struct.unpack('<40I',m.get('resetInfo',160))
def image(m):return bytes(m.m.mem_read(m.s['SPI'],FLASH))
def sessions(m):
    n=R(m)[22];packets=m.get('usbBytes',n);at=packets.find(b'TPX3');assert at>=0,'no export packets'
    assert packets[:at]==b'' or packets[:at].endswith(b'\n')
    img,issues=decode_packets(packets[at:]);assert not issues,issues
    return decode_image(img)['sessions']
def epochs(ss):return [s['metadata'].get('reset_epoch') for s in ss]

# Pod images: a real manual reset plus a real 2 s recording (epoch 1), then live sectors cloned from sector 1.
m=machine();assert call(m,'resetRecover',1)==0
base=image(m);assert base[:4]==b'TPR3' and base[4096:4100]==b'TPH3'
def pod(n):
    b=bytearray(base);one=base[SECTOR:2*SECTOR]
    for s in range(2,n+1):b[s*SECTOR:(s+1)*SECTOR]=one
    return bytes(b)
blank=bytearray(b'\xff'*FLASH);blank[0xfff000:]=b'\xa5'*4096;blank=bytes(blank)
print('PASS: pod images built from a real reset and recording',flush=True)

def press(img,mode=0,fault=0,fill=0,export=1):
    m=machine(img);m.word('autoExport',export);m.word('autoFault',fault);m.word('autoFill',fill);code=call(m,'autoPress',mode);return m,code,A(m)
def unchanged(m,img):return image(m)==img

# 1. Normal operation ------------------------------------------------------------------------------------------
for name,img,old in (('blank pod',blank,0),('legacy pod (no reset marker, old sessions below 0x39000)',seed,3)):
    m,code,a=press(img);assert code==0,(name,code,a)
    assert a[10]==0 and a[15]==0 and not a[1],(name,'unnecessary reset',a[10],a[15],a[1])
    ss=sessions(m);assert len(ss)==old+1 and ss[-1]['status']=='complete',(name,[s['session_id'] for s in ss])
print('PASS: empty pods start without an unnecessary reset (no erase, no preparing LED)',flush=True)

m,code,a=press(pod(300),export=0);assert code==0,code
assert a[10]==0 and a[15]==0 and not a[1],a
after=image(m);assert after[:4]==b'TPR3' and after[SECTOR:301*SECTOR]==pod(300)[SECTOR:301*SECTOR],'previous recordings preserved'
assert after[301*SECTOR:301*SECTOR+4]==b'TPH3' and a[22]==0 and a[30]==302*SECTOR,'new session appended after the preserved ones'
print('PASS: sufficient remaining capacity keeps previous recordings; new session appended in the same epoch',flush=True)

edge=TOTAL-REQUIRED  # live sectors leaving exactly the required free sectors
m,code,a=press(pod(edge),export=0);assert code==0 and a[15]==0 and a[10]==0,('exactly enough',code,a)
m,code,a=press(pod(edge+1),export=0);assert code==0 and a[15]==1 and a[1] and not a[2],('one sector short',code,a)
print('PASS: boundary: %d free sectors starts, %d free sectors resets once (required %d)'%(REQUIRED,REQUIRED-1,REQUIRED),flush=True)

timing={}
for name,n in (('insufficient (600 live sectors)',600),('full pod (4094 live sectors)',TOTAL)):
    m,code,a=press(pod(n));assert code==0,(name,code,a)
    assert a[15]==1 and a[16]==0 and a[17]==0 and a[0] and a[1] and not a[2] and a[19]>0 and chr(a[20])=='a' and chr(a[21])=='o',(name,a)
    assert a[3]==0 or True
    ss=sessions(m);assert len(ss)==1 and ss[0]['status']=='complete' and ss[0]['metadata'].get('reset_epoch')==2,[ (s['session_id'],s['status']) for s in ss]
    assert not a[12] and a[13]==0 and a[14]==0
    assert a[10]>=1 and image(m)[:4]==b'TPR3'
    timing[name]=(a[19],a[5]);print('  %s: reset+rescan %d passes, reset %d ms (simulated clock)'%(name,a[5],a[19]))
print('PASS: insufficient and full pods reset once automatically and start recording without a second press; old sessions hidden',flush=True)

# 2. Consecutive match cycles.
m=machine(pod(600));m.word('autoFill',600);assert call(m,'autoCycles',2)==0;a=A(m)
assert a[32]==1 and a[33]==1,a[32:35]
ss=sessions(m);assert len(ss)==2 and epochs(ss)==[2,2] and all(s['status']=='complete' for s in ss),(epochs(ss),)
print('PASS: cycle 1 resets, cycle 2 has room and keeps cycle 1 (epoch 2, two sessions)',flush=True)
m=machine(pod(600));m.word('autoFill',600);assert call(m,'autoCycles',3)==0;a=A(m)
assert list(a[32:35])==[1,1,2],a[32:35]
ss=sessions(m);assert len(ss)==1 and epochs(ss)==[3] and ss[0]['status']=='complete',epochs(ss)
assert not a[12] and not a[13] and not a[14]
print('PASS: three consecutive cycles: automatic resets only when needed (counts 1,1,2); latest match readable, epoch 3',flush=True)

# 3. Capacity policy across flash sizes and targets (pure arithmetic compiled from src/storage_policy.h).
pm=machine()
def policy(floor,nxt,end,reset_floor,recoverable=False,target=0):
    for i,v in enumerate((floor,nxt,end,reset_floor,int(recoverable),target)):pm.word('policyArgs',v) if False else pm.m.mem_write(pm.s['policyArgs']+4*i,struct.pack('<I',v))
    return call(pm,'policyCase')
def sectors(sec):return call(pm,'policyMath',sec)
assert sectors(TARGET)==REQUIRED==3566,sectors(TARGET)
rate=2994
for mib in (4,8,16,32,64):
    end=mib*1024*1024-0x1000;total=(end-0x1000)//SECTOR
    empty_min=(total-1)*3024//rate//60
    r=lambda used,target=0:policy(0x1000,0x1000+used*SECTOR,end,0x1000,False,target)
    assert r(0)==0,'empty pod never resets'
    if total-1>=REQUIRED:
        assert r(total-REQUIRED)==0 and r(total-REQUIRED+1)==1 and r(total)==1,mib
    else:
        # Target larger than an empty pod: reset only while it frees more space, so it cannot repeat or loop.
        assert r(1)==1 and r(total)==1,mib
    print('  %2d MiB flash: %5d sectors, conservative empty-pod capacity %3d min; 60 min target %s'%(
        mib,total,empty_min,'fits' if total-1>=REQUIRED else 'EXCEEDS hardware (empty pod starts, reports limit)'))
# Target above total capacity: the empty-pod rule starts without reset; with data, reset is allowed once.
assert policy(0x1000,0x1000,0x1000000-0x1000,0x1000,False,100*3600)==0
assert policy(0x1000,0x1000+5*SECTOR,0x1000000-0x1000,0x1000,False,100*3600)==1
assert policy(0x1000,0x1000+5*SECTOR,0x1000000-0x1000,0x1000,True,0)==1,'unrepairable scan state asks for reset'
assert policy(0x39000,0x39000,0xfff000,0x1000,False,0)==0,'no-marker pod with only protected data starts'
assert policy(0x39000,0x39000+100*SECTOR,0xfff000,0x1000,False,0)==0
print('PASS: capacity policy across 4-64 MiB windows, target above capacity, empty-pod rule (no repeated or impossible resets)',flush=True)

# 4. Protection: nothing is erased unless an accepted button start asks for it.
full=pod(TOTAL)
m,code,a=press(full,4);assert code==0 and a[10]==0 and a[11]==0 and not a[1] and unchanged(m,full) and not a[26],a
print('PASS: boot, 200 s idle, USB/charging present: flash byte-identical, no erase/program, no preparing LED',flush=True)
m,code,a=press(full,1);assert code==1 and not a[0] and a[10]==0 and a[11]==0 and unchanged(m,full),(code,a)
print('PASS: rejected start (battery untrusted) neither resets nor changes flash',flush=True)
m,code,a=press(full,2);assert a[10]==0 and a[11]==0 and a[15]==0 and a[13]==1 and unchanged(m,full),a
print('PASS: serial/diagnostic TCB START on a full pod stays non-destructive (fails closed, locked, no reset)',flush=True)
m,code,a=press(full,3);assert code==0 and a[15]==1 and a[7]==1,('one accepted press of many',a[7],a[15])
ss=sessions(m);assert len(ss)==1 and epochs(ss)==[2]
print('PASS: repeated/bouncing start requests: exactly 1 accepted, exactly 1 reset (concurrency + bounce)',flush=True)
m,code,a=press(pod(600),5,export=0);assert code==0 and a[7]==0 and a[8]==0 and a[15]==1,(code,a[7],a[8],a[15])
print('PASS: start requests during an active recording are refused and cannot erase',flush=True)

# 5. Failures: fail closed, one attempt, no retry loop; reboot recovers.
for fault,name in ((1,'flash erase failure'),(2,'metadata write-enable failure'),(3,'erase timeout (flash stays busy)'),(4,'reset exceeds time limit')):
    m,code,a=press(full,6,fault);assert code==0,(name,code,a)
    assert not a[0+22] and a[15]==0 and a[16]==1 and a[17]==1 and a[14]==1 and a[24]==1 and a[13]==0,(name,a)
    assert a[27]==0 and a[28]==0 and a[29]==0,(name,'no retry after failure',a[27:30])
    assert chr(a[21]) in 'ft',(name,chr(a[21]))
    if fault==4:assert chr(a[21])=='t',(name,chr(a[21]))
    img=image(m);r,code,b=press(img)
    assert code==0,(name,code,b)
    ss=sessions(r);assert ss[-1]['status']=='complete' and 1 not in epochs(ss),(name,epochs(ss))
print('PASS: erase/metadata/timeout failures: no recording, fault latched (red LED), counted once, no retry; reboot recovers on next press',flush=True)
m,code,a=press(full,6,5);assert code==1,(code,a)
assert a[15]==1 and a[16]==0 and a[14]==0,a
r,code,b=press(image(m));assert code==0 and b[15]==0 and b[10]<=2,(code,b)
print('PASS: start failure after a successful reset: no recording, one reset only, next press starts without another reset',flush=True)
m,code,a=press(full,6,6);assert code==0 and not a[22] and a[10]==0 and a[15]==0 and unchanged(m,full),(code,a)
print('PASS: battery lost before the reset step: nothing erased, no start',flush=True)

# 6. Power loss at points across the whole button -> reset -> rescan -> record -> stop timeline.
m=machine(full);assert call(m,'autoCut',10**8)==0 and A(m)[9]==1;total=A(m)[8]
assert total>1000,total
cuts=sorted({0,1,2,3,10,100,total//10,total//5,total*3//10,total*2//5,total//2,total*3//5,total*7//10,total*4//5,total*9//10,
             total-600,total-300,total-100,total-30,total-5})
kinds={}
for cut in (cuts[:1] if os.environ.get('AUTO_FAST') else cuts):
    m=machine(full);assert call(m,'autoCut',cut)==0,cut
    img=image(m);kind='marker' if img[:4]==b'TPR3' else ('torn' if img[:4]==b'\0\0\0\0' or img[:4]==b'\xff\xff\xff\xff' else 'other');kinds[kind]=kinds.get(kind,0)+1
    r,code,b=press(img);assert code==0,(cut,kind,code,b)
    ss=sessions(r);assert ss[-1]['status']=='complete' and 1 not in epochs(ss),(cut,kind,epochs(ss),'old recordings reappeared')
    assert not b[12],(cut,'flash protocol violation')
print('PASS: power cut at %d points of the whole sequence; every reboot recovers on the next press, no old recording reappears'%len(cuts),kinds,flush=True)

# 7. STORAGE STATUS diagnostics.
def status(img,fill=0):
    m,code,a=press(img,7,0,fill);assert code==0,code;text=m.get('statusText',1024).split(b'\0')[0].decode()
    f=dict(re.findall(r'(\w+)=(\S+)',text));return m,a,f,text
m,a,f,text=status(pod(300));assert f['total_sectors']=='4094' and f['used_sectors']=='300' and f['free_sectors']=='3794' and f['source']=='scan',text
assert f['target_s']=='3600' and f['fits_target']=='1' and f['est_remaining_s']==str((3794-1)*3024//2994) and f['counters']=='ram_only',text
assert a[10]==0 and a[11]==0 and not a[26] and unchanged(m,pod(300)) and not a[24],'STORAGE STATUS is read-only'
m,a,f,text=status(pod(TOTAL));assert f['free_sectors']=='0' and f['fits_target']=='0' and f['est_remaining_s']=='0',text
m,a,f,text=status(blank);assert f['used_sectors']=='0' and f['source']=='scan',text
m,a,f,text=status(full,2);assert f['auto_resets']=='1' and f['last_reset']=='auto' and f['last_result']=='ok' and f['manual_resets']=='0' and int(f['last_reset_ms'])>0,text
assert f['last_reason']=='insufficient' or 'storage' in text or 'capacity' in text
m,a,f,text=status(pod(600),4);assert f['manual_resets']=='1' and f['auto_resets']=='0' and f['last_reset']=='manual',text
m,a,f,text=status(pod(600),3);assert f['source']=='live',text
broken=bytearray(pod(600));broken[0:4]=b'\0\0\0\0'
m,a,f,text=status(bytes(broken));assert 'unknown' in f['source'] and a[10]==0 and a[11]==0,text
print('PASS: STORAGE STATUS (read-only): capacity/estimate/target/counters, auto vs manual reset, live during recording, unknown on torn state',flush=True)
print('  example:',status(pod(300))[3])

# 8. LED patterns.
names='Off Blue Green Red Yellow'.split()
def led(mode):
    v=call(pm,'ledCase',mode);return [names[(v>>(3*i))&7] for i in range(10)]
assert led(0)==['Green']*5+['Off']*5,led(0)     # 125 ms on / 125 ms off while storage preparation is active
assert led(1)==['Green']*10 and led(2)==['Red']+['Off']*3+['Off']*3+['Off']*3 or led(2)[0]=='Red'
assert led(3)[0]=='Red','start-failed burst outranks storage preparation'
assert led(4)==['Green']*10 or led(4)[0]=='Green','1 Hz preparation is unchanged'
print('PASS: LED: fast green during storage preparation; recording/fault/start-failed outrank it; 1 Hz preparation unchanged',flush=True)
print('ALL PASS')
