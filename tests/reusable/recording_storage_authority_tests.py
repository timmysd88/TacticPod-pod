"""Production storage-authority classification against simulated NOR."""
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tcb3'))
from native import Native, compile

elf = compile('tests/reusable/recording_storage_authority.cpp', 'recording-storage-authority-tests')
m = Native(elf)
CHECKING, LEGACY, UNPROVISIONED, INTERRUPTED, PROVISIONED, EXHAUSTED, AMBIGUOUS, FAULT = range(8)
UID = 0x0123456789abcdef
OTHER_UID = UID + 1
FIRST = 0x12345000
END = 0xfff000
SIZE = 0x1000000
TX = 0x2000
DIAG = 0xfff000
BEGIN, COMPLETE = 0x31464e49, 0x31444e49
PREP, COMMIT = 0x31504d52, 0x31434d52
canary = bytes((i * 13 + 19) & 255 for i in range(4096))


def flash(at=0, size=SIZE):
    return bytes(m.m.mem_read(m.s['nor'] + at, size))


def put(at, data):
    m.m.mem_write(m.s['nor'] + at, bytes(data))


def page(magic, uid=UID, first=FIRST):
    data = bytearray(b'\xff' * 256)
    struct.pack_into('<5I', data, 0, magic, 1, uid & 0xffffffff, uid >> 32, first)
    struct.pack_into('<I', data, 20, 10000)
    struct.pack_into('<II', data, 248, zlib.crc32(data[:248]), 0xc0dec0de)
    return bytes(data)


def marker_page(magic, generation, first=FIRST):
    data = bytearray(b'\xff' * 256)
    struct.pack_into('<5I', data, 0, magic, 1, first, 10000, generation)
    struct.pack_into('<II', data, 248, zlib.crc32(data[:248]), 0xc0dec0de)
    return bytes(data)


def provisioned_image(first=FIRST, uid=UID, generation=0):
    image = bytearray(b'\xff' * SIZE)
    image[TX:TX + 256] = page(BEGIN, uid, first)
    image[TX + 256:TX + 512] = page(COMPLETE, uid, first)
    for g in (generation - 1, generation):
        if g >= 0:
            at = (g & 1) * 4096
            image[at:at + 512] = marker_page(PREP, g, first) + marker_page(COMMIT, g, first)
    image[DIAG:] = canary
    return bytes(image)


def check(expected):
    assert m.call('authorityBegin') == CHECKING
    state = m.call('authorityTick', 500)
    m.call('authorityError')
    assert state == expected, (state, expected, m.get('authorityErrorText', 96), m.call('authorityEpoch'))
    return state


def test_unprovisioned_and_legacy():
    m.call('init', 1)
    assert check(UNPROVISIONED) == UNPROVISIONED
    m.call('init', 1)
    put(0, b'TPR3' + b'\xff' * 252)
    assert check(LEGACY) == LEGACY
    m.call('init', 1)
    put(0x1000, b'TPH3' + b'\x00' * 252)
    assert check(LEGACY) == LEGACY
    m.call('init', 1)
    put(TX, b'TPH3' + b'\x00' * 252)
    assert check(LEGACY) == LEGACY
    print('PASS: blank storage and legacy marker/header layouts are distinguished')


def test_incomplete_and_corrupt_transactions():
    m.call('init', 1)
    put(TX, page(BEGIN))
    before = flash(0, END)
    assert check(INTERRUPTED) == INTERRUPTED
    assert flash(0, END) == before
    m.call('init', 1)
    damaged = bytearray(page(BEGIN))
    damaged[60] ^= 1
    put(TX, damaged)
    assert check(AMBIGUOUS) == AMBIGUOUS
    m.call('init', 1)
    put(TX + 256, page(COMPLETE))
    assert check(AMBIGUOUS) == AMBIGUOUS
    m.call('init', 1)
    put(TX, page(BEGIN))
    put(TX + 512, page(COMPLETE))
    assert check(AMBIGUOUS) == AMBIGUOUS
    print('PASS: incomplete transactions are fenced; corrupt, orphan and gapped records fail closed')


def test_complete_marker_agreement():
    image = provisioned_image()
    m.call('init', 1)
    put(0, image[:END])
    put(DIAG, canary)
    assert check(PROVISIONED) == PROVISIONED
    assert m.call('authorityEpoch') == FIRST

    m.call('init', 1)
    image = bytearray(provisioned_image())
    image[TX:TX + 256] = page(BEGIN, first=FIRST + 1)
    image[TX + 256:TX + 512] = page(COMPLETE, first=FIRST + 1)
    put(0, image[:END])
    assert check(AMBIGUOUS) == AMBIGUOUS

    m.call('init', 1)
    put(0, provisioned_image(uid=OTHER_UID)[:END])
    assert check(AMBIGUOUS) == AMBIGUOUS

    m.call('init', 1)
    put(0, marker_page(PREP, 0) + marker_page(COMMIT, 0))
    assert check(AMBIGUOUS) == AMBIGUOUS  # valid marker namespace, no permanent record

    m.call('init', 1)
    image = bytearray(provisioned_image())
    image[:8192] = b'\xff' * 8192
    put(0, image[:END])
    assert check(AMBIGUOUS) == AMBIGUOUS  # COMPLETE without committed markers

    m.call('init', 1)
    image = bytearray(provisioned_image())
    image[TX + 512] = 0
    put(0, image[:END])
    assert check(AMBIGUOUS) == AMBIGUOUS  # data beyond permanent COMPLETE
    print('PASS: valid transaction plus authoritative markers is required; UID/range mismatches fail')


def test_exhaustion_and_no_writes():
    image = provisioned_image(generation=9999)
    m.call('init', 1)
    put(0, image[:END])
    put(DIAG, canary)
    before = flash(0, END)
    assert check(EXHAUSTED) == EXHAUSTED
    assert m.call('authorityEpoch') == FIRST + 9999
    assert flash(0, END) == before
    assert flash(DIAG, 4096) == canary
    print('PASS: exhausted range remains readable and the authority scan is strictly read-only')


test_unprovisioned_and_legacy()
test_incomplete_and_corrupt_transactions()
test_complete_marker_agreement()
test_exhaustion_and_no_writes()
