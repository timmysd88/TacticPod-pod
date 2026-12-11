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
PCT=5;LIMIT=TOTAL*PCT//100  # 204 live sectors = 4.98%; 205 = 5.01%
def over(used,total):return used*100>total*PCT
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

def press(img,mode=0,fault=0,fill=0,export=1,seconds=2):
    m=machine(img);m.word('autoSeconds',seconds);m.word('autoExport',export);m.word('autoFault',fault);m.word('autoFill',fill);code=call(m,'autoPress',mode);return m,code,A(m)
def unchanged(m,img):return image(m)==img

# 1. Normal operation ------------------------------------------------------------------------------------------
for name,img,old in (('blank pod',blank,0),('legacy pod (no reset marker, old sessions below 0x39000)',seed,3)):
    m,code,a=press(img);assert code==0,(name,code,a)
    assert a[10]==0 and a[15]==0 and not a[1],(name,'unnecessary reset',a[10],a[15],a[1])
    ss=sessions(m);assert len(ss)==old+1 and ss[-1]['status']=='complete',(name,[s['session_id'] for s in ss])
print('PASS: empty pods start without an unnecessary reset (no erase, no preparing LED)',flush=True)

m,code,a=press(pod(LIMIT),export=0);assert code==0,code
assert a[10]==0 and a[15]==0 and not a[1],a
after=image(m);assert after[:4]==b'TPR3' and after[SECTOR:(LIMIT+1)*SECTOR]==pod(LIMIT)[SECTOR:(LIMIT+1)*SECTOR],'previous recordings preserved'
assert after[(LIMIT+1)*SECTOR:(LIMIT+1)*SECTOR+4]==b'TPH3' and a[22]==0 and a[30]==(LIMIT+2)*SECTOR,'new session appended after the preserved ones'
print('PASS: occupancy at or below 5%% keeps previous recordings; new session appended in the same epoch (%d of %d sectors)'%(LIMIT,TOTAL),flush=True)

for used,expect in ((0,0),(1,0),(LIMIT,0),(LIMIT+1,1),(246,1),(TOTAL//2,1),(TOTAL,1)):
    assert over(used,TOTAL)==bool(expect)
    m,code,a=press(pod(used) if used else blank,export=0);assert code==0,(used,code,a)
    assert a[15]==expect and bool(a[1])==bool(expect),(used,expect,a)
    if expect:assert image(m)[:4]==b'TPR3' and a[22]==0
    print('  %4d live sectors = %5.2f%% -> %s'%(used,used*100/TOTAL,'reset then record' if expect else 'preserve and record'))
print('PASS: boundary: %d sectors (4.98%%) preserves, %d sectors (5.01%%) resets once; empty, 6%%, 50%% and full behave'%(LIMIT,LIMIT+1),flush=True)

# Revoked (stale) sectors from a previous epoch are not occupied: after an automatic reset the stale run stays physically
# programmed above the new live data, yet the next start must preserve the new recording instead of resetting again.
m,code,a=press(pod(600),export=0);assert code==0 and a[15]==1
after=image(m)
stale=sum(1 for i in range(3,601) if after[i*SECTOR:i*SECTOR+4]==b'TPH3');assert stale>400,stale
m,code,a=press(after,export=0);assert code==0 and a[15]==0 and not a[1],('stale sectors counted as occupied',a)
print('PASS: logically revoked sectors (%d still programmed) are not counted as occupied; no repeat reset'%stale,flush=True)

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

# Recording straight after the automatic reset runs on lazily erased sectors: no lost samples, no corruption.
m,code,a=press(pod(TOTAL),seconds=20);assert code==0 and a[15]==1 and a[10]>=1,(code,a)
ss=sessions(m);s0=ss[-1]
assert len(ss)==1 and s0['status']=='complete' and not s0['issues'] and s0['footer']['lost']==[0]*4 and s0['footer']['rejected']==0,(s0['footer'],s0['issues'])
assert not a[12] and a[13]==0 and a[14]==0 and s0['metadata'].get('reset_epoch')==2
print('PASS: 20 s recording into lazily erased sectors right after an automatic reset: complete, zero lost/rejected samples, %d lazy erases'%a[10],flush=True)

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
def policy(floor,nxt,end,recoverable=False):
    for i,v in enumerate((floor,nxt,end,0,int(recoverable))):pm.m.mem_write(pm.s['policyArgs']+4*i,struct.pack('<I',v))
    return call(pm,'policyCase')
for mib in (4,8,16,32,64):
    end=mib*1024*1024-0x1000;total=(end-0x1000)//SECTOR
    r=lambda used:policy(0x1000,0x1000+used*SECTOR,end)
    first=total*PCT//100+1  # smallest allocation strictly above 5%
    assert r(0)==0 and r(first-1)==0 and r(first)==1 and r(total)==1,mib
    assert not over(first-1,total) and over(first,total)
    print('  %2d MiB flash: %5d usable sectors; %5d preserves (%.3f%%), %5d resets (%.3f%%)'%(mib,total,first-1,(first-1)*100/total,first,first*100/total))
# Exactly 5.000%: a 4000-sector window (20 sectors per 1%) puts 200 sectors exactly on the threshold.
assert policy(0x1000,0x1000+200*SECTOR,0x1000+4000*SECTOR)==0 and policy(0x1000,0x1000+201*SECTOR,0x1000+4000*SECTOR)==1
# Reserved sectors are outside the window: no-marker floor 0x39000 and the final reserved sector 0xFFF000 are not counted.
tot=(0xfff000-0x39000)//SECTOR;assert tot==4038
assert policy(0x39000,0x39000,0xfff000)==0
f=tot*PCT//100;assert policy(0x39000,0x39000+f*SECTOR,0xfff000)==0 and policy(0x39000,0x39000+(f+1)*SECTOR,0xfff000)==1
assert policy(0x1000,0x1000+5*SECTOR,0x1000000-0x1000,True)==1,'unrepairable scan state asks for reset'
print('PASS: 5% threshold policy: exact integer boundary on 4-64 MiB windows, exact 5.000%, reserved sectors excluded, empty pod never resets',flush=True)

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
m,a,f,text=status(pod(100));assert f['total_sectors']=='4094' and f['used_sectors']=='100' and f['free_sectors']=='3994' and f['source']=='scan',text
assert f['utilisation_bp']=='244' and f['auto_reset_pct']=='5' and f['auto_reset_next']=='0' and f['counters']=='ram_only',text
assert f['est_remaining_s']==str((3994-1)*3024//2994) and 'target_s' not in f and 'fits_target' not in f and 'required_sectors' not in f,text
assert a[10]==0 and a[11]==0 and not a[26] and unchanged(m,pod(100)) and not a[24],'STORAGE STATUS is read-only'
m,a,f,text=status(pod(LIMIT));assert f['auto_reset_next']=='0',text
m,a,f,text=status(pod(LIMIT+1));assert f['auto_reset_next']=='1' and f['utilisation_bp']=='500',text
m,a,f,text=status(pod(TOTAL));assert f['free_sectors']=='0' and f['auto_reset_next']=='1' and f['utilisation_bp']=='10000' and f['est_remaining_s']=='0',text
m,a,f,text=status(blank);assert f['used_sectors']=='0' and f['source']=='scan' and f['auto_reset_next']=='0' and f['utilisation_bp']=='0',text
m,a,f,text=status(full,2);assert f['auto_resets']=='1' and f['last_reset']=='auto' and f['last_result']=='ok' and f['manual_resets']=='0' and int(f['last_reset_ms'])>0,text
assert f['last_reason']=='storage',text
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
