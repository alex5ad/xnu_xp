#!/usr/bin/env python3
import os, struct, sys

# Minimal FAT32 image builder (no external tools).
# Creates a 64MB superfloppy FAT32 image with /EFI/BOOT/BOOTX64.EFI and /kernel.elf.

SECTOR = 512

def le16(x): return struct.pack('<H', x)
def le32(x): return struct.pack('<I', x)

def pad(b, n): return b + b'\x00' * (n - len(b))

def make_name83(name):
    name = name.upper()
    if '.' in name:
        base, ext = name.rsplit('.', 1)
    else:
        base, ext = name, ''
    base = (base[:8]).ljust(8)
    ext = (ext[:3]).ljust(3)
    return (base + ext).encode('ascii')

def checksum_83(name83):
    s = 0
    for c in name83:
        s = ((0x80 if (s & 1) else 0) + (s >> 1) + c) & 0xFF
    return s

def lfn_entries(long_name, short_name83, attr=0x20):
    # Create LFN entries + short entry
    name = long_name.encode('utf-16le')
    # pad to multiple of 13 chars (26 bytes)
    chars = list(long_name)
    # build chunks of 13
    chunks = []
    i = 0
    while i < len(chars):
        chunks.append(chars[i:i+13])
        i += 13
    if not chunks:
        chunks = [[]]
    entries = []
    csum = checksum_83(short_name83)
    for seq, chunk in enumerate(reversed(chunks), start=1):
        # pad chunk to 13 with 0x0000 then 0xFFFF
        padded = chunk + ['\x00'] + ['\xffff'] * (12 - len(chunk))
        # actually proper padding
        u = chunk
        raw = []
        for ch in u:
            raw.append(ch.encode('utf-16le'))
        # fill to 13 UCS-2 chars
        while len(raw) < 13:
            raw.append(b'\xff\xff')
        # put terminator
        if len(u) < 13:
            raw[len(u)] = b'\x00\x00'
        name1 = b''.join(raw[0:5])
        name2 = b''.join(raw[5:11])
        name3 = b''.join(raw[11:13])
        order = seq | (0x40 if seq == len(chunks) else 0)
        e = bytes([order]) + name1 + bytes([0x0F, 0x00, csum]) + name2 + le16(0) + name3
        assert len(e) == 32
        entries.append(e)
    return entries

def short_entry(name83, attr, first_cluster, size):
    e = bytearray(32)
    e[0:11] = name83
    e[11] = attr
    e[26:28] = le16(first_cluster & 0xFFFF)
    e[20:22] = le16((first_cluster >> 16) & 0xFFFF)
    e[28:32] = le32(size)
    return bytes(e)

def main(loader_path, kernel_path, img_path):
    loader = open(loader_path,'rb').read()
    kernel = open(kernel_path,'rb').read()

    total_sectors = 64 * 1024 * 2 # 64MB
    reserved = 32
    num_fats = 2
    sectors_per_cluster = 1
    # compute fat size
    # rough: fat32 entries = data_clusters + 2
    # iterate
    fat_size = 0
    for _ in range(10):
        data_sectors = total_sectors - reserved - num_fats * fat_size
        clusters = data_sectors // sectors_per_cluster
        fat_size = (clusters * 4 + SECTOR - 1) // SECTOR
    data_sectors = total_sectors - reserved - num_fats * fat_size
    clusters = data_sectors // sectors_per_cluster
    fat_size = (clusters * 4 + SECTOR - 1) // SECTOR

    root_cluster = 2
    fat_start = reserved
    data_start = reserved + num_fats * fat_size

    def cluster_lba(c):
        return data_start + (c - 2) * sectors_per_cluster

    # FAT
    fat = bytearray(fat_size * SECTOR)
    def fat_set(c, v):
        off = c * 4
        struct.pack_into('<I', fat, off, v & 0x0FFFFFFF)
    fat_set(0, 0x0FFFFFF8)
    fat_set(1, 0x0FFFFFFF)

    next_cluster = 3 # 2 = root
    def alloc_chain(data):
        nonlocal next_cluster
        n = max(1, (len(data) + SECTOR*sectors_per_cluster - 1) // (SECTOR*sectors_per_cluster))
        start = next_cluster
        for i in range(n):
            c = next_cluster; next_cluster += 1
            fat_set(c, 0x0FFFFFFF if i == n-1 else c+1)
        # write data
        padded_data = pad(data, n * SECTOR * sectors_per_cluster)
        return start, n, padded_data

    # directories
    # root dir will contain: EFI (dir)
    # EFI contains: BOOT (dir)
    # BOOT contains: BOOTX64.EFI
    # root contains: kernel.elf

    def make_dir(entries_bytes):
        return pad(entries_bytes, SECTOR * sectors_per_cluster)

    # allocate file data
    loader_start, _, loader_data = alloc_chain(loader)
    kernel_start, _, kernel_data = alloc_chain(kernel)

    # BOOT dir: entry for BOOTX64.EFI
    boot_entries = b''
    boot_entries += short_entry(make_name83('BOOTX64.EFI'), 0x20, loader_start, len(loader))
    boot_entries += b'\x00' * 32
    boot_start, _, boot_data = alloc_chain(make_dir(boot_entries))

    # EFI dir
    efi_entries = b''
    efi_entries += short_entry(make_name83('BOOT'), 0x10, boot_start, 0)
    efi_entries += b'\x00' * 32
    efi_start, _, efi_data = alloc_chain(make_dir(efi_entries))

    # root dir
    root_entries = b''
    root_entries += short_entry(make_name83('EFI'), 0x10, efi_start, 0)
    root_entries += short_entry(make_name83('KERNEL.ELF'), 0x20, kernel_start, len(kernel))
    root_entries += b'\x00' * 32
    root_data = pad(root_entries, SECTOR * sectors_per_cluster)
    fat_set(2, 0x0FFFFFFF)

    # boot sector
    bs = bytearray(SECTOR)
    bs[0:3] = bytes([0xEB, 0x58, 0x90])
    bs[3:11] = b'MSDOS5.0'
    struct.pack_into('<H', bs, 11, SECTOR)
    bs[13] = sectors_per_cluster
    struct.pack_into('<H', bs, 14, reserved)
    bs[16] = num_fats
    struct.pack_into('<H', bs, 17, 0) # root entry count (fat32)
    struct.pack_into('<H', bs, 19, 0) # total16
    bs[21] = 0xF8
    struct.pack_into('<H', bs, 22, 0) # fat16 size
    struct.pack_into('<H', bs, 24, 63)
    struct.pack_into('<H', bs, 26, 255)
    struct.pack_into('<I', bs, 32, total_sectors)
    struct.pack_into('<I', bs, 36, fat_size)
    struct.pack_into('<H', bs, 40, 0)
    struct.pack_into('<H', bs, 42, 0)
    struct.pack_into('<I', bs, 44, root_cluster)
    struct.pack_into('<H', bs, 48, 1) # fsinfo
    struct.pack_into('<H', bs, 50, 6) # backup boot sector
    bs[64] = 0x80
    bs[66] = 0x29
    struct.pack_into('<I', bs, 67, 0x12345678)
    bs[71:82] = b'EFI BOOT   '
    bs[82:90] = b'FAT32   '
    bs[510] = 0x55; bs[511] = 0xAA

    fsinfo = bytearray(SECTOR)
    struct.pack_into('<I', fsinfo, 0, 0x41615252)
    struct.pack_into('<I', fsinfo, 484, 0x61417272)
    free_clusters = clusters - (next_cluster - 2)
    struct.pack_into('<I', fsinfo, 488, free_clusters)
    struct.pack_into('<I', fsinfo, 492, next_cluster)
    fsinfo[510]=0x55; fsinfo[511]=0xAA

    img = bytearray(total_sectors * SECTOR)
    img[0:SECTOR] = bs
    img[SECTOR:2*SECTOR] = fsinfo
    # backup boot sector at 6
    img[6*SECTOR:7*SECTOR] = bs
    img[7*SECTOR:8*SECTOR] = fsinfo
    # FATs
    for f in range(num_fats):
        start = (fat_start + f * fat_size) * SECTOR
        img[start:start+len(fat)] = fat
    # data clusters
    def write_cluster(c, data):
        lba = cluster_lba(c)
        img[lba*SECTOR:lba*SECTOR+len(data)] = data
    write_cluster(2, root_data)
    write_cluster(efi_start, efi_data)
    write_cluster(boot_start, boot_data)
    write_cluster(kernel_start, kernel_data)
    write_cluster(loader_start, loader_data)

    with open(img_path,'wb') as f: f.write(img)
    print(f"image: {img_path} ({len(img)} bytes)")

if __name__ == '__main__':
    if len(sys.argv) != 4:
        print('usage: make_image.py BOOTX64.EFI kernel.elf os.img')
        sys.exit(2)
    main(sys.argv[1], sys.argv[2], sys.argv[3])
