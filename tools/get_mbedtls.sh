#!/bin/sh
# Downloads the Mbed TLS source the build expects into third_party/, checking its SHA-256.
set -eu
VER=3.6.7
SHA=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6
cd "$(dirname "$0")/.."
mkdir -p third_party
cd third_party
[ -d "mbedtls-$VER" ] && { echo "third_party/mbedtls-$VER is already there"; exit 0; }
curl --retry 3 --retry-delay 2 --connect-timeout 20 --max-time 90 -fsSLO \
    "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$VER/mbedtls-$VER.tar.bz2"
echo "$SHA  mbedtls-$VER.tar.bz2" | sha256sum -c -
tar -xjf "mbedtls-$VER.tar.bz2"
rm "mbedtls-$VER.tar.bz2"
echo "third_party/mbedtls-$VER is ready"

