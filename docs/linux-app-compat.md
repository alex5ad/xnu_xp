# Linux App Compatibility (Scaffold)

Goal: run common Linux x86_64 userspace apps/packages on xnu_xp without breaking the OS.
ABI target remains Linux x86_64 SysV for the implemented subset.

## Current foundation

- Static Linux ELF64 binaries run (musl-static, TCC, GCC toolchain components, zig).
- Syscall dispatch uses Linux x86_64 numbers/ABI subset.
- VFS: initramfs/devfs/procfs/ramfs/ext2(ro)/fat32(rw).
- PT_INTERP is detected and reported (dynamic loader not implemented yet).

## Package/app formats

### AppImage
- Format: ELF runtime + embedded SquashFS (usually).
- Scaffold path:
  1. Support running the AppImage ELF itself (needs PT_INTERP/dynamic loader and many syscalls).
  2. Implement `--appimage-extract` path (no FUSE first): extract SquashFS to ramfs/tmp.
  3. Add read-only SquashFS mount (later) or FUSE-like VFS adapter.
  4. Run extracted `AppRun`.

### .deb
- Format: `ar` archive containing `debian-binary`, `control.tar.*`, `data.tar.*`.
- Scaffold path:
  1. Userland `ar`/`tar` extractors (or a small `pkg-deb-extract` tool).
  2. Extract `data.tar.*` into a prefix (`/opt/pkg/<name>` or `/`).
  3. Ensure dynamic loader + libc deps present.

### .rpm
- Format: RPM header + cpio payload.
- Scaffold path:
  1. Userland `rpm2cpio`/`cpio` extractor (`pkg-rpm-extract`).
  2. Extract payload into prefix.
  3. Ensure dynamic loader + libc deps present.

## Required kernel milestones (in order)

1. **Dynamic ELF loader**: load PT_INTERP (`ld-linux`/`ld-musl`), set up auxv (AT_PHDR/PHENT/PHNUM/ENTRY/BASE/PAGESZ/EXECFN/RANDOM), relocate interpreter.
2. **Syscall coverage**: futex-complete, clone threads (CLONE_VM), epoll, eventfd, signalfd, timerfd, poll/ppoll, robust futex, prctl, getrandom, statx, fcntl flags, socket/net (later).
3. **Filesystem/package support**: ext2 larger reads (done), writable ext4/FAT improvements, tmpfs size limits, optional SquashFS read-only.
4. **Userland packaging tools**: tar/ar/cpio minimal extractors; package install prefix layout.
5. **Graphics/input for GUI apps**: fbdev present (`/dev/fb0`), keyboard present; add DRM/ioctl stubs or SDL fbdev backend path.

## Non-goals / safety

- No in-place replacement of core OS files by packages.
- Default install prefix: `/opt/pkg` or `/usr/local` (never overwrite `/bin`/`/init`).
- Dynamic loader and package extraction must not break static initramfs boot path.
