# Linux App Compatibility

Goal: run common Linux x86_64 userspace apps/packages on xnu_xp without breaking the OS.
ABI target remains Linux x86_64 SysV for the implemented subset.

## Current foundation (implemented + runtime-verified in QEMU/OVMF)

- Static Linux ELF64 binaries run (musl-static, TCC, GCC toolchain components, zig).
- **Dynamic ELF via PT_INTERP**: the kernel loads the interpreter
  (`/lib/ld-musl-x86_64.so.1` is packaged into the initramfs when built with
  `MUSL_CC`) into the same address space at a fixed bias, starts at the
  ld.so entry point, and passes a full auxv (AT_PHDR, AT_PHENT, AT_PHNUM,
  AT_PAGESZ, AT_BASE, AT_ENTRY, AT_EXECFN, AT_RANDOM, AT_UID/EUID/GID/EGID,
  AT_HWCAP=0, AT_CLKTCK, AT_SECURE). Verified: a dynamically linked musl
  `dyn_hello` (PIE) runs on xnu_xp. The static-exec path is unchanged.
- Syscall dispatch uses Linux x86_64 numbers/ABI subset, including real
  `eventfd2`/`epoll_*`, `flock` (no-op), futex wait/wake (incl. WAIT_BITSET).
- VFS: initramfs/devfs/procfs/ramfs (at `/tmp` and `/opt`)/ext2(ro)/fat32(rw).

## Package tool: `pkg-extract` (`/bin/pkg`)

```
pkg <archive> [prefix]        # default prefix: /opt/pkg
```

Formats detected by magic (not extension):

| Format | Support |
|---|---|
| `.tar`, `.tar.gz` | extracted (incl. GNU longname, ustar prefix) |
| `.deb` | `ar` container; `data.tar` / `data.tar.gz` payload extracted |
| `.rpm` | lead+headers skipped; plain/gzip `cpio` (newc) payload extracted |
| AppImage | detected and reported (SquashFS reader not yet implemented) |
| `.xz` / `.zst` payloads | reported as unsupported (decoder not yet implemented) |

### Safety model (no core-OS destruction)

- Extraction is confined to an explicit prefix. Only prefixes under
  `/opt/`, `/tmp/` or `/fat/` are accepted; anything else is refused.
- Entry paths are sanitized: leading `/` stripped, any `..` component
  rejected (archive traversal cannot escape the prefix).
- Core files (`/init`, `/bin/*`, `/lib/*`, `/etc/*`) are never written by
  package extraction. `/opt` is a dedicated writable ramfs for packages.
- Verified on xnu_xp: a `.deb`, a `.tar.gz` (with a `../evil.txt` entry
  that is skipped) and an `.rpm` extract under `/opt/pkg/...`, and the
  extracted static binaries run.

## Remaining milestones (in order)

1. **Broader syscall coverage** for real-world apps: `statx`, signalfd,
   timerfd, `ppoll`, robust futexes, `prctl`, socket/networking (no
   network stack exists yet), `ioctl` extensions.
2. **Writable persistent installs**: ext2 is read-only and `/opt`/`/tmp`
   are ramfs (volatile). A writable ext2/FAT package tree and removal of
   the 48-char ramfs name limit would make installs persistent.
3. **Compression**: xz/zstd payload decoders (most modern `.deb`/AUR
   packages use them; AUR packages are `.pkg.tar.zst`).
4. **AppImage**: SquashFS reader (read-only VFS adapter) + `--appimage-extract`.
5. **AUR / source packages**: AUR packages are PKGBUILD recipes + upstream
   sources. Building them on-OS needs (a) a network stack to fetch sources
   or pre-staged sources on the ext2 image, and (b) a `makepkg`-equivalent
   that drives the native compilers (C/C++/Obj-C proven on-OS) into the
   `/opt/pkg` prefix. The compiler/prefix groundwork exists; the fetcher
   and recipe runner do not. Until then, treat `.deb`/`.rpm`/`tar` source
   releases staged on disk as the supported path.
6. **Graphics/input for GUI apps**: fbdev present (`/dev/fb0`), keyboard
   present; add DRM/ioctl stubs or SDL fbdev backend path.

## Non-goals / safety

- No in-place replacement of core OS files by packages, ever.
- Default install prefix: `/opt/pkg` (ramfs). Persistent option: `/fat/pkg`.
- Dynamic loading and package extraction must not break the static
  initramfs boot path (boot-smoke verified after each change).
