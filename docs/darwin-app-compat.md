# Darwin/macOS App Compatibility (Scaffold)

Goal: run selected macOS/Darwin userland binaries on xnu_xp in a controlled way,
without breaking the Linux-ABI core.

## Reality / constraints

- macOS binaries are Mach-O (not ELF) and usually need dyld + Darwin syscalls.
- XNU kernel is reference only (no copied XNU code). This is clean-room.
- Full macOS GUI/AppKit compatibility is a long-term goal; start with CLI.

## Scaffold milestones

1. **Binary format**: detect Mach-O/FAT magic (done: clear ENOEXEC log).
2. **Mach-O loader**: parse Mach-O 64 LE, load segments, map stack, entry.
   *Step taken*: static x86_64 executables only (Mach-O 64, `LC_SEGMENT_64`
   + `LC_MAIN`), including fat/universal files (the x86_64 slice is
   extracted). Implemented in `src/kernel/exec/macho.c` and wired into
   the exec path (vfs and initramfs). Dynamic linking (dyld) is still open.
3. **Syscall personality**: Darwin x86_64 BSD-class syscalls (`rax =
   0x2000000 + n`) are translated to the Linux syscall dispatch for tasks
   whose image came from a Mach-O file (per-process `t->is_macho` flag, set
   in `sys_execve`).
   *Step taken*: implemented in `src/kernel/arch/x86_64/syscall_dispatch.c`
   — a static Darwin-number → Linux-number table (60 entries parsed from
   `xnu/bsd/kern/syscalls.master`, matched to `SYS_<name>` in
   `kernel/syscall.h`) plus a dispatch hook in `syscall_dispatch_inner`
   that subtracts `0x2000000` and looks up the number; unmapped numbers
   return `-ENOSYS`. Mach traps (negative rax) are routed to a stub
   `mach_trap_dispatch` that returns `-ENOSYS` (individual traps deferred
   until Mach IPC exists). Verified end-to-end in QEMU with a hand-built
   static Mach-O that uses Darwin syscall numbers.
   Dynamic linking (dyld) groundwork is in `src/kernel/exec/macho.c`
   (`LC_LOAD_DYLIB`/`LC_LOAD_DYLINKER` paths are recorded in
   `struct macho_image` for a future dyld); dyld itself is still open.
4. **dyld/userland**: run static/simple Mach-O first; then dyld/shared cache deps.
5. **Runtime shims**: libSystem minimal surfaces (malloc, pthread stubs, BSD
   syscalls), Mach ports stubs only where required.
6. **Filesystem/layout**: `/System`, `/usr/lib`, `/Library` as VFS namespaces.

## Safety

- Darwin personality is per-process; Linux ABI remains default.
- No overwrite of `/bin`, `/init`, or Linux package prefixes.
