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
3. **Syscall personality**: Darwin x86_64 syscall table (class/number encoding)
   selected per process image type.
4. **dyld/userland**: run static/simple Mach-O first; then dyld/shared cache deps.
5. **Runtime shims**: libSystem minimal surfaces (malloc, pthread stubs, BSD
   syscalls), Mach ports stubs only where required.
6. **Filesystem/layout**: `/System`, `/usr/lib`, `/Library` as VFS namespaces.

## Safety

- Darwin personality is per-process; Linux ABI remains default.
- No overwrite of `/bin`, `/init`, or Linux package prefixes.
