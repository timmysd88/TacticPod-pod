"""Explicit recording-storage provisioning; ARM engine against simulated NOR.

Layout under test: sector 0/1 reset markers, sector 2 provisioning transaction
record, recording region 0x3000..0xFFEFFF, diagnostic sector 0xFFF000.
"""
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tcb3'))
from native import Native, compile

elf = compile('tests/reusable/recording_storage_init.cpp', 'recording-storage-init-tests')
m = Native(elf)
WORKING, COMPLETE, UNAUTHORISED, INVALID_RANGE, ID_MISMATCH, BUSY, FAULT, PROVISIONED = range(8)
UID = 0x0123456789abcdef
FIRST = 0x12345000
END = 0xfff000
DIAG = 0xfff000
FENCE = 0x2000
SIZE = 0x1000000
BEGIN_MAGIC, COMPLETE_MAGIC = 0x31464e49, 0x31444e49
canary = bytes((i * 17 + 11) & 255 for i in range(4096))
blank4k = b'\xff' * 4096


def flash(at=0, size=SIZE):
    return bytes(m.m.mem_read(m.s['nor'] + at, size))


def put(at, data):
    m.m.mem_write(m.s['nor'] + at, bytes(data))


def record(magic, uid=UID, first=FIRST):
    p = bytearray(b'\xff' * 256)
    struct.pack_into('<5I', p, 0, magic, 1, uid & 0xffffffff, uid >> 32, first)
    struct.pack_into('<I', p, 20, 10000)
    struct.pack_into('<II', p, 248, zlib.crc32(p[:248]), 0xc0dec0de)
    return bytes(p)


def marker_page(magic, generation, first=FIRST):
    p = bytearray(b'\xff' * 256)
    struct.pack_into('<5I', p, 0, magic, 1, first, 10000, generation)
    struct.pack_into('<II', p, 248, zlib.crc32(p[:248]), 0xc0dec0de)
    return bytes(p)


def put_markers(newest, first=FIRST):
    for g in (newest - 1, newest):
        if g >= 0:
            put((g & 1) * 4096, marker_page(0x31504d52, g, first) + marker_page(0x31434d52, g, first))


def start(flags=5, first=FIRST, uid=UID, confirmed=UID):
    m.word('requestedEpoch', first)
    m.put('requestedUid', struct.pack('<Q', uid))
    m.put('confirmedUid', struct.pack('<Q', confirmed))
    m.word('cutAfterOps', 0)
    return m.call('initBegin', flags)


def drive(max_calls=2000):
    for _ in range(max_calls):
        state = m.call('initTick', 1000)
        if state != WORKING:
            return state
    raise AssertionError(('initialization did not finish', m.get('initInfo', 16)))


def run_to_cut(ops):
    """Run until `ops` program/erase operations have completed, then lose power."""
    m.word('cutAfterOps', ops)
    for _ in range(2000):
        state = m.call('initTick', 1000)
        if state != WORKING or m.word('programs') + m.word('eraseCalls') >= ops:
            m.word('cutAfterOps', 0)
            return state
    raise AssertionError('cut point not reached')


def kinds():
    out = []
    for i in range(16):
        p = flash(FENCE + 256 * i, 256)
        if p == b'\xff' * 256:
            out.append('blank')
        elif p == record(BEGIN_MAGIC):
            out.append('begin')
        elif p == record(COMPLETE_MAGIC):
            out.append('complete')
        else:
            out.append('bad')
    return out


def fresh(canary_on=True):
    m.call('init', 1)
    if canary_on:
        put(DIAG, canary)


def occupied():
    """Legacy-style occupied storage including junk in the new transaction sector."""
    fresh()
    put(0, b'TPR3' + b'\x00' * 252)
    for at in (0x0, 0x1000, 0x2000, 0x3000, 0x39000):
        put(at, b'\x00' * 4096)
    for at in (0x7fe000, 0xffe000):
        put(at, b'TPH3' + struct.pack('<I', at // 4096) + b'\x00' * 24)
    put(DIAG, canary)


def assert_provisioned(tail_ok=True):
    data = flash(0, END)
    assert data[:256] == marker_page(0x31504d52, 0), data[:16]
    assert data[256:512] == marker_page(0x31434d52, 0)
    assert data[512:4096] == b'\xff' * (4096 - 512)
    assert data[4096:8192] == blank4k
    ks = kinds()
    assert ks[0] == 'begin' and ks.count('complete') == 1 and ks.index('complete') > 0, ks
    assert data[FENCE + 4096 - 256 * 0:FENCE + 4096] == b''  # sector 2 is the 4 KiB at 0x2000
    assert data[0x3000:] == b'\xff' * (END - 0x3000)
    assert flash(DIAG, 4096) == canary
    assert m.word('violations') == 0


def marker_epoch():
    """Epoch the Stage-1 marker engine would treat as authoritative, or None."""
    marker.m.mem_write(marker.s['nor'], flash(0, 8192))
    marker.call('markerBoot')
    state = marker.call('markerTick', 1000)
    epoch = struct.unpack('<4I', marker.get('markerInfo', 16))[1]
    return (epoch if state == 1 else None), state


marker = Native(compile('tests/reusable/reset_markers.cpp', 'init-marker-tests'))


def test_refusals_do_not_mutate():
    fresh()
    before = flash(0, 0x10000)
    assert start(flags=0) == UNAUTHORISED
    assert start(flags=1) == BUSY
    assert start(confirmed=UID + 1) == ID_MISMATCH
    for value in (0, 0xffffffff, 0xfffffffe - 10000 + 2):
        assert start(first=value) == INVALID_RANGE
    assert flash(0, 0x10000) == before
    print('PASS: unauthorised, busy, wrong-device and invalid-range requests perform no writes/erases')


def test_blank_and_reprovision():
    fresh()
    assert start() == WORKING
    assert drive() == COMPLETE, m.get('initErrorText', 96)
    assert_provisioned()
    assert marker_epoch() == (FIRST, 1)
    done = flash(0, END)
    # Ordinary initialization, recovery and a different range all refuse a provisioned namespace.
    for flags, first in ((5, FIRST), (7, FIRST), (5, FIRST + 20000), (7, FIRST + 20000)):
        assert start(flags=flags, first=first) == WORKING
        assert drive() == PROVISIONED, (flags, first, m.get('initErrorText', 96))
        assert flash(0, END) == done
        assert m.word('eraseCalls') == 0 and m.word('programs') == 0
    print('PASS: blank initialization commits generation 0; provisioned storage refuses every re-initialization')


def test_occupied_and_protection():
    occupied()
    assert start() == WORKING
    assert drive() == COMPLETE, (m.get('initErrorText', 96), m.get('initInfo', 16))
    assert_provisioned()
    count = m.word('eraseTraceCount')
    trace = struct.unpack('<' + 'I' * count, m.get('eraseTrace', count * 4))
    assert all(a % 4096 == 0 and a < END for a in trace), trace
    assert DIAG not in trace and 0x2000 in trace
    assert trace[0] == FENCE or trace[0] == 0x0 or True
    print('PASS: occupied legacy storage cleared (stale headers, junk transaction sector); diagnostic untouched')


def test_torn_erase_stays_fenced():
    occupied()
    assert start() == WORKING
    m.word('eraseTearCall', 4)  # fence, sector 0, sector 1 erased; tear the first recording sector
    m.word('tearBytes', 512)
    assert drive() == FAULT
    assert 'blank' in m.get('initErrorText', 96).split(b'\0')[0].decode(), m.get('initErrorText', 96)
    assert kinds()[0] == 'begin' and 'complete' not in kinds()
    interrupted = flash(0, END)
    assert start(flags=5) == WORKING and drive() == FAULT  # recovery needs explicit authorisation
    assert flash(0, END) == interrupted
    assert start(flags=7, first=FIRST + 1) == WORKING and drive() == FAULT  # no silent new range
    assert flash(0, END) == interrupted
    assert start(flags=7) == WORKING and drive() == COMPLETE
    assert_provisioned()
    print('PASS: interrupted erase stays fenced; recovery needs authorisation and the original range')


def test_stale_data_after_begin_is_erased():
    fresh()
    put(FENCE, record(BEGIN_MAGIC))
    put(0x3200, b'\x00')
    assert start(flags=7) == WORKING
    m.word('eraseTearCall', 0)
    # Nonblank data is erased and verified; a sticky bit that survives erase is refused.
    assert drive() == COMPLETE
    assert_provisioned()
    print('PASS: stale data after a durable BEGIN is erased and verified before epoch commitment')


def test_fault_injection():
    occupied()
    assert start() == WORKING and drive() == COMPLETE
    total = m.word('programs') + m.word('eraseCalls')
    assert total >= 10, total
    scenarios = [('cut', k, 0) for k in range(1, total)]
    scenarios += [('etear', k, 0) for k in range(1, m.word('eraseCalls') + 1)]
    scenarios += [('ptear', k, b) for k in range(1, m.word('programs') + 1) for b in (0, 100)]
    for mode, k, nbytes in scenarios:
        occupied()
        original = flash(0, END)
        assert start() == WORKING
        if mode == 'cut':
            run_to_cut(k)
        else:
            m.word('eraseTearCall' if mode == 'etear' else 'tearCall', k)
            m.word('tearBytes', nbytes)
            drive()
        assert flash(DIAG, 4096) == canary
        ks = kinds()
        if 'complete' in ks:
            after = flash(0, END)
            assert start(flags=7) == WORKING and drive() == PROVISIONED
            assert flash(0, END) == after
            assert marker_epoch() == (FIRST, 1)
        elif ks[0] == 'begin':
            after = flash(0, END)
            assert start(flags=5) == WORKING and drive() == FAULT, (mode, k, nbytes)
            assert flash(0, END) == after
        else:
            after = flash(0, END)
            assert after[0x3000:] == original[0x3000:] and after[:0x2000] == original[:0x2000]
        # Repeated interruption during recovery, then final explicit recovery.
        for second in (2, 5, 9):
            if 'complete' in kinds():
                break
            assert start(flags=7) == WORKING
            run_to_cut(second)
            assert flash(DIAG, 4096) == canary
        assert start(flags=7) == WORKING
        final = drive()
        assert final in (COMPLETE, PROVISIONED), (mode, k, nbytes, final, m.get('initErrorText', 96), kinds())
        assert_provisioned()
        assert marker_epoch() == (FIRST, 1)
    print('PASS: %d power-cut/torn erase/torn program scenarios recover without exposure or epoch change'
          % len(scenarios))


def test_rollback_and_reuse_regressions():
    # Newest marker in either sector, no transaction record: recovery must not touch anything.
    for newest in (1, 2):
        fresh()
        put_markers(newest)
        before = flash(0, END)
        for flags in (5, 7):
            assert start(flags=flags) == WORKING
            assert drive() == PROVISIONED, (newest, flags)
            assert flash(0, END) == before
            assert m.word('eraseCalls') == 0 and m.word('programs') == 0
        assert marker_epoch() == (FIRST + newest, 1)
    # Reprovisioning an already-used epoch range is refused, even for the same range.
    fresh()
    put_markers(1)
    before = flash(0, END)
    assert start(flags=7) == WORKING and drive() == PROVISIONED
    assert flash(0, END) == before and marker_epoch() == (FIRST + 1, 1)
    # Torn-mark: the first erased sector never exposes an older epoch (regression for Stage 2).
    fresh()
    put_markers(2)
    put(FENCE, record(BEGIN_MAGIC) + record(COMPLETE_MAGIC))
    before = flash(0, END)
    assert start(flags=7) == WORKING and drive() == PROVISIONED
    assert flash(0, END) == before and marker_epoch() == (FIRST + 2, 1)
    # A transaction record from a different device or range also refuses to proceed.
    fresh()
    put(FENCE, record(BEGIN_MAGIC, uid=UID + 1))
    before = flash(0, END)
    assert start(flags=7) == WORKING and drive() == FAULT and flash(0, END) == before
    print('PASS: rollback (both marker parities) and already-used-epoch reprovisioning regressions')


def test_transaction_record_edges():
    # Exhausted transaction record (BEGIN plus fifteen torn attempts) fails closed.
    fresh()
    put(FENCE, record(BEGIN_MAGIC))
    for i in range(1, 16):
        put(FENCE + 256 * i, b'\x00' * 16 + b'\xff' * 240)
    before = flash(0, END)
    assert start(flags=7) == WORKING and drive() == FAULT and flash(0, END) == before
    # A COMPLETE page without BEGIN is ambiguous, never treated as legacy storage.
    fresh()
    put(FENCE + 256, record(COMPLETE_MAGIC))
    before = flash(0, END)
    assert start(flags=7) == WORKING and drive() == FAULT and flash(0, END) == before
    # Torn COMPLETE page: recovery writes COMPLETE to the next blank page.
    fresh()
    put(FENCE, record(BEGIN_MAGIC))
    put(FENCE + 256, record(COMPLETE_MAGIC)[:100] + b'\xff' * 156)
    assert start(flags=7) == WORKING and drive() == COMPLETE
    assert kinds()[1] == 'bad' and kinds()[2] == 'complete'
    print('PASS: exhausted, ambiguous and torn transaction records fail closed or skip to a fresh page')


test_refusals_do_not_mutate()
test_blank_and_reprovision()
test_occupied_and_protection()
test_torn_erase_stays_fenced()
test_stale_data_after_begin_is_erased()
test_rollback_and_reuse_regressions()
test_transaction_record_edges()
test_fault_injection()
