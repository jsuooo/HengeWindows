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

# Debian ARM64 Secure Boot firmware and Microsoft-enrolled variable template.
# Exact distribution package verified before extracting only the needed files.
deb="qemu-efi-aarch64_2025.02-8+deb13u1_all.deb"
curl -fL --retry 3 --connect-timeout 20 "https://deb.debian.org/debian/pool/main/e/edk2/$deb" -o "$tmp/$deb"
printf '%s  %s\n' a00b2411a79c8aeafd95a7c868ac3cd1aab592f1af9fff965f02d81a625276ed "$tmp/$deb" | shasum -a 256 -c -
(
    cd "$tmp"
    ar -x "$deb"
    mkdir debian
    tar -xf data.tar.* -C debian
)
cp -L "$tmp/debian/usr/share/AAVMF/AAVMF_CODE.secboot.fd" "$root/edk2-secure-code.fd"
cp -L "$tmp/debian/usr/share/AAVMF/AAVMF_VARS.ms.fd" "$root/edk2-secure-vars.fd"
cp "$tmp/debian/usr/share/doc/qemu-efi-aarch64/copyright" "$root/edk2-secure-license.txt"
python3 - "$root" <<'PY'
from pathlib import Path
import sys
r=Path(sys.argv[1])
for p in ("edk2-secure-code.fd","edk2-secure-vars.fd"):
    f=r/p
    assert f.stat().st_size==64*1024*1024,(p,f.stat().st_size)
v=(r/"edk2-secure-vars.fd").read_bytes()
for name in ("PK","KEK","db"):
    assert name.encode("utf-16-le")+b"\x00\x00" in v, "Missing Secure Boot variable: "+name
PY
