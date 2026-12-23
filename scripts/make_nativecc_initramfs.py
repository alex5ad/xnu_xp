#!/usr/bin/env python3
import os, struct, sys
from pathlib import Path
MAGIC=b"XNUI0002"
ENTRY=struct.Struct("<128sQQ")
def add(specs, name, path):
    specs.append((name.encode(), Path(path).read_bytes()))
def add_tree(specs, src, dst_prefix):
    src=Path(src)
    for p in sorted(src.rglob('*')):
        if p.is_file():
            name = dst_prefix + '/' + str(p.relative_to(src)).replace('\\','/')
            name = name.replace('//','/')
            specs.append((name.encode(), p.read_bytes()))
out=Path(sys.argv[1])
specs=[]
# base userland
base = [
 ('/init','build/user/init.elf'),('/bin/abi_test','build/user/abi_test.elf'),
 ('/bin/hello','build/user/hello.elf'),('/bin/sh','build/user/sh.elf'),
 ('/bin/echo','build/user/echo.elf'),('/bin/cat','build/user/cat.elf'),
 ('/bin/ls','build/user/ls.elf'),('/bin/env','build/user/env.elf'),
 ('/bin/mkdir','build/user/mkdir.elf'),('/bin/rm','build/user/rm.elf'),
 ('/bin/touch','build/user/touch.elf'),('/bin/pwd','build/user/pwd.elf'),
 ('/bin/uname','build/user/uname.elf'),('/bin/true','build/user/true.elf'),
 ('/bin/false','build/user/false.elf'),('/bin/fbinfo','build/user/fbinfo.elf'),
 ('/bin/fbtest','build/user/fbtest.elf'),('/bin/cc','build/user/cc.elf'),('/bin/c++','build/user/cxx.elf'),('/bin/musl_test','build/user/musl_test.elf'),
 ('/etc/hello.txt','user/data/hello.txt'),
]
for n,p in base:
    if Path(p).exists(): add(specs,n,p)
# optional toolchain (tcc + musl sysroot)
tcc=os.environ.get('TCC_BIN')
musl_sysroot=os.environ.get('MUSL_SYSROOT','/usr/lib/musl')
if tcc and Path(tcc).exists():
    add(specs,'/bin/tcc',tcc)
    libtcc=os.environ.get('TCC_LIBTCC1')
    runmain=os.environ.get('TCC_RUNMAIN')
    if libtcc and Path(libtcc).exists(): add(specs,'/lib/tcc/libtcc1.a',libtcc)
    if runmain and Path(runmain).exists(): add(specs,'/lib/tcc/runmain.o',runmain)
# optional C++ compiler binary (statically linked Linux ELF)
cxx=os.environ.get('CXX_BIN')
if cxx and Path(cxx).exists():
    add(specs,'/bin/g++',cxx)
    add(specs,'/bin/c++',cxx)
if Path(musl_sysroot+'/include').exists():
    add_tree(specs, musl_sysroot+'/include', '/usr/include')
for f in ['libc.a','crt1.o','crti.o','crtn.o','Scrt1.o','rcrt1.o']:
    p=Path(musl_sysroot)/'lib'/f
    if p.exists():
        add(specs,'/usr/lib/'+f,str(p))
        add(specs,'/usr/lib64/'+f,str(p))
        add(specs,'/lib/tcc/'+f,str(p))
# sample sources
hello_c = b'#include <stdio.h>\nint main(void){ printf("native C compile+run on xnu_xp\\n"); return 0; }\n'
specs.append((b'/etc/hello.c', hello_c))
hello_cpp = b'#include <iostream>\nint main(){ std::cout << "native C++ compile+run on xnu_xp" << std::endl; return 0; }\n'
specs.append((b'/etc/hello.cpp', hello_cpp))
hello_m = b'#import <stdio.h>\nint main(void){ printf("native ObjC compile+run on xnu_xp\\n"); return 0; }\n'
specs.append((b'/etc/hello.m', hello_m))
hello_mm = b'#include <stdio.h>\nint main(){ printf("native ObjC++ compile+run on xnu_xp\\n"); return 0; }\n'
specs.append((b'/etc/hello.mm', hello_mm))
# encode
header_size = 8 + 4 + ENTRY.size * len(specs)
payload=bytearray(); entries=bytearray(); offset=header_size
for name,data in specs:
    if len(name) > 127: raise SystemExit(f"name too long: {name!r}")
    entries += ENTRY.pack(name, offset, len(data))
    payload += data; offset += len(data)
out.write_bytes(MAGIC + struct.pack('<I', len(specs)) + entries + payload)
print(f'initramfs: {out} entries={len(specs)} bytes={out.stat().st_size}')
