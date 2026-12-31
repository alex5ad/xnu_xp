# xnu_xp

A small x86_64 operating-system project targeting a **Linux userspace ABI subset** (v1), built from scratch in freestanding C/assembly with a UEFI boot path. (arm compat experimental)

The kernel and bootloader are original project code. The local `xnu/` tree is used as a **reference/audit source only** (behavior/edge-case study), not as a portable base and not as copied implementation code. See `xnu/APPLE_LICENSE` (APSL 2.0) and the project policy in `docs/x86_64-linux-compat-os-spec.md`.

## Status

This is an early bring-up kernel, not a production OS.

| Milestone | Status | Notes |
|---|---|---|
| M0 Boot/skeleton | Implemented | UEFI loader, higher-half kernel, GDT/TSS/IST, IDT/ISR, PMM/VMM, heap, serial, PIC/PIT smoke path. |
| M1 Core kernel | Implemented (static-verified) | ACPI/MADT, xAPIC/IOAPIC, LAPIC timer calibration, SMP AP bring-up path, scheduler, sleep/wakeup, mutex/rwlock, slab. |
| M2 ABI groundwork | **Complete** (runtime-verified) | ring3 syscalls (write/read/brk/mmap/munmap/mprotect/clone/execve/wait4/exit/kill/rt_sigaction), fork/wait/exit, basic signals, static ELF64 loading, initramfs, embedded /init → /bin/abi_test lifecycle, static musl test binary (`/bin/musl_test`). |
| M3 Storage+VFS | **Core complete** | VFS (mounts, path resolution, per-task fd table/cwd), initramfs/devfs/procfs/ramfs, file syscall family, pipes/poll, virtio-blk (legacy PCI), GPT/MBR partition discovery, FAT32 `/fat` RW (minimal 8.3), ext2/3/4 `/mnt` read-only probe/mount. See `docs/M3.md`. |
| M4 Userspace/compat | In progress | Obj-C++ PID1 service manager (`/etc/init.rc`), interactive shell, core tools, unified framebuffer+keyboard+serial console (`/dev/fb0`, `/dev/kbd0`, fbcon), file-backed `mmap`, Linux syscall compat (mkdirat/renameat/unlinkat, PT_INTERP detection, thread-clone scaffold, eventfd/epoll stubs), GPT boot image. |

Build/static checks pass (`./scripts/ci-m0.sh`, `./scripts/ci-m1.sh`, `make user`, `make kernel-user`). Runtime-verified in QEMU/OVMF (SMP2): boot, ring3/syscall path, fork/wait/exec, signals, VFS/fat32/ext2, framebuffer TTY, static musl test, and Linux-compat tool execution.

## Native compiler progress (on xnu_xp)

| Language | Status | Proof |
|---|---|---|
| C | **Proven (end-to-end)** | TCC (static Linux binary) compiled+linked `/etc/hello.c` against musl sysroot on xnu_xp (`-static ...`), produced `/tmp/hello`, and xnu_xp executed it (`native C compile+run on xnu_xp`). |
| C++ | **Done (end-to-end, proven)** | On-OS `cc1plus` + `as` + `collect2/ld` (musl-native GCC toolchain, mounted from ext2) compiled+linked `hello.cpp` (`iostream`) to `/tmp/hello_cpp`; xnu_xp executed it (`native C++ compile+run on xnu_xp`). `g++ --version` also runs on xnu_xp. |
| Obj-C / Obj-C++ | Complete | Native ObjC/ObjC++ source compile+link+run proven on xnu_xp (QEMU/OVMF SMP2): `hello.m` and `hello.mm` compile with host-clang + musl sysroot and run with expected output (exit 0). Source fixes: fdtable sharing for CLONE_FILES threads, scheduler quantum (slice_start/g_need_resched), PT_INTERP dynamic loader, `/opt` ramfs prefix, `pkg` extractor (tar/tar.gz/.deb/.rpm), eventfd2/epoll fd semantics, futex race fix. See `docs/darwin-app-compat.md`. |

Notes: C/C++ proofs use static Linux ELF toolchains under the xnu_xp Linux-ABI subset (no dynamic loader/PT_INTERP yet). The full C++ toolchain is packaged on an ext2 disk image (not committed).

## Linux / Unix / macOS app compatibility (scaffold)

- Linux AppImage/.deb/.rpm: `pkg` extractor under `/opt/pkg` ramfs prefix; static-path verified (.deb, .tar.gz, .rpm); dynamic PT_INTERP loader verified; `/opt` ramfs mount; eventfd2/epoll/futex syscall stubs; fdtable sharing for CLONE_FILES threads; sched quantum (slice_start/g_need_resched). Broader syscall coverage (statx, signalfd, timerfd, ppoll, robust futexes, prctl, socket/networking, ioctl extensions) in progress. Writable persistent installs: ext2 is read-only; `/opt`/`/tmp` are ramfs (volatile); ext2/FAT writable package tree and 48-char name limit removal pending. Compression: xz/zstd payload detection added in extractor; most modern `.deb`/AUR packages use them. AUR/source packages: supported path is `.deb`/`.rpm`/`.tar` staged on disk; network-fetched PKGBUILDs not yet implemented. Graphics/input: fbdev present (`/dev/fb0`) with `FB_SET_MODE`/`FB_GET_INFO` ioctls; input via `/dev/input0` (keyboard + PS/2 mouse) and `SYS_input_event` (441); synthetic vblank via `SYS_fb_vblank_wait` (442) / `SYS_fb_vblank_count` (443); real KMS/DRM path planned (see `docs/kernel-display-subsystem.md`). Safety: no core-OS overwrite; default prefix `/opt/pkg` (ramfs); persistent option `/fat/pkg`.
- macOS/Darwin: see `docs/darwin-app-compat.md` (Mach-O/FAT detection in exec, Mach-O 64 loader for static x86_64 executables implemented; per-process Darwin syscall personality BSD-class subset done — Darwin `0x2000000 + n` numbers translated to Linux dispatch for Mach-O tasks; dyld still planned; XNU reference only). See `docs/kernel-alternatives-app-compat.md` for research on how other kernels/projects (darwinator, Darling, xnulinux, ...) do it.
- Kernel display subsystem (KMS/DRM + vblank): tracked separately in `docs/kernel-display-subsystem.md` (planned work item; not implemented).

## Layout

```text
src/boot/                 UEFI loader (PE32+)
src/kernel/arch/x86_64/   CPU/interrupt/syscall/SMP entry code
src/kernel/mm/            PMM, VMM, heap, slab
src/kernel/proc/          scheduler and synchronization primitives
src/kernel/exec/          ELF loader
src/kernel/include/       kernel headers
user/                     userspace stage 1 (crt, minimal libc/syscall stubs, Obj-C++ init)
scripts/                  image builder and CI/smoke scripts
docs/                     spec and milestone notes
xnu/                      local XNU reference checkout (audit only)
```

## Prerequisites

- `clang` and `ld.lld` (host toolchain; kernel is built for freestanding x86_64 targets)
- `python3`
- `nasm` (present in toolchain setup; not required by every current path)
- For boot testing: `qemu-system-x86_64` and OVMF/edk2 firmware

The image builder has a pure-Python FAT32 fallback, so `mkfs.fat`/`mtools` are optional.

## Local setup / AI certificate gate

This repo uses a local, gitignored AI-change certificate for AI-assisted changes.

After cloning, run once:

```sh
./scripts/setup-git-hooks.sh
```

For AI-assisted changes, `AI_CHANGE_CERTIFICATE.txt` must exist in the repo root and contain `Status: ACTIVE` (see `AGENTS.md`).
`scripts/check_ai_certificate.sh` checks this; git hooks run it in advisory mode by default (they cannot distinguish handmade vs AI commits). Set `STRICT_AI_CERT=1` to make the hook blocking. See `CONTRIBUTING.md`.

## Build

```sh
# Default M1 kernel (no embedded userspace init)
make

# Build the stage-1 userspace ELF
make user

# Build/link a kernel image with embedded /init (M2 smoke path)
make kernel-user

# Build a bootable FAT32 EFI image
make image

# Build a bootable image with embedded /init
make image-user
```

Static checks:

```sh
./scripts/ci-m0.sh
./scripts/ci-m1.sh
```

## Run

```sh
# Basic QEMU/OVMF boot (uses scripts/run_qemu.sh)
make run
```

For M1/M2 SMP smoke, run with SMP enabled and capture serial output. Example:

```sh
cp /usr/share/edk2/x64/OVMF_VARS.4m.fd /tmp/OVMF_VARS.fd
qemu-system-x86_64 \
  -machine q35 -m 512M -smp 2 -cpu qemu64 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/edk2/x64/OVMF_CODE.4m.fd \
  -drive if=pflash,format=raw,file=/tmp/OVMF_VARS.fd \
  -drive format=raw,file=build/os.img \
  -serial stdio -display none -no-reboot -no-shutdown
```

Adjust OVMF paths for your system.

## Expected serial markers

M0/M1 boot path:

```text
[boot] UEFI loader starting
[boot] kernel entered
[cpu] gdt/tss/sse initialized
[pmm] ...
[vmm] new PML4 loaded
[acpi] RSDP ok ...
[lapic] timer calibrated ...
[smp] ...
[sched] initialized ...
[boot] M1 core kernel alive. Halting.
```

M2 embedded-init path (`make image-user`):

```text
[elf] user image loaded entry=0x400000 ...
[boot] entering usermode /init
[init] hello from ObjC++ userspace
[init] pid=1
[syscall] exit code=0
```

## Design notes

- Target: x86_64, UEFI, SMP-first, higher-half monolithic kernel, W^X.
- Compatibility goal: selected Linux syscall ABI/ELF userspace subset (see spec for the v1 gate).
- Userspace stage 1 is Obj-C++-capable at the language/toolchain level (`.mm`), but does **not** yet include an Objective-C runtime/message-send implementation.
- XNU is consulted for subsystem behavior and audit questions only; implementation is intended to be clean-room.

## Documentation

- `docs/x86_64-linux-compat-os-spec.md` — product/ABI/architecture plan
- `docs/M0.md` — M0 milestone notes
- `docs/M1.md` — M1 milestone notes and current verification status
- `docs/kernel-alternatives-app-compat.md` — research: kernels/projects for running macOS and Unix-like apps

## License / provenance

This repository is licensed under the **MIT NON-AI License** (`LICENSE`, Copyright (c) 2026 alex5ad), adapted from the MIT license with explicit restrictions against AI/ML training, dataset inclusion, and AI-system reuse/monetization without written permission. This is a source-available restriction and is **not** an OSI-approved “open source” license.

The `xnu/` directory, when present locally, is a separate upstream reference checkout and remains under its own APSL 2.0 license (`xnu/APPLE_LICENSE`).
