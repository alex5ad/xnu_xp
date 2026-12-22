# Userspace plan (post-M2)

Current state (M2, runtime-verified in QEMU/OVMF): ring3 user mode with a Linux
x86_64 syscall subset (`write`, `read`, `brk`, `mmap`, `munmap`, `mprotect`,
`clone`, `execve`, `wait4`, `exit`/`exit_group`, `getpid`/`gettid`, `kill`,
`rt_sigaction`, `rt_sigprocmask`, `rt_sigreturn`, `futex`, `clock_gettime`,
`nanosleep`, `arch_prctl`), static ELF64 loading, fork/wait/exit, basic
signals, an initramfs (`/init`, `/bin/abi_test`, `/bin/musl_test`).

## Immediate userspace steps (no kernel changes required)

The existing syscall subset is enough to build several static userspace
programs with the freestanding user toolchain (Obj-C/Obj-C++):

- `/bin/hello` — `write`, `getpid`, `exit`.
- `/bin/calc` — `brk` + `mmap` + `munmap` + `mprotect` (already covered by
  `abi_test`, but as a standalone program).
- `/bin/forkwait` — `clone`, `wait4`, child `exit(7)`.
- `/bin/sigtest` — `rt_sigaction`, `kill`, `rt_sigprocmask`, signal handler
  via the restorer trampoline.
- `/bin/exec` — `execve` chaining (`/init` → `/bin/abi_test` → `/bin/musl_test`
  already exercises this path).

Build them with the existing user toolchain (`user/Makefile` pattern) and add
them to the initramfs via `scripts/make_initramfs.py NAME=FILE ...`.

## Kernel prerequisites for richer userspace

1. **musl `printf`/stdout**: the musl static test currently uses `write()`
   because musl's static startup needs TLS setup. Add `set_thread_area`
   (syscall 205) or `arch_prctl(ARCH_SET_FS)` with a real FS-base value
   mapped into the user PML4; then switch `user/apps/musl_test.c` back to
   `printf`.
2. **File syscall family**: `open`/`close`, `read`, `write`, `lseek`, `fstat`,
   `dup`/`dup2`, `access`, `getdents64`, `readv`/`writev` completion.
   These need the VFS (M3).
3. **sigpending`, `sigsuspend`, `sigaltstack` and full `rt_sigprocmask`
   semantics.
4. **User-mode page fault handling** (SIGSEGV delivery/fixup) so bad user
   addresses fault into the kernel instead of halting the VM.

## M3 (Storage+VFS) and beyond

Per the spec roadmap:

- **M3 Storage+VFS**: initramfs (exists), devfs, procfs; virtio-blk;
  GPT/persistent filesystem; shell/userland programs that list files.
- **M4 Net+drivers**: virtio-net, sockets/TCP subset, epoll, DHCP client.
- **M5 Hardening/productization**: KASLR, SMEP/SMAP enforcement, IOMMU,
  KASAN/lockdep in CI, ABI conformance suite, docs.

Ordering principle: close the remaining simple Linux-ABI gaps (futex
requeue, readv/writev completion, access) only after the VFS is in place,
since most of them are thin wrappers over the VFS.
