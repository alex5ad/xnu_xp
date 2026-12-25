# Research: kernels/projects for running macOS and Unix-like apps on a custom OS

Date: 2026-12-24
Status: research notes (no code changes).

Question: given the xnu_xp goal ("get mac and other Unix-like apps and
toolsets working on my operating system"), which existing kernels or
compatibility-layer projects offer the most viable foundation?

## Candidates surveyed

| Project | Base kernel | What it provides for macOS / Unix-like apps |
| --- | --- | --- |
| **XNU** (Apple, open source, APSL) | XNU (hybrid: Mach + BSD/FreeBSD-derived) | Reference for the Darwin syscall ABI, Mach IPC, IOKit. xnu_xp uses it as audit-only reference (clean-room policy). |
| **Linux** | Linux | Linux ELF userspace support (already built into xnu_xp: Linux AppImage/.deb/.rpm, PT_INTERP loader, syscall subset). Also the host for the next candidate. |
| **FreeBSD** | FreeBSD | BSD userland (Unix-like tools: bsdutils, gcc, etc.). |
| **darwinator** (pearOS-bsd) | FreeBSD kernel module | Clean-room Mach-O loader (thin/fat 64-bit) + a second syscall table (Darwin numbers/conventions). Implements ~270 of xnu's ~455 syscall numbers plus Mach traps (ports, semaphores, task/thread info). Option to run the real dyld for CLI tools. Tested on FreeBSD 14 amd64/arm64. |
| **machrun** (pearOS-bsd/dyld) | FreeBSD userland (no kernel module needed) | dyld-like loader that maps Mach-O files, applies rebase/bind, binds imports to FreeBSD libc; runs unmodified Mac command-line tools (xz, bsdtar, 7-Zip, ...) and some GUI apps (Keka, Unarchiver, AppCleaner). |
| **Darling** | Linux (userspace translation layer) | Mach-O loader + `darlingserver` implementing Mach IPC, POSIX and Darwin syscalls, on top of Linux. Runs macOS CLI apps on Linux; GUI limited. |
| **xnulinux** (AFK-surf) | Linux (XNU as loadable kernel module) | Runs the real XNU kernel inside an unmodified arm64 Linux kernel; full macOS 27 desktop (WindowServer, Dock, Finder, Safari) side by side with Linux userspace. Requires arm64 Linux host with PAC, 4K pages, 48-bit VA; needs Apple kexts/kernelcache (from a Mac). |
| **NetBSD** | NetBSD | Historically had Mac OS X binary compatibility (EuroBSDCon 2004 paper). |
| **Haiku** | Haiku (NewOS) | POSIX compatibility; runs some Unix tools; not macOS. |

## How the compatibility layers work

### Darwin syscall convention

- x86_64: `syscall` instruction; syscall number in `rax`; the BSD class
  is in the top byte of `rax` (BSD syscalls are numbered `0x2000000 + n`).
  Argument registers: `rdi`, `rsi`, `rdx`, `r10`, `r8`, `r9`.
  Carry flag = error indicator.
- arm64: `svc 0x80` (the immediate is ignored, standard is `svc 0x80`);
  syscall number in `x16`; arguments `x0`-`x7`.
- BSD/POSIX-shaped syscalls live in the `0x2000000 + n` range; Mach
  traps are negative numbers handled separately.

### Mach-O loading

- Magic: 64-bit little-endian `0xfeedfacf`; header fields (cputype,
  cpusubtype, filetype, ncmds, sizeofcmds, flags).
- Load commands of interest: `LC_SEGMENT_64` (0x19) for 64-bit
  segments (`__PAGEZERO`, `__TEXT`, `__DATA`, `__DATA_CONST`,
  `__LINKEDIT`), `LC_MAIN` (0x80000028) for the entry point
  (`entryoff`, `stacksize`), `LC_UNIXTHREAD` (0x5, older) for static
  executables, `LC_LOAD_DYLIB` / `LC_LOAD_DYLINKER` for dynamic
  linking (handled by dyld, not the kernel).
- `darwinator` implements the Mach-O loader (thin/fat, 64-bit) as an
  "activator" similar to `binfmt_misc`/`imgact_elf` in other kernels:
  the kernel recognizes the Mach-O magic, maps the segments, sets up
  the initial stack from `LC_MAIN.stacksize`, and jumps to the entry
  point from `LC_MAIN.entryoff`.

### Linux compatibility layers (for contrast)

- FreeBSD's "Linuxulator" runs Linux binaries on FreeBSD by emulating
  the Linux ABI and providing Linux libraries.
- `binfmt_misc` in Linux recognizes binary formats by magic bytes.

## Viability analysis for xnu_xp

- **macOS apps (Mach-O)**:
  - *Clean-room in xnu_xp* (current plan: Mach-O loader +
    per-process Darwin syscall personality; see `docs/darwin-app-compat.md`)
    is the most self-contained: no host kernel dependency, aligns with
    the clean-room policy. `darwinator` is the best existing clean-room
    reference (Mach-O loader + Darwin syscall table + dyld option).
  - *Real XNU* (xnulinux) gives the full macOS desktop but is heavy:
    requires an arm64 Linux host (PAC, 4K pages, 48-bit VA), Apple kexts
    and kernelcache from a Mac, and a loadable-kernel-module setup.
  - *Darling* is a userspace-only alternative (Linux host), lighter
    than xnulinux but GUI-limited.
- **Unix-like apps/toolsets**:
  - Linux is the most viable (already supported; Linux userland is the
    largest available toolset).
  - FreeBSD also provides a BSD userland (useful as a base for a
    Darwin personality, cf. darwinator).

## Recommendation

1. Keep the clean-room approach as primary (self-contained, matches the
   repo's clean-room policy), using `darwinator` as a reference for the
   Mach-O loader and Darwin syscall table work.
2. Continue the Linux ABI work for Unix-like tools (already in progress).
3. Treat xnulinux (real XNU on Linux) and Darling as alternatives for
   running macOS on a Linux host, not as the primary path for xnu_xp.

## What we can implement in ours (roadmap from the research)

1. **Mach-O loader** (clean-room, modeled on `darwinator/src/macho.c`):
   - parse Mach-O 64 (thin/fat), map `LC_SEGMENT_64` segments
     (`__PAGEZERO`, `__TEXT`, `__DATA`, `__DATA_CONST`, `__LINKEDIT`),
   - set up the initial stack (argc/argv/envp) from `LC_MAIN.stacksize`,
   - start at the entry from `LC_MAIN.entryoff` (or `LC_UNIXTHREAD`
     for static executables).
   *Step taken*: static x86_64 executables only (Mach-O 64, `LC_SEGMENT_64`
   + `LC_MAIN`); fat/universal files are supported by extracting the
   x86_64 slice. Implemented in `src/kernel/exec/macho.c` and wired into
   the exec path (vfs and initramfs).
2. **Darwin syscall table** (per-process personality for processes
   started from Mach-O files):
   - implement the BSD-class syscall numbers (`0x2000000 + n`) by
     reusing the existing Linux/BSD syscall dispatch,
   - dispatch via the Darwin convention (x86_64 `syscall` with class
     in the top byte of `rax`; arm64 `svc 0x80` with number in `x16`).
   *Step taken*: implemented in xnu_xp — `struct task` gains an `is_macho`
   flag set in `sys_execve` when the loaded image is Mach-O; a static
   Darwin-number → Linux-number table (60 entries from
   `xnu/bsd/kern/syscalls.master` matched to `SYS_<name>` in
   `kernel/syscall.h`) plus a dispatch hook in `syscall_dispatch_inner`
   translates `rax = 0x2000000 + n` to the Linux number; unmapped numbers
   return `-ENOSYS`.
   - implement a first subset of Mach traps (negative numbers):
     stub `mach_trap_dispatch` added in `syscall_dispatch.c` routes
     negative `rax` to a per-trap switch that returns `-ENOSYS`; individual
     traps deferred until Mach IPC exists.
3. **dyld integration**: start with a machrun-style loader for simple
   static Mach-O CLI tools; the real dyld can follow (needs Apple
   cache files).
4. **Unix-like tools**: already covered by the Linux ABI; no change
   needed.
