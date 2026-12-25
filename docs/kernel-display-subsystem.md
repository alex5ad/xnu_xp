# Kernel: Display Subsystem (KMS/DRM + VBlank) — Work Item

Status: **substitute path implemented; real KMS/DRM not achievable in
this environment (no KMS device / display hardware)**.

## Priority list (display-server prerequisites, top to bottom)

1. **KMS/DRM + real vblank** (mode set/query, page flip, vblank IRQ).
   *Not achievable in this environment.* Substitute (see
   "Alternatives considered"): synthetic vblank via
   `SYS_fb_vblank_wait` (syscall 442) and `SYS_fb_vblank_count`
   (syscall 443), with the framebuffer mode path (`FB_SET_MODE` /
   `FB_GET_INFO` ioctls on `/dev/fb0`) and the page-flip substitute
   (`FB_FLIP` ioctl 0x4602 on `/dev/fb0`).
2. **Shared memory** for X11/Wayland clients (`shmget`/`shm_open`, `/dev/shm`).
3. **Fonts / text rendering** (general glyph/rendering path for a compositor UI).
4. **A display server** that supports both Wayland and X11 (Weston + Xwayland).

The currently achievable path (Mac OS X / helloSystem-lookalike custom
desktop on `/dev/fb0`) is unaffected and remains the main goal.

## Alternatives considered

- **Alternative A (chosen): software substitute.** Use the existing
  virtual framebuffer (`/dev/fb0`) as the display surface:
  - mode set/get via `ioctl(0x4601)` (FB_SET_MODE) and `ioctl(0x4600)`
    (FB_GET_INFO) → `devfs_set_framebuffer_mode()` / `devfs_get_framebuffer()`.
  - vblank: synthetic, driven by the LAPIC timer tick counter
    (`g_timer_ticks`); primitives `SYS_fb_vblank_wait` (442, spin until
    the tick counter advances by n) and `SYS_fb_vblank_count` (443,
    return the current tick/vblank count).
  - input: `/dev/input0` (keyboard + PS/2 mouse events) and the
    `SYS_input_event` (441) syscall.
  - page flip: `ioctl(0x4602)` (FB_FLIP) on `/dev/fb0` — flat copy of
    a user buffer (`src`, `len`) into the framebuffer at offset 0;
    `tear=1` waits for the next vblank before the copy.
  This is the path the custom desktop (Mac OS X / helloSystem-lookalike)
  uses; no KMS/DRM is involved.
- **Alternative B: Weston + Xwayland.** Requires real KMS/DRM (mode set,
  page flip, vblank IRQ) plus input, shm and fonts; blocked here.
- **Alternative C: Xvfb.** X11 only; no Wayland support.

## Goal

Provide the kernel-level display infrastructure that a display server
(Wayland compositor such as Weston, or an X.Org Server) needs to:
- set/query display modes,
- flip the display (page copy) with tearing control,
- receive a vblank signal at the display refresh rate.

(See "Alternatives considered" for the substitute that is actually used.)

## Current state (what exists)

- Framebuffer device `/dev/fb0` (chardev), with:
  - `ioctl(0x4600)` FB_GET_INFO → `struct fb_info_user_k {base,size,width,height,stride,bpp}`
  - `ioctl(0x4601)` FB_SET_MODE → `struct fb_mode_user_k {width,height,stride,bpp}` → `devfs_set_framebuffer_mode()`
  - `ioctl(0x4602)` FB_FLIP → `struct fb_flip_user_k {src,len,stride,tear}` → flat copy of a user buffer into the framebuffer at offset 0 (see Alternative A)
- Console device with TIOCGWINSZ stub.
- Input: `/dev/input0` (keyboard + PS/2 mouse events via `SYS_input_event` / `devfs_input_next`).
- Vblank substitute: `SYS_fb_vblank_wait` (442) and `SYS_fb_vblank_count` (443).
- Linux syscall subset (open/read/write/mmap/ioctl/poll/clone/futex/eventfd/epoll, PT_INTERP dynamic loader, etc.).

## Required components (in order)

1. **KMS/DRM driver** (new subsystem, e.g. `src/kernel/drivers/kms.c`):
   - Mode set/query (CRTCs, mode list, mode switch).
   - Page flip (copy buffer to display memory) with optional tearing.
   - Vblank interrupt/schedule (IRQ line, periodic tick).
   *Not achievable in this environment; substitute is Alternative A.*
2. **Vblank** (software/kernel-level):
   - A counter incremented at the display refresh rate.
   - A primitive to wait for the next vblank (e.g., `SYS_fb_vblank_wait(timeout)`).
   - *Step taken (synthetic)*: `SYS_fb_vblank_wait(n)` (n = ticks) spins
     until `g_timer_ticks` advances by `n`, giving a vsync-wait primitive
     (`SYS_fb_vblank_wait`, syscall 442).
   - *Step taken (observable)*: `SYS_fb_vblank_count` (syscall 443) returns
     the current vblank/frame count (backed by `g_timer_ticks`).
3. **Page flip** (copy buffer to display memory) with optional tearing.
   *Step taken (substitute)*: `FB_FLIP` ioctl (request 0x4602) on
   `/dev/fb0` — flat copy of a user buffer (`src`, `len`) into the
   framebuffer at offset 0; `tear=1` waits for the next vblank
   before the copy.
4. **Integration**:
   - Keep `/dev/fb0` as the dumb framebuffer device; KMS/DRM would own the
     mode/flip path and feed the fb.
   - Expose the vblank counter to userspace (e.g., `/dev/fb0` ioctl or a
     dedicated device).
5. **Client shared memory** (separate item, already planned): `shmget`/`shm_open`,
   `/dev/shm` — required by X11/Wayland clients.

## Milestones

M1: KMS mode set/query (virtual modes only, no IRQ). *(Substitute: FB_SET_MODE/FB_GET_INFO.)*
M2: vblank tick + `SYS_fb_vblank_wait`. *(Done as synthetic substitute.)*
M3: page flip (copy to framebuffer with optional tearing control). *(Done as FB_FLIP ioctl (0x4602) on /dev/fb0: flat copy of a user buffer to fb offset 0; tear=1 waits for a vblank first.)*
M4: input integration with display (mouse already added). *(Done.)*

## Why not done now

KMS/DRM+vblank requires hardware/emulator paths that cannot be validated in
this environment; it is tracked here as a separate work item. The
Mac OS X / helloSystem-lookalike desktop path (custom WM on `/dev/fb0`) is
the currently achievable goal and is unaffected.
