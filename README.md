# xnu_xp

A small x86_64 operating-system project targeting a **Linux userspace ABI subset** (v1), built from scratch in freestanding C/assembly with a UEFI boot path.

The kernel and bootloader are original project code. The local `xnu/` tree is used as a **reference/audit source only** (behavior/edge-case study), not as a portable base and not as copied implementation code. See `xnu/APPLE_LICENSE` (APSL 2.0) and the project policy in `docs/x86_64-linux-compat-os-spec.md`.

## Status

This is an early bring-up kernel, not a production OS.

| Milestone | Status | Notes |
|---|---|---|
| M0 Boot/skeleton | Implemented | UEFI loader, higher-half kernel, GDT/TSS/IST, IDT/ISR, PMM/VMM, heap, serial, PIC/PIT smoke path. |
| M1 Core kernel | Implemented (static-verified) | ACPI/MADT, xAPIC/IOAPIC, LAPIC timer calibration, SMP AP bring-up path, scheduler, sleep/wakeup, mutex/rwlock, slab. |
| M2 ABI groundwork | **Complete** (runtime-verified) | ring3 syscalls (write/read/brk/mmap/munmap/mprotect/clone/execve/wait4/exit/kill/rt_sigaction), fork/wait/exit, basic signals, static ELF64 loading, initramfs, embedded /init → /bin/abi_test lifecycle, static musl test binary (`/bin/musl_test`, write-based). |
| M3 Storage+VFS | In progress | VFS core (mounts, path resolution, per-task fd table), initramfs/devfs/procfs/ramfs backends, file syscall family (open/read/write/lseek/fstat/dup/getdents64/pipe/...). virtio-blk + GPT + persistent FS are later M3 steps. See `docs/M3.md`. |

Build/static checks pass (`./scripts/ci-m0.sh`, `./scripts/ci-m1.sh`, `make user`, `make kernel-user`). The M2 runtime path was validated in QEMU/OVMF (SMP bring-up, ring3/syscall path, fork/wait/exit, basic signals, mmap/brk/mprotect/munmap, execve, and a static musl test binary). See `docs/M2.md` for the expected serial output and known limitations.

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

This repo requires a local, gitignored AI-change certificate before builds/commits.

After cloning, run once:

```sh
./scripts/setup-git-hooks.sh
```

Ensure `AI_CHANGE_CERTIFICATE.txt` exists in the repo root and contains `Status: ACTIVE`.
`make` targets and the pre-commit hook run `scripts/check_ai_certificate.sh` and will fail if the certificate is missing/inactive. See `CONTRIBUTING.md`.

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

## License / provenance

This repository is licensed under the **MIT NON-AI License** (`LICENSE`, Copyright (c) 2026 alex5ad), adapted from the MIT license with explicit restrictions against AI/ML training, dataset inclusion, and AI-system reuse/monetization without written permission. This is a source-available restriction and is **not** an OSI-approved “open source” license.

The `xnu/` directory, when present locally, is a separate upstream reference checkout and remains under its own APSL 2.0 license (`xnu/APPLE_LICENSE`).
