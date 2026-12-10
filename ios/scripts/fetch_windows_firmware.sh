#!/usr/bin/env bash
# Reproducible open-source ArmVirtQemu firmware supplied by QEMU.
set -euo pipefail
root="$(cd "$(dirname "$0")/../Henge/Resources" && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
base=https://raw.githubusercontent.com/qemu/qemu/v10.2.0/pc-bios
fetch() {
    curl -fL --retry 3 --connect-timeout 20 "$base/$1" -o "$tmp/$1"
    test "$(git hash-object "$tmp/$1")" = "$2"
}
fetch edk2-aarch64-code.fd.bz2 2ce728c9ed6117214a1faebb9908fcc463110d4b
fetch edk2-arm-vars.fd.bz2 2a5a9af31a6c8f33f38598aebe014f37253d6fcc
fetch edk2-licenses.txt 0a4136eebc6891fc5870ed6dae0ac25ce0f9bde5
for name in edk2-aarch64-code edk2-arm-vars; do
    bzip2 -dc "$tmp/$name.fd.bz2" > "$tmp/$name.fd"
    # ArmVirtQemu uses two separate 64 MiB flash banks.
    python3 - "$tmp/$name.fd" <<'PY'
import os, sys
p=sys.argv[1]
n=os.path.getsize(p)
assert 0<n<=64*1024*1024, n
with open(p,"ab") as f:
    f.write(b"\xff"*(64*1024*1024-n))
PY
    mv "$tmp/$name.fd" "$root/$name.fd"
done
mv "$tmp/edk2-licenses.txt" "$root/edk2-licenses.txt"
