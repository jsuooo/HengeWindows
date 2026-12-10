#!/usr/bin/env bash
# Build a real TPM 2.0 engine for iOS arm64. No network at runtime.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
dest="$root/ios/deps"
work="$root/build/windows-tpm"
mkdir -p "$work" "$dest/lib" "$dest/include" "$root/ios/Henge/Resources"
jobs="$(sysctl -n hw.logicalcpu)"
fetch() {
    local repo="$1" tag="$2" sha="$3" dir="$4"
    if [[ ! -d "$dir/.git" ]]; then
        git clone --depth 1 --branch "$tag" "$repo" "$dir"
    fi
    test "$(git -C "$dir" rev-parse HEAD)" = "$sha"
}
fetch https://github.com/openssl/openssl.git openssl-3.5.6 286ddeaac037533bbdce65b3c689e3f7ffebf0f6 "$work/openssl"
fetch https://github.com/stefanberger/libtpms.git v0.10.3 e09759c53e2184f5a4865f21aa03ef7036e29bbb "$work/libtpms"
openssl_prefix="$work/crypto-ios"
if [[ ! -s "$openssl_prefix/lib/libcrypto.a" ]]; then
    (
        cd "$work/openssl"
        ./Configure ios64-xcrun no-shared no-tests no-apps no-module no-dso \
            -miphoneos-version-min=17.0 --prefix="$openssl_prefix" --libdir=lib
        make -j"$jobs" build_libs
        make install_dev
    )
fi
sdk="$(xcrun --sdk iphoneos --show-sdk-path)"
(
    cd "$work/libtpms"
    # Autotools are host tools; the compiler/linker explicitly target iPhoneOS.
    autoreconf -fi
    CC="xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=17.0 -isysroot $sdk" \
        CFLAGS="-O2" CPPFLAGS="-I$openssl_prefix/include" LDFLAGS="-L$openssl_prefix/lib" \
        ./configure --host=aarch64-apple-darwin --prefix="$work/tpms-ios" \
            --with-tpm2 --without-tpm1 --with-openssl --enable-static --disable-shared --disable-static-tests
    make -j"$jobs"
    make install
)
cp "$work/tpms-ios/lib/libtpms.a" "$dest/lib/"
cp "$openssl_prefix/lib/libcrypto.a" "$dest/lib/"
cp -R "$work/tpms-ios/include/libtpms" "$dest/include/"
# Preserve third-party notices in the IPA.
cp "$work/openssl/LICENSE.txt" "$root/ios/Henge/Resources/openssl-license.txt"
cp "$work/libtpms/LICENSE" "$root/ios/Henge/Resources/libtpms-license.txt"
