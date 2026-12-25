#!/usr/bin/env python3
"""Generate a minimal static x86_64 Mach-O that exercises the Darwin
BSD-class syscall personality (rax = 0x2000000 + n).

The binary:
    _start:
        mov rax, 0x2000004      ; Darwin SYS_write(4) + BSD class 0x2000000
        mov rdi, 1              ; stdout
        mov rsi, msg            ; message
        mov rdx, msg_len
        syscall                 ; -> translated to Linux SYS_write(1)
        mov rax, 0x2000001      ; Darwin SYS_exit(1) + class
        xor rdi, rdi            ; status 0
        syscall                 ; -> translated to Linux SYS_exit(60)
        hlt
        jmp $
    msg: db "darwin syscall personality OK\n"

Linked at vmaddr 0x400000 (__TEXT).  Built clean-room (no XNU code).
"""
import struct
import sys

MH_MAGIC_64 = 0xFEEDFACF
CPU_TYPE_X86_64 = 0x01000007
MH_EXECUTE = 0x2
LC_SEGMENT_64 = 0x19
LC_MAIN = 0x80000028
VM_PROT_READ = 1
VM_PROT_EXEC = 4

TEXT_VADDR = 0x400000
FILEOFF_TEXT = 0x1000


def I32(v):
    return struct.pack("<I", v)


def Q64(v):
    return struct.pack("<Q", v)


def build() -> bytes:
    code = bytearray()
    # mov rax, 0x2000004   (mov rax, imm32 zero-extends to 64-bit)
    code += b"\x48\xc7\xc0" + I32(0x2000004)
    # mov rdi, 1
    code += b"\x48\xc7\xc7" + I32(1)
    # mov rsi, msg_va (patched below)  -- imm32 = 4 bytes
    code += b"\x48\xc7\xc6"
    rsi_patch = len(code)
    code += b"\x00" * 4
    # mov rdx, msg_len (patched below) -- imm32 = 4 bytes
    code += b"\x48\xc7\xc2"
    rdx_patch = len(code)
    code += b"\x00" * 4
    # syscall
    code += b"\x0f\x05"
    # mov rax, 0x2000001
    code += b"\x48\xc7\xc0" + I32(0x2000001)
    # xor rdi, rdi
    code += b"\x48\x31\xff"
    # syscall
    code += b"\x0f\x05"
    # hlt ; jmp $
    code += b"\xf4\xeb\xfe"

    msg = b"darwin syscall personality OK\n"
    msg_va = TEXT_VADDR + len(code)
    msg_len = len(msg)

    code[rsi_patch:rsi_patch + 4] = I32(msg_va)
    code[rdx_patch:rdx_patch + 4] = I32(msg_len)

    content = bytes(code) + msg
    content_size = len(content)

    # LC_SEGMENT_64 __TEXT
    seg = b""
    seg += I32(LC_SEGMENT_64) + I32(72)            # cmd, cmdsize (72 = sizeof segment_command_64)
    seg += b"__TEXT" + b"\x00" * 10                 # segname[16]
    seg += Q64(TEXT_VADDR) + Q64(content_size)      # vmaddr, vmsize
    seg += Q64(FILEOFF_TEXT) + Q64(content_size)    # fileoff, filesize
    seg += I32(VM_PROT_READ | VM_PROT_EXEC) + I32(7)  # initprot, maxprot
    seg += I32(0) + I32(0)                          # nsects, flags

    # LC_MAIN
    mainc = I32(LC_MAIN) + I32(24) + Q64(0) + Q64(0)  # entryoff=0, stacksize=0

    ncmds = 2
    sizeofcmds = len(seg) + len(mainc)

    # mach_header_64
    hdr = struct.pack("<IIIIIIII",
                      MH_MAGIC_64, CPU_TYPE_X86_64, 0, MH_EXECUTE,
                      ncmds, sizeofcmds, 0, 0)

    out = bytearray(FILEOFF_TEXT + content_size)
    out[0:len(hdr)] = hdr
    off = len(hdr)
    out[off:off + len(seg)] = seg
    off += len(seg)
    out[off:off + len(mainc)] = mainc
    out[FILEOFF_TEXT:FILEOFF_TEXT + content_size] = content
    return bytes(out)


def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit("usage: gen_macho_test.py OUT")
    with open(sys.argv[1], "wb") as f:
        f.write(build())
    print("wrote", sys.argv[1], "(%d bytes)" % len(build()))


if __name__ == "__main__":
    main()
