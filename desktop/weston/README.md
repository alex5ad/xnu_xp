# Weston + Xwayland preparation (xnu_xp)

This directory is a stub for building Weston (Wayland reference compositor)
and Xwayland (X11 compatibility server for Weston) on xnu_xp.

## What is required from the kernel (still missing)

Weston + Xwayland will not run until these kernel subsystems exist:

1. **KMS/DRM** — mode setting, page flip, vblank interrupt, cursor. (The
   new `FB_SET_MODE` ioctl gives a virtual mode change, but no real KMS.)
2. **Input** — `/dev/input0` now exists (keyboard events via `SYS_input_event`
   and the `input0` device read path). Mouse input is still missing.
3. **Shared memory** for X11/Wayland clients (`shmget`/`shm_open`, `/dev/shm`).
4. **Fonts / text rendering** — a compositor needs to draw text.

## What is already available (Phase 0/1)

- Framebuffer `/dev/fb0` with `ioctl(0x4600)` (FB_GET_INFO) and
  `ioctl(0x4601)` (FB_SET_MODE).
- Input: `/dev/input0` device; `SYS_input_event` (441) syscall.
- Static Linux ELF userspace (musl/TCC/GCC/Zig) and `/opt/pkg` package tool.

## Build

A real Makefile will build weston from source (e.g., from `/opt/pkg` or a
checkout). This stub only marks the directory.
