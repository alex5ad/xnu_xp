#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

./scripts/check_ai_certificate.sh
./scripts/ci-m0.sh
make image

echo "== M1 static checks =="
NM=${NM:-nm}
NM_OUT="$($NM -n build/kernel.elf)"
[[ "$NM_OUT" == *__ap_trampoline_start* ]]
[[ "$NM_OUT" == *__ap_gdtp_slot* ]]
[[ "$NM_OUT" == *ap_entry_c* ]]

python3 - <<'PY'
import subprocess
out = subprocess.check_output(['nm', '-n', 'build/kernel.elf'], text=True)
syms = {}
for line in out.splitlines():
    parts = line.split()
    if len(parts) >= 3:
        syms[parts[2]] = int(parts[0], 16)
base = syms['__ap_trampoline_start']
expected = {
    '__ap_gdtp_slot': 0x100,
    '__ap_cr3_slot': 0x110,
    '__ap_stack_slot': 0x118,
    '__ap_entry_slot': 0x120,
}
for name, off in expected.items():
    got = syms[name] - base
    if got != off:
        raise SystemExit(f'{name}: offset {got:#x}, expected {off:#x}')
if syms['__ap_trampoline_end'] - base != 0x1000:
    raise SystemExit('trampoline is not one page')
print('trampoline patch offsets OK')
PY

grep -aq 'M1 core kernel alive' build/kernel.elf
grep -aq 'timer calibrated' build/kernel.elf
grep -aq 'AP online' build/kernel.elf
grep -aq 'slab cache ok' build/kernel.elf
test -s build/os.img

echo "== M1 build/static checks OK =="
ls -lh build/BOOTX64.EFI build/kernel.elf build/os.img
echo "NOTE: QEMU/OVMF boot smoke still unavailable in this environment."
