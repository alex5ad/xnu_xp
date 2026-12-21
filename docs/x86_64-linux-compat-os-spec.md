# x86_64 Linux-Compatibility OS — Research & Build Plan

## Objective (non-hobby/teaching)

Build a production-grade x86_64 operating system means delivering a stable ABI, SMP-capable kernel, hardened memory/security model, real storage/network stack, driver model, install/update path, and a test/CI pipeline—not just booting to a shell.

XNU source (cloned for reference): `/home/alex/Documents/xnu_xp/xnu`
- Repo: `https://github.com/apple-oss-distributions/xnu.git`
- Local ref: `main` @ `f6217f8` (`xnu-12377.1.9`)
- License: APSL 2.0 (`xnu/APPLE_LICENSE`)

**Policy:** XNU is a **reference/audit source only** (not a portable base). Apple-coupled boot/toolchain/drivers and APSL obligations mean implementation should be clean-room; do not copy code without explicit license/provenance review.

---

## 1) Product spec (v1)

- **Compatibility target:** Linux userspace ABI subset (x86_64 SysV ELF, Linux syscall numbers/ABI for selected calls, `/proc`/`/dev` basics, ELF auxv, shebangs). No 32-bit compat, no BIOS boot path.
- **Supported platform (v1):** x86-64-v2 CPU, UEFI, ACPI, APIC/x2APIC, PCIe, virtio-blk/net/console, AHCI/NVMe, e1000-class NIC, serial+framebuffer console.
- **Kernel model:** monolithic, modular drivers, preemptive SMP, higher-half, W^X.
- **Guarantees:** stable syscall ABI for implemented calls; versioned on-disk FS format; crash-dump/symbolized diagnostics; reproducible builds.
- **Non-goals (v1):** X11/Wayland GPU stack, USB full stack, 32-bit, full Linux feature parity, live patching.

### ABI subset (v1 gate)

- Process/lifecycle: `read/write/open/close/openat/lseek/mmap/mprotect/munmap/brk/arch_prctl/clone/execve/wait4/exit/exit_group/getpid/gettid/futex`
- FS: `stat/fstat/newfstatat/getdents64/mkdir/rmdir/unlink/rename/pipe2/dup/dup2/fcntl/ioctl` (minimal)
- Scheduling/time: `nanosleep/clock_gettime/getrandom/sched_yield`
- Net (phase 3): `socket/bind/listen/accept/connect/sendto/recvfrom/epoll_*`
- ABI details to freeze: syscall numbers/args/errno, signal numbers/frames, `clone` flags subset, auxv, TLS (`FS_BASE`), ELF loader behavior.

---

## 2) System architecture

```text
UEFI loader -> kernel (ELF, higher-half)
  [arch/x86_64]  boot, GDT/IDT/TSS, syscall, traps, SMP, ACPI/APIC, timers
  [mm]           pmm, vmm/pmap, kheap, vm objects/page cache, fault/COW
  [sched]        threads/processes, runqueues, wait/sleep, futex
  [syscall]      entry/dispatch, uaccess, signal delivery, vDSO
  [vfs]          namei, vnode/inode, fd table, page cache, mount
  [fs]           initramfs, devfs/procfs, ext4(or custom journaled FS), FAT32
  [block]        gpt, blk queue, virtio-blk, ahci/nvme
  [net]          sockets, tcp/ip, virtio-net/e1000
  [drivers]      bus/ACPI/PCIe, DMA/IOMMU, console/input
  [userland]     libc, init, shell, coreutils subset, net tools
```

**Memory/layout contract (fix early):**
- Kernel higher-half base (e.g. `0xFFFF_8000_0000_0000`+), direct phys map region, kernel heap region, MMIO region, per-CPU region, user space below canonical hole.
- 4K base pages; 2M/1G huge pages for kernel/direct map where safe.
- W^X: no writable+executable mappings; user stack NX; kernel text RO.

---

## 3) Kernel subsystem design + XNU files to audit

Use each XNU file to answer the listed design questions; implement independently.

### A. Boot / CPU bring-up / entry

| Build | XNU audit (read for behavior/edge cases) | Design notes |
|---|---|---|
| UEFI loader, memory map, kernel ELF load, higher-half jump | `pexpert/i386/pe_init.c`, `pexpert/i386/boot_images.h`, `osfmk/i386/AT386/model_dep.c` (if present in tree variants) | XNU is Apple-boot-coupled; take only conceptual boot-state handoff. |
| Early init, CPU state, GDT/TSS/IDT | `osfmk/i386/i386_init.c`, `osfmk/x86_64/start.s`, `osfmk/x86_64/locore.s`, `osfmk/i386/mp_desc.c` | Define per-CPU GDT/TSS/IST; IST for NMI/DF/MCE/#PF. |
| Trap/interrupt entry & return | `osfmk/x86_64/idt64.s`, `osfmk/i386/trap.c`, `osfmk/i386/trap_native.c` | Separate paths: exception, IRQ, syscall, IPI. Validate swapgs/user-kernel transitions. |
| Syscall entry (`syscall/sysret`) | `osfmk/x86_64/idt64.s` (syscall/sysenter handlers), `osfmk/x86_64/locore.s` | Configure MSR_LSTAR/STAR/SFMASK; Linux ABI uses `syscall` not sysenter. |

**Acceptance:** boots on QEMU/HW, prints over serial, handles #UD/#GP/#PF, returns from timer IRQ.

### B. Physical/virtual memory

| Build | XNU audit | Design notes |
|---|---|---|
| PMM (frames, zones, NUMA) | `osfmk/vm/vm_page.c`, `osfmk/vm/vm_resident.c` | Buddy+per-CPU freelists; track memtype/NUMA; bootmem -> full PMM handoff. |
| Pmap (page tables, TLB, PCID) | `osfmk/i386/pmap.h`, `osfmk/i386/pmap_x86_common.c`, `osfmk/x86_64/pmap.c` | Define pmap API: `create/destroy/enter/remove/protect/switch/activate`. Handle TLB shootdowns/IPIs, global pages, PCID. |
| Kernel VM / heap | `osfmk/vm/vm_map.c`, `osfmk/vm/vm_kern.c`, `osfmk/kern/zalloc.c` (or kalloc paths) | Slab for kernel objects; vm_map for kernel regions; guard/redzone in debug. |
| Fault/COW/page cache | `osfmk/vm/vm_fault.c`, `osfmk/vm/vm_pageout.c`, `osfmk/vm/vm_object.c` | Fault path: lookup -> allocate -> copy/COW -> map -> retry rules. |
| copyin/copyout | `osfmk/x86_64/copyio.c` | SMAP-safe, fault-recovering user access; never trust user pointers. |

**Acceptance:** user/kernel address-space isolation, COW fork, mmap file/anon, OOM behavior defined, stress-tested.

### C. SMP, interrupts, time

| Build | XNU audit | Design notes |
|---|---|---|
| ACPI/MADT, AP startup | `osfmk/i386/mp.c`, `osfmk/i386/mp_desc.c`, `osfmk/i386/acpi.c`, `osfmk/i386/cpu.c` | INIT/SIPI/SIPI; per-CPU stacks/GS; CPU online/offline state machine. |
| APIC/x2APIC/IPIs | `osfmk/i386/lapic.c`, `osfmk/i386/lapic_native.c` | IPI vectors: TLB shootdown, reschedule, panic stop. |
| Timers/timekeeping | `osfmk/i386/tsc.c`, `osfmk/i386/hpet.c`, `osfmk/i386/rtclock.c` | TSC calibration; monotonic/clock_gettime; tickless later. |
| Topology/CPU features | `osfmk/i386/cpuid.c`, `osfmk/i386/cpu_topology.c`, `osfmk/i386/cpu_threads.c` | Feature mask drives enablement (SMEP/SMAP/PCID/FSGSBASE). |

**Acceptance:** N CPUs online, cross-CPU TLB shootdown correct, stable clock under load.

### D. Scheduler / threads / synchronization

| Build | XNU audit | Design notes |
|---|---|---|
| Thread/task model | `osfmk/kern/thread.c`, `osfmk/kern/task.c`, `osfmk/kern/sched_prim.c` | Linux-like task/thread (share-mm flag) mapping; states: runnable/running/blocked/zombie. |
| Context switch | `osfmk/x86_64/cswitch.s`, `osfmk/i386/pcb_native.c` | Save/restore callee-saved, FPU/XSAVE (lazy or eager), FS/GS base, kernel stack. |
| Scheduler | `osfmk/kern/sched_prim.c`, `osfmk/kern/processor.c`, `osfmk/kern/sched_*.c`, `doc/scheduler/` | v1: per-CPU runqueues + CFS-like or fixed-priority RR; load balance; preemption points. |
| Wait/sleep/locks | `osfmk/kern/locks.c`, `osfmk/kern/waitq.c`, `doc/primitives/` | Spinlock, mutex, rwsem, cond/waitq; priority inheritance optional later. |

**Acceptance:** preemptive multitasking, no lost wakeups, lockdep-like assertions in debug.

### E. Syscalls / process / Linux ABI

| Build | XNU audit | Design notes |
|---|---|---|
| Syscall dispatch table | `bsd/kern/syscalls.master`, `bsd/kern/init_sysent.c` (generated), `osfmk/x86_64/idt64.s` | Generate/table-drive Linux syscall numbers; per-syscall arg types/tracing hooks. |
| Process exec/fork/wait/exit | `bsd/kern/kern_exec.c`, `bsd/kern/kern_fork.c`, `bsd/kern/kern_proc.c`, `bsd/kern/kern_exit.c` | `execve` ELF loader + auxv + TLS; `clone` subset; `wait4`. |
| FD / generic I/O syscalls | `bsd/kern/sys_generic.c`, `bsd/kern/kern_descrip.c` | fd table, refcounted file objects, poll/epoll readiness. |
| Signals | `bsd/kern/kern_sig.c` (and arch signal delivery) | Signal frame layout must match Linux x86_64 ABI for implemented signals. |
| VM-related syscalls | `bsd/kern/kern_mman.c` (or equivalent mmap path), `osfmk/vm/vm_map.c` | `mmap/mprotect/munmap/brk` semantics aligned to Linux subset. |

**Acceptance:** run static Linux x86_64 ELF (musl-built) for implemented syscall set; pass syscall conformance tests.

### F. VFS / filesystem / storage

| Build | XNU audit | Design notes |
|---|---|---|
| VFS core | `bsd/vfs/vfs_subr.c`, `bsd/vfs/vfs_syscalls.c`, `bsd/vfs/vfs_lookup.c`, `bsd/vfs/vfs_cache.c` | vnode/inode ops, dcache, mount table, path lookup, permissions. |
| File I/O / page cache | `bsd/vfs/vfs_bio.c`, `bsd/vfs/vfs_cluster.c`, `bsd/vfs/vfs_vm.c` | Unified page cache (file pages == VM pages). |
| Concrete FS impl patterns | `bsd/miscfs/`, `bsd/vfs/` (vnodeops shape) | Implement initramfs/devfs/procfs first; then ext4/FAT32 driver. |
| Block/device | `bsd/dev/` (`i386/`, generic), `bsd/kern/subr_disk.c` | block layer + GPT; virtio-blk then AHCI/NVMe. |

**Acceptance:** mount root FS, persist data across reboot, fsck recovers from power-cut simulation.

### G. Networking

| Build | XNU audit | Design notes |
|---|---|---|
| Socket/mbuf layering | `bsd/kern/uipc_socket.c`, `bsd/kern/uipc_syscalls.c`, `bsd/kern/uipc_mbuf.c` | Socket/file integration, send/recv path, backlog, nonblocking. |
| TCP/IP stack | `bsd/netinet/`, `bsd/netinet6/` | Large; consider proven stack integration (lwIP/smoltcp port) behind internal netif API for v1. |
| Driver interface | `bsd/net/if_*.c` | NIC RX/TX rings, interrupts/MSI-X, NAPI-like polling. |

**Acceptance:** ping/TCP echo on virtio-net; survive packet-loss/fuzz tests.

### H. Security / debug / reliability

| Build | XNU audit | Design notes |
|---|---|---|
| Panic/debugger/backtrace | `osfmk/kdp/`, `osfmk/i386/panic_hooks.c`, `osfmk/kern/debug.c`, `doc/debugging/` | Panic, stack trace, kernel dump, serial console, remote GDB stub. |
| Sanitizers/observability | `san/` (KASAN), `osfmk/kern/kpc_*`, `doc/observability/` | KASAN/UBSAN builds; tracing ring buffer; counters. |
| MAC/permissions model | `security/` (mac_framework), `bsd/kern/kern_cred.c` | Start with Unix DAC; keep hook points for LSM-like policy later. |

---

## 4) Implementation plan (engineering-grade)

### Repo/toolchain (Phase 0)
- Cross toolchain: clang/lld + `x86_64-unknown-none-elf` target, NASM, QEMU, GDB, OVMF.
- Layout: `boot/ kernel/arch/x86_64/ kernel/mm/ kernel/sched/ kernel/sys/ kernel/vfs/ kernel/fs/ kernel/net/ kernel/drivers/ libc/ userland/ tests/ docs/`.
- CI: build, boot-smoke (QEMU), syscall tests, fs tests, fuzz (syscall args, FS images, packets), clang-tidy/scan-build, KASAN/UBSAN builds.

### Milestones + exit criteria

1. **M0 Boot:** UEFI->kernel, serial, PMM/VMM map, IDT/PF handler, panic+backtrace. (QEMU+1 HW)
2. **M1 Core kernel:** slab heap, APIC timer, SMP online, scheduler, sleep/wakeup, mutex/rwlock.
3. **M2 Usermode/Linux ABI base:** ring3, `syscall/sysret`, ELF loader, `mmap/brk/fork/exec/wait/exit`, basic signals, run static musl binaries.
4. **M3 Storage+VFS:** VFS, initramfs/devfs/procfs, virtio-blk + GPT, persistent FS + fsck, shell/userland.
5. **M4 Net+drivers:** virtio-net/e1000, sockets/TCP/IP subset, epoll, DHCP client in userland.
6. **M5 Hardening/productization:** KASLR, SMEP/SMAP enforcement audit, IOMMU, KASAN/lockdep in CI, perf targets, installer/image builder, ABI test suite, docs.

### Realistic staffing/risk

- Minimum serious team: 4–8 engineers (kernel/mm, arch/sched, fs/storage, net/drivers, toolchain+CI/QA).
- Highest risk: Linux-ABI edge cases, journaling FS correctness, driver/hardware matrix, network stack maturity. Mitigate with conformance suites, fuzzing, and narrow v1 HW matrix.

---

## 5) Key risks / decisions to settle early

- **ABI choice (locked):** Linux-compat subset (A). Define exact syscall/errno/signal table as the contract.
- **Filesystem & network scope:** writing a robust journaling FS and TCP/IP stack from scratch is high-risk; define buy/build boundaries.
- **Driver coverage:** real-hardware support is the long tail; prioritize virtio + a small, explicit HW matrix.
- **License hygiene:** XNU is APSL 2.0. Safe to study; any code reuse/import creates APSL obligations and provenance requirements—keep clean-room/reference-only policy.
- **Team:** needs kernel, drivers/storage, networking, toolchain/userland, and QA/infra ownership.

## Concrete next step

Implement M0 in this workspace (bootloader + kernel skeleton + serial + IDT/PMM/VMM) with QEMU CI; use the XNU files above as the audit checklist per subsystem.
