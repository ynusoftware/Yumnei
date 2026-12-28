"""Write a small FAT16 boot volume holding /boot/<files>. Standard library only."""
import struct

SECTOR = 512
SPC = 4               # sectors per cluster
ROOT_ENTRIES = 512
FAT_SECTORS = 32      # enough for a 16 MiB volume
TOTAL_SECTORS = 32768  # 16 MiB
CLUSTER = SECTOR * SPC


def _entry(name11: bytes, attr: int, cluster: int, size: int) -> bytes:
    return struct.pack("<11sB8xHHHHI", name11, attr, 0, 0, 0x21, cluster, size)


def _named(name: str, short: bytes, attr: int, cluster: int, size: int) -> bytes:
    """Directory entry preceded by long-file-name entries."""
    checksum = 0
    for byte in short:
        checksum = (((checksum & 1) << 7) + (checksum >> 1) + byte) & 0xFF
    units = list(struct.unpack(f"<{len(name)}H", name.encode("utf-16-le")))
    if len(units) % 13:
        units.append(0)
        units += [0xFFFF] * (-len(units) % 13)
    parts = [units[i:i + 13] for i in range(0, len(units), 13)]
    out = b""
    for number in range(len(parts), 0, -1):
        part = parts[number - 1]
        order = number | (0x40 if number == len(parts) else 0)
        out += struct.pack("<B5HBBB6HH2H", order, *part[:5], 0x0F, 0, checksum,
                           *part[5:11], 0, *part[11:])
    return out + _entry(short, attr, cluster, size)


def build(files: dict[str, bytes], hidden_sectors: int) -> bytes:
    volume = bytearray(TOTAL_SECTORS * SECTOR)
    boot = struct.pack("<3s8sHBHBHHBHHHII", b"\xeb\x3c\x90", b"YUMNEI  ", SECTOR, SPC, 1, 2,
                       ROOT_ENTRIES, TOTAL_SECTORS, 0xF8, FAT_SECTORS, 63, 255, hidden_sectors, 0)
    boot += struct.pack("<BBBI11s8s", 0x80, 0, 0x29, 0x59554D4E, b"YUMNEIBOOT ", b"FAT16   ")
    volume[:len(boot)] = boot
    volume[510:512] = b"\x55\xaa"

    fat = [0xFFF8, 0xFFFF]
    root_start = (1 + 2 * FAT_SECTORS) * SECTOR
    data_start = root_start + ROOT_ENTRIES * 32

    def store(data: bytes) -> int:
        first = len(fat)
        count = max(1, (len(data) + CLUSTER - 1) // CLUSTER)
        offset = data_start + (first - 2) * CLUSTER
        if offset + count * CLUSTER > len(volume):
            raise ValueError("boot files do not fit in the FAT partition")
        fat.extend(list(range(first + 1, first + count)) + [0xFFFF])
        volume[offset:offset + len(data)] = data
        return first

    directory_cluster = len(fat)
    entries = b""
    stored = []
    # Reserve one cluster for /boot, then add its files.
    store(b"")
    for index, (name, data) in enumerate(files.items(), 1):
        stored.append((name, f"FILE~{index}".ljust(11).encode(), store(data), len(data)))
    entries += _entry(b".          ", 0x10, directory_cluster, 0)
    entries += _entry(b"..         ", 0x10, 0, 0)
    for name, short, cluster, size in stored:
        entries += _named(name, short, 0x20, cluster, size)
    if len(entries) > CLUSTER:
        raise ValueError("too many boot files")
    offset = data_start + (directory_cluster - 2) * CLUSTER
    volume[offset:offset + len(entries)] = entries

    root = _entry(b"YUMNEIBOOT ", 0x08, 0, 0) + _named("boot", b"BOOT       ", 0x10, directory_cluster, 0)
    volume[root_start:root_start + len(root)] = root
    table = struct.pack(f"<{len(fat)}H", *fat)
    for copy in range(2):
        start = (1 + copy * FAT_SECTORS) * SECTOR
        volume[start:start + len(table)] = table
    return bytes(volume)
