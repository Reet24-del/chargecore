#!/usr/bin/env bash
# Boots the x86_64 image from scripts/qnx-image.sh in QEMU without a network card and captures the
# serial console. ChargeCore runs at the end of QNX startup. Exits 0 only if the guest prints PASS.
# Needs qemu-system-x86_64 (no QNX SDP required). The QEMU arguments match mkqnximage's runimage,
# minus its bridge networking, which needs host setup that is not available on macOS.
set -uo pipefail

project=$(cd -- "$(dirname -- "$0")/.." && pwd)
vm="$project/.qnx-vm-x86_64"
timeout=${1:-240}
raw="$vm/guest-console.log"
log="$vm/guest-console.txt"

[[ -f "$vm/output/ifs.bin" ]] || { echo "No image in $vm/output: run scripts/qnx-image.sh first." >&2; exit 1; }
command -v qemu-system-x86_64 >/dev/null || { echo "qemu-system-x86_64 not found." >&2; exit 1; }

cd "$vm"
rm -f "$raw"
qemu-system-x86_64 -smp 2 -cpu max -m 1G \
    -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
    -nographic -monitor none -serial "file:$raw" -kernel output/ifs.bin \
    -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
    > /dev/null 2>&1 &
qemu=$!

for ((i = 0; i < timeout; i++)); do
    grep -q 'ChargeCore guest run: end' "$raw" 2>/dev/null && break
    kill -0 "$qemu" 2>/dev/null || break
    sleep 1
done
kill "$qemu" 2>/dev/null
wait "$qemu" 2>/dev/null

tr -d '\r' < "$raw" | sed 's/\x1b\[[0-9;?]*[A-Za-z]//g' > "$log"
sed -n '/ChargeCore guest run: begin/,/ChargeCore guest run: end/p' "$log"
grep -q 'PASS: session closed; delivered 64 Wh' "$log"
