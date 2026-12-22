#!/usr/bin/env python3
import os, struct, sys, uuid

# Wrap an existing FAT32 superfloppy image into a GPT-partitioned disk image.
# Usage: make_image_gpt.py input_fat.img output_gpt.img

inp = sys.argv[1]
out = sys.argv[2]
data = open(inp,'rb').read()
sector = 512
# Partition starts at LBA 2048
part_lba = 2048
part_sectors = (len(data) + sector - 1)//sector
# total: 2048 (prefix) + part + 2048 (backup GPT)
total_sectors = part_lba + part_sectors + 2048
img = bytearray(total_sectors * sector)
# copy FAT volume into partition
img[part_lba*sector:part_lba*sector+len(data)] = data

def le16(x): return struct.pack('<H',x)
def le32(x): return struct.pack('<I',x)
def le64(x): return struct.pack('<Q',x)

# Protective MBR
mbr = bytearray(sector)
mbr[446:446+16] = bytes([0,0,2,0, 0xEE, 0xFF,0xFF,0xFF, 1,0,0,0] ) + le32(min(total_sectors-1, 0xFFFFFFFF))
mbr[510]=0x55; mbr[511]=0xAA
img[0:sector]=mbr

# GPT header at LBA1
def crc32(data):
    import binascii
    return binascii.crc32(data) & 0xFFFFFFFF

# Partition entry: EFI System Partition / basic data (use MS basic data GUID for FAT)
ptype = uuid.UUID('C12A7328-F81F-11D2-BA4B-00A0C93EC93B').bytes_le  # EFI System Partition
puniq = uuid.uuid4().bytes_le
name = 'FAT32'.encode('utf-16le') + b'\x00'*(72-len('FAT32'.encode('utf-16le')))
entry = ptype + puniq + le64(part_lba) + le64(part_lba+part_sectors-1) + le64(0) + name
# entries array (128 entries * 128 bytes)
entries = bytearray(128*128)
entries[0:128] = entry
entries_crc = crc32(entries)

hdr = bytearray(92)
hdr[0:8] = b'EFI PART'
hdr[8:12] = le32(0x00010000)
hdr[12:16] = le32(92)
# crc32 placeholder at 16
hdr[24:32] = le64(1)  # current LBA
hdr[32:40] = le64(total_sectors-1)  # backup LBA
hdr[40:48] = le64(34) # first usable
hdr[48:56] = le64(total_sectors-34) # last usable
hdr[56:72] = uuid.uuid4().bytes_le # disk guid
hdr[72:80] = le64(2) # entries LBA
hdr[80:84] = le32(128) # num entries
hdr[84:88] = le32(128) # entry size
hdr[88:92] = le32(entries_crc)
hdr_crc = crc32(hdr)
hdr[16:20] = le32(hdr_crc)
img[512:512+92] = hdr
img[2*512:2*512+len(entries)] = entries

# backup GPT (minimal)
backup_entries_lba = total_sectors - 33
img[backup_entries_lba*512:backup_entries_lba*512+len(entries)] = entries
bhdr = bytearray(hdr)
bhdr[24:32] = le64(total_sectors-1)
bhdr[32:40] = le64(1)
bhdr[72:80] = le64(backup_entries_lba)
bhdr[16:20] = le32(0)
bhdr[16:20] = le32(crc32(bhdr))
img[(total_sectors-1)*512:(total_sectors-1)*512+92] = bhdr

open(out,'wb').write(img)
print(f"gpt image: {out} ({len(img)} bytes, part_lba={part_lba})")
