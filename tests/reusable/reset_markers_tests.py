"""Isolated redundant reset markers: real ARM engine, simulated NOR only."""
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tcb3'))
from native import Native, compile

elf = compile('tests/reusable/reset_markers.cpp', 'reset-marker-tests')
m = Native(elf)
WORKING, READY, UNINITIALIZED, EXHAUSTED, FAULT = range(5)
FIRST = 123456789
sentinel = bytes((i * 13 + 7) & 255 for i in range(4096))


def page(generation, commit=False, first=FIRST):
    p = bytearray(b'\xff' * 256)
    struct.pack_into('<5I', p, 0, 0x31434d52 if commit else 0x31504d52,
                     1, first, 10000, generation)
    struct.pack_into('<II', p, 248, zlib.crc32(p[:248]), 0xc0dec0de)
    return bytes(p)


def sector(generation, first=FIRST):
    return page(generation, first=first) + page(generation, True, first) + b'\xff' * 3584


def image(generation=0):
    data = bytearray(b'\xff' * 8192)
    slot = generation & 1
    data[slot * 4096:(slot + 1) * 4096] = sector(generation)
    if generation:
        data[(1 - slot) * 4096:(2 - slot) * 4096] = sector(generation - 1)
    return bytes(data)


def flash():
    return bytes(m.m.mem_read(m.s['nor'], 8192))


def boot(data=None):
    if data is not None:
        m.m.mem_write(m.s['nor'], data)
    m.call('markerBoot')
    return m.call('markerTick', 1000)


def epoch():
    return struct.unpack('<4I', m.get('markerInfo', 16))[1]


def protected():
    assert m.word('violations') == 0
    assert bytes(m.m.mem_read(m.s['nor'] + 8192, 4096)) == sentinel
    assert bytes(m.m.mem_read(m.s['nor'] + 0xfff000, 4096)) == sentinel
    count = m.word('eraseTraceCount')
    assert all(a in (0, 4096) for a in struct.unpack('<' + 'I' * count, m.get('eraseTrace', count * 4)))
    count = m.word('programs')
    assert all(a in (0, 256, 4096, 4352) for a in struct.unpack('<' + 'I' * count, m.get('traceAddress', count * 4)))


m.m.mem_write(m.s['nor'] + 8192, sentinel)
m.m.mem_write(m.s['nor'] + 0xfff000, sentinel)
assert boot(b'\xff' * 8192) == UNINITIALIZED
assert not m.call('markerAdvance') and m.word('programs') == m.word('eraseCalls') == 0
assert boot(image()) == READY and epoch() == FIRST

for generation in range(1, 101):
    assert m.call('markerAdvance') == 1
    assert m.call('markerAdvance') == 0
    assert m.call('markerTick', 1000) == READY and epoch() == FIRST + generation
    protected()
    before = flash()
    assert boot() == READY and epoch() == FIRST + generation and flash() == before
    assert not m.word('programs') and not m.word('eraseCalls')
print('PASS: 100 advances/reboots, unique epochs, read-only recovery, protected sectors')

# Cut every state-machine tick, including erase, prepare, commit and readback.
base = image(2)
assert boot(base) == READY and m.call('markerAdvance')
ticks = 0
while m.call('markerTick', 1) == WORKING:
    ticks += 1
final = flash()
for cut in range(ticks + 2):
    assert boot(base) == READY and m.call('markerAdvance')
    m.call('markerTick', cut)
    cut_image = flash()
    assert cut_image[:4096] == base[:4096], 'authoritative predecessor was modified'
    protected()
    result = boot()
    assert result in (READY, FAULT), (cut, result)
    if result == READY:
        assert epoch() in (FIRST + 2, FIRST + 3), (cut, epoch())
        if cut_image == final:
            assert epoch() == FIRST + 3
        previous = epoch()
        assert m.call('markerAdvance') and m.call('markerTick', 1000) == READY
        assert epoch() > previous
    else:
        assert epoch() == 0 and not m.call('markerAdvance')
    protected()
print('PASS: power cuts at', ticks + 2, 'transaction boundaries; no committed epoch rollback')

# Partial programs: all byte boundaries of both single-program pages.
for operation in (1, 2):
    for count in range(257):
        assert boot(base) == READY
        m.word('tearCall', operation)
        m.word('tearBytes', count)
        assert m.call('markerAdvance')
        m.call('markerTick', 1000)
        assert flash()[:4096] == base[:4096]
        protected()
        result = boot()
        assert result in (READY, FAULT), (operation, count, result)
        if result == READY:
            assert epoch() == FIRST + (3 if count == 256 else 2), (operation, count, epoch())
        else:
            assert not m.call('markerAdvance') and epoch() == 0
print('PASS: 514 torn prepare/commit program cases')

for count in (0, 1, 4, 255, 256, 511, 512, 2048, 4095, 4096):
    assert boot(base) == READY
    m.word('eraseTearCall', 1)
    m.word('tearBytes', count)
    assert m.call('markerAdvance')
    m.call('markerTick', 1000)
    assert flash()[:4096] == base[:4096]
    protected()
    result = boot()
    assert result in (READY, FAULT)
    if result == READY:
        assert epoch() in (FIRST + 2, FIRST + 3)
print('PASS: interrupted inactive-sector erases fail closed or retain committed authority')

for generation in (0, 1, 2, 9998, 9999):
    expected = EXHAUSTED if generation == 9999 else READY
    assert boot(image(generation)) == expected and epoch() == FIRST + generation
    if generation == 9998:
        assert m.call('markerAdvance') and m.call('markerTick', 1000) == EXHAUSTED
        assert epoch() == FIRST + 9999 and boot() == EXHAUSTED
    if generation >= 9998:
        programs = m.word('programs')
        assert not m.call('markerAdvance') and m.word('programs') == programs
assert boot(image(0)) == READY
m.word('partialLimit', 1)
for _ in range(3):
    assert m.call('markerAdvance') and m.call('markerTick', 1000) == READY
assert boot(sector(0, 0xfffffffe - 9999) + b'\xff' * 4096) == READY
assert epoch() == 0xfffffffe - 9999
for bad in (0, 0xffffffff, 0xfffffffe - 9999 + 1):
    data = bytearray(b'\xff' * 8192)
    data[:4096] = sector(0, bad)
    assert boot(bytes(data)) == FAULT
for location in (0, 8, 248, 252, 256, 504, 508, 4096, 4352, 8000):
    data = bytearray(base)
    data[location] ^= 1
    assert boot(bytes(data)) == FAULT, location
data = sector(0) + sector(3)
assert boot(data) == FAULT
data = sector(0) + sector(1, FIRST + 1)
assert boot(data) == FAULT
print('PASS: corruption, conflicting ranges/generations, invalid ranges, exhaustion')

for fault in ('denyRead', 'stuck', 'deny', 'corruptCommit'):
    assert boot(base) == READY
    m.word(fault, 1)
    assert m.call('markerAdvance')
    assert m.call('markerTick', 5000) == FAULT, fault
    assert not m.call('markerAdvance') and epoch() == 0
print('PASS: I/O errors/timeouts lock mutation with explicit errors')
print('ARM component bytes:', struct.unpack('<4I', m.get('markerInfo', 16))[2])
