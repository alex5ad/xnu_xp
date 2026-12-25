# Weston + Xwayland preparation (xnu_xp)

This directory is a stub for building Weston (Wayland reference compositor)
and Xwayland (X11 compatibility server for Weston) on xnu_xp.

## What is required from the kernel (still missing)

Real KMS/DRM is not achievable in this environment (no KMS device/display
hardware). Weston + Xwayland will not run on the current kernel. What is
still missing for the Weston+Xwayland path:

1. **KMS/DRM** — mode setting, page flip, vblank interrupt, cursor.
   (The current kernel only has a virtual framebuffer: `/dev/fb0` with
   `FB_SET_MODE`/`FB_GET_INFO` ioctls.)
2. **Shared memory** for X11/Wayland clients (`shmget`/`shm_open`, `/dev/shm`).
3. **Fonts / text rendering** — a compositor needs to draw text.

## What is already available (Phase 0/1 + vblank substitute)

- Framebuffer `/dev/fb0` with `ioctl(0x4600)` (FB_GET_INFO),
  `ioctl(0x4601)` (FB_SET_MODE), and `ioctl(0x4602)` (FB_FLIP, the
  page-flip substitute: flat copy of a user buffer into the fb at
  offset 0; `tear=1` waits for a vblank first).
- Input: `/dev/input0` device (keyboard + PS/2 mouse events); `SYS_input_event`
  (441) syscall.
- Vblank substitute: `SYS_fb_vblank_wait` (442) and `SYS_fb_vblank_count`
  (443).
- Static Linux ELF userspace (musl/TCC/GCC/Zig) and `/opt/pkg` package tool.

## Build

A real Makefile will build weston from source (e.g., from `/opt/pkg` or a
checkout). This stub only marks the directory.
