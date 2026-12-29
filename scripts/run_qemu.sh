#!/usr/bin/env bash
set -euo pipefail
IMG="$1"
QEMU=${QEMU:-qemu-system-x86_64}
OVMF_CODE=${OVMF_CODE:-}
OVMF_VARS=${OVMF_VARS:-}

if [ -z "$OVMF_CODE" ]; then
  for p in /usr/share/OVMF/OVMF_CODE.fd /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/edk2/ovmf/OVMF_CODE.fd /usr/share/edk2/x64/OVMF_CODE.4m.fd; do
    if [ -f "$p" ]; then OVMF_CODE="$p"; break; fi
  done
fi

if [ -z "$OVMF_CODE" ]; then
  echo "error: OVMF_CODE.fd not found. Install OVMF/edk2-ovmf." >&2
  exit 2
fi

echo "Using OVMF: $OVMF_CODE"
exec "$QEMU" \
  -machine q35 \
  -m 512M \
  -cpu qemu64 \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" \
  -drive if=none,id=disk,format=raw,file="$IMG" \
  -device virtio-blk-pci,disable-modern=on,drive=disk \
  -netdev user,id=net0 -device virtio-net-pci,netdev=net0,disable-modern=on \
  -serial stdio \
  -display none \
  -no-reboot \
  -no-shutdown
