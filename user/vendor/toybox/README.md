# Vendored Toybox (userspace coreutils)

This directory vendors the **prebuilt static musl x86_64 Toybox** multicall
binary shipped in the xnu_xp initramfs as `/bin/toybox`, plus everything
needed to reproduce it.

| File | Purpose |
|---|---|
| `toybox` | Static x86_64 musl binary (committed; ~250 KB), installed as `/bin/toybox`. |
| `toybox.config` | Exact kconfig `.config` used (42 curated applets + full Toybox multiplexer). |
| `UPSTREAM_COMMIT` | Pinned upstream commit (landley/toybox). |
| `build_toybox.sh` | Re-fetch upstream at the pinned commit, configure, stub, build, install. |
| `stub-include/linux/falloc.h` | Minimal kernel-UAPI stub needed by the portable build. |

## Why a curated applet set?

A full `make defconfig` enables ~230 applets, including hardware and
filesystem tools (`i2c*`, `gpio*`, `losetup`, `hwclock`, `rfkill`, `mount`,
`fsck`, ...) that require many Linux UAPI headers and kernel features xnu_xp
does not implement.  The curated set is the portable coreutils subset:

```
basename cat chmod cksum cmp cp mv cut dirname echo expand false fold
grep head id install link ln ls mkdir mknod printf pwd readlink realpath
rm rmdir seq sleep sort sync tail tee test touch true uname unlink wc
whoami yes
```

Invoke applets through the multicall binary:

```
/bin/toybox ls -l /bin
/bin/toybox cat /etc/hello.txt
```

(The initramfs format has no symlink entries, so applet-name symlinks are not
created; the in-tree minimal `/bin/ls`, `/bin/cat`, ... remain available too.)

## Rebuilding

```sh
./build_toybox.sh                 # uses /usr/bin/musl-gcc
MUSL_CC=/path/to/musl-gcc ./build_toybox.sh /tmp/opencode/toybox_build
```

Then rebuild the OS image from the repo root:

```sh
make -j4 image-user MUSL_CC=/usr/bin/musl-gcc
```

## Pitfall: do not disable `CONFIG_TOYBOX`

The config filter must keep `CONFIG_TOYBOX=y` and all `CONFIG_TOYBOX_*`
infrastructure symbols.  If `CONFIG_TOYBOX` is turned off, Toybox compiles a
*standalone* binary whose `main()` ignores `argv[1]` and runs the first applet
in `toy_list` (typically `true`): every invocation exits 0 with no output.
This produced a false "it runs" result in early QEMU testing; host-side
`./toybox echo hi` must print `hi` before the binary is considered good.

## License

Toybox is licensed under the **0BSD** license (see upstream `LICENSE`).
Upstream: https://github.com/landley/toybox
