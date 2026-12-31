#!/usr/bin/env bash
# Reproducible build for the vendored Toybox binary shipped at
# user/vendor/toybox/toybox (static musl x86_64).
#
# Why this exists:
#   - The xnu_xp build host has musl-gcc but no Linux kernel UAPI headers
#     on the musl include path, so a single stub (linux/falloc.h) is needed
#     for the portable build.
#   - We ship a curated set of ~42 coreutils applets (see APPLETS below);
#     the full defconfig pulls in hardware/filesystem applets that need many
#     more kernel headers and features the xnu_xp kernel does not implement.
#
# IMPORTANT: the config filter MUST preserve CONFIG_TOYBOX=y.  If the
# multiplexer symbol is disabled, Toybox builds a "standalone" binary whose
# main() runs the first applet in toy_list (typically `true`) and silently
# ignores all arguments -- exit 0 with no output.  This exact failure happened
# when the filter treated "toybox" as an applet name and disabled it.
#
# Usage:
#   ./build_toybox.sh [workdir]
# Default workdir: /tmp/opencode/toybox_build
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK="${1:-/tmp/opencode/toybox_build}"
COMMIT="$(cat "$HERE/UPSTREAM_COMMIT")"
REPO="https://github.com/landley/toybox.git"

# Curated applet set (config symbol names, lower-cased, _ -> -).
APPLETS=(
  basename cat chmod cksum cmp cp mv cut dirname echo expand false fold
  grep head id install link ln ls mkdir mknod printf pwd readlink realpath
  rm rmdir seq sleep sort sync tail tee test touch true uname unlink wc
  whoami yes
)

mkdir -p "$WORK"
if [ ! -d "$WORK/toybox_src/.git" ]; then
  git clone "$REPO" "$WORK/toybox_src"
fi
cd "$WORK/toybox_src"
git fetch --depth 1 origin "$COMMIT" 2>/dev/null || true
git checkout -q "$COMMIT"

make defconfig >/dev/null

python3 - "${APPLETS[@]}" <<'PYEOF'
import sys
safe = set(sys.argv[1:])
with open('.config') as f:
    lines = f.readlines()
out = []
for line in lines:
    if line.startswith('CONFIG_') and line.strip().endswith('=y'):
        var = line.split('=')[0]
        # Preserve all Toybox infrastructure symbols (multiplexer, help,
        # fork, ...).  Only applet symbols are filtered.
        if var.startswith('CONFIG_TOYBOX'):
            out.append(line)
            continue
        name = var[len('CONFIG_'):].lower().replace('_', '-')
        if name in safe:
            out.append(line)
        else:
            out.append(f'# {var} is not set\n')
    else:
        out.append(line)
with open('.config', 'w') as f:
    f.writelines(out)
PYEOF

# Kernel UAPI header stubs (only what the curated applet set includes).
mkdir -p "$WORK/inc/linux"
cp "$HERE/stub-include/linux/falloc.h" "$WORK/inc/linux/falloc.h"

CC="${MUSL_CC:-/usr/bin/musl-gcc}"
CC="$CC" \
CFLAGS="-I$WORK/inc -static -std=gnu11" \
LDFLAGS="-static" \
make -j"$(nproc)" toybox

install -m 755 toybox "$HERE/toybox"
echo "installed $HERE/toybox"
"$HERE/toybox" echo "toybox rebuilt OK"
