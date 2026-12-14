#!/usr/bin/env bash
# Cross-compiles ChargeCore for QNX 8.0 and builds a QEMU system image (mkqnximage) that runs it at boot.
# Run from an environment where the QNX SDP 8.0 has been sourced (qnxsdp-env.sh).
set -euo pipefail

arch=${1:-x86_64}
project=$(cd -- "$(dirname -- "$0")/.." && pwd)
build="$project/build-qnx-$arch"
vm="$project/.qnx-vm-$arch"

command -v qcc >/dev/null && command -v mkqnximage >/dev/null ||
    { echo "qcc/mkqnximage not found: source qnxsdp-env.sh from QNX SDP 8.0 first." >&2; exit 1; }

case "$arch" in
    x86_64) toolchain=qnx-x86_64.cmake ;;
    aarch64le) toolchain=qnx-aarch64.cmake ;;
    *) echo "usage: $0 [x86_64|aarch64le]" >&2; exit 1 ;;
esac

"$project/scripts/fetch-everest.sh"
cmake -S "$project" -B "$build" -DCMAKE_TOOLCHAIN_FILE="$project/cmake/$toolchain" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" --parallel

mkdir -p "$vm/local/snippets"
printf '[uid=0 gid=0 perms=0755] chargecore=%s\n' "$build/chargecore" > "$vm/local/snippets/ifs_files.custom"
cp "$project/qnx/post_start.custom" "$vm/local/snippets/post_start.custom"

# The aarch64le image needs startup-qemu-virt, which is not part of the base SDP 8.0 install.
cd "$vm"
mkqnximage --type=qemu --arch="$arch" --hostname=chargecore --ssh-ident=none --build < /dev/null
echo "Image ready in $vm/output. Boot it with scripts/qnx-boot.sh"
