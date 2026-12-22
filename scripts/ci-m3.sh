#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

./scripts/check_ai_certificate.sh
./scripts/ci-m1.sh
make image-user

echo "== M3 static checks =="
NM_OUT="$(nm -n build/kernel.elf)"
[[ "$NM_OUT" == *vfs_init* ]]
[[ "$NM_OUT" == *initramfs_mount_init* ]]
[[ "$NM_OUT" == *devfs_mount_init* ]]
[[ "$NM_OUT" == *procfs_mount_init* ]]
[[ "$NM_OUT" == *ramfs_mount_register* ]]
[[ "$NM_OUT" == *vfs_pipe* ]]

grep -aq '\[vfs\] mounts' build/kernel.elf
grep -aq 'hello from initramfs' build/kernel.elf
grep -aq '\[m3\] ramfs write/read ok' build/kernel.elf
test -s build/os.img

echo "== M3 build/static checks OK =="
ls -lh build/BOOTX64.EFI build/kernel.elf build/os.img
