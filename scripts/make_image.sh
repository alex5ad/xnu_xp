#!/usr/bin/env bash
set -euo pipefail
LOADER="$1"
KERNEL="$2"
IMG="$3"

mkdir -p "$(dirname "$IMG")"

if command -v mkfs.fat >/dev/null 2>&1 && command -v mmd >/dev/null 2>&1 && command -v mcopy >/dev/null 2>&1; then
  rm -f "$IMG"
  dd if=/dev/zero of="$IMG" bs=1M count=64 status=none
  mkfs.fat -F 32 -n EFI "$IMG" >/dev/null
  mmd -i "$IMG" ::/EFI
  mmd -i "$IMG" ::/EFI/BOOT
  mcopy -i "$IMG" "$LOADER" ::/EFI/BOOT/BOOTX64.EFI
  mcopy -i "$IMG" "$KERNEL" ::/kernel.elf
else
  echo "[image] mkfs.fat/mtools not found; using pure-python FAT32 builder"
  python3 "$(dirname "$0")/make_image.py" "$LOADER" "$KERNEL" "$IMG"
fi
