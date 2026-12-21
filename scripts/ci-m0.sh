#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
./scripts/check_ai_certificate.sh
make clean
make -j4
echo "== M0 build OK =="
echo "Artifacts:"
ls -lh build/BOOTX64.EFI build/kernel.elf
echo "NOTE: QEMU/OVMF not run (qemu-system-x86_64/OVMF not present in this environment)."
