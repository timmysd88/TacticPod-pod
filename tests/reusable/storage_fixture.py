import struct
import zlib

SECTOR = 4096
PAGE = 256
RECORDING_START = 3 * SECTOR
FIRST_EPOCH = 0x12345000
DEVICE_UID = 0x0123456789ABCDEF


def _marker(magic):
    page = bytearray(b'\xff' * PAGE)
    struct.pack_into('<5I', page, 0, magic, 1, FIRST_EPOCH, 10000, 0)
    struct.pack_into('<I', page, 248, zlib.crc32(page[:248]))
    struct.pack_into('<I', page, 252, 0xc0dec0de)
    return page


def _transaction(magic):
    page = bytearray(b'\xff' * PAGE)
    struct.pack_into('<I', page, 0, magic)
    struct.pack_into('<I', page, 4, 1)
    struct.pack_into('<Q', page, 8, DEVICE_UID)
    struct.pack_into('<I', page, 16, FIRST_EPOCH)
    struct.pack_into('<I', page, 20, 10000)
    struct.pack_into('<I', page, 248, zlib.crc32(page[:248]))
    struct.pack_into('<I', page, 252, 0xc0dec0de)
    return page


def provisioned_fixture(legacy):
    if len(legacy) != 0x39000:
        raise ValueError('unexpected legacy fixture size')
    sessions = ((0x00000, 0x02000, 0x03000),
                (0x02000, 0x0b000, 0x05000),
                (0x0b000, 0x39000, 0x0e000))
    data = bytearray(b'\xff' * 0x3c000)
    data[0:PAGE] = _marker(0x31504d52)
    data[PAGE:2 * PAGE] = _marker(0x31434d52)
    data[2 * SECTOR:2 * SECTOR + PAGE] = _transaction(0x31464e49)
    data[2 * SECTOR + PAGE:2 * SECTOR + 2 * PAGE] = _transaction(0x31444e49)
    for source_start, source_end, target_start in sessions:
        chunk = bytearray(legacy[source_start:source_end])
        target_id = target_start // SECTOR + 1
        for offset in range(0, len(chunk), PAGE):
            page = bytearray(chunk[offset:offset + PAGE])
            if page[:4] not in (b'TPH3', b'TPD3', b'TPE3'):
                continue
            struct.pack_into('<I', page, 4, target_id)
            if page[:4] == b'TPH3':
                struct.pack_into('<I', page, 120, FIRST_EPOCH)
            struct.pack_into('<I', page, 248, zlib.crc32(page[:248]))
            chunk[offset:offset + PAGE] = page
        data[target_start:target_start + len(chunk)] = chunk
    return bytes(data)
