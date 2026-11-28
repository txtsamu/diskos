#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
out="$here/out/mipsel"
src="$here/out/http-src"
cross=${CROSS:-mipsel-linux-musl-}
cc="${cross}gcc"
ar="${cross}ar"
ranlib="${cross}ranlib"
strip="${cross}strip"
mb_ver=3.6.2
curl_ver=8.11.1
mb_tar=mbedtls-$mb_ver.tar.bz2
curl_tar=curl-$curl_ver.tar.gz
mb_url="https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$mb_ver/$mb_tar"
curl_url="https://curl.se/download/$curl_tar"
mb_sha=8b54fb9bcf4d5a7078028e0520acddefb7900b3e66fec7f7175bb5b7d85ccdca
curl_sha=a889ac9dbba3644271bd9d1302b5c22a088893719b72be3487bc3d401e5c4e80

mkdir -p "$out" "$src"

sum() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | cut -d' ' -f1
    else
        shasum -a 256 "$1" | cut -d' ' -f1
    fi
}

fetch() {
    url=$1
    file=$2
    want=$3
    if [ ! -f "$src/$file" ] || [ "$(sum "$src/$file")" != "$want" ]; then
        rm -f "$src/$file"
        if command -v curl >/dev/null 2>&1; then
            curl -fL -o "$src/$file" "$url"
        else
            wget -O "$src/$file" "$url"
        fi
    fi
    [ "$(sum "$src/$file")" = "$want" ] || { echo "checksum failed: $file" >&2; exit 1; }
}

fetch "$mb_url" "$mb_tar" "$mb_sha"
fetch "$curl_url" "$curl_tar" "$curl_sha"

if [ ! -d "$src/mbedtls-$mb_ver" ]; then
    tar -xf "$src/$mb_tar" -C "$src"
fi
if [ ! -d "$src/curl-$curl_ver" ]; then
    tar -xf "$src/$curl_tar" -C "$src"
fi

echo "building mbedTLS $mb_ver"
make -C "$src/mbedtls-$mb_ver/library" -j4 CC="$cc" AR="$ar" RANLIB="$ranlib" \
    CFLAGS="-Os -ffunction-sections -fdata-sections"
mkdir -p "$out/include" "$out/lib"
rm -rf "$out/include/mbedtls" "$out/include/psa"
cp -R "$src/mbedtls-$mb_ver/include/mbedtls" "$out/include/"
cp -R "$src/mbedtls-$mb_ver/include/psa" "$out/include/"
cp "$src/mbedtls-$mb_ver/library/"*.a "$out/lib/"

host=${cross##*/}
host=${host%-}
echo "building curl $curl_ver"
if [ ! -f "$src/curl-$curl_ver/Makefile" ]; then
    (cd "$src/curl-$curl_ver" && ./configure \
        --host="$host" --prefix="$out" \
        --disable-shared --enable-static \
        --with-mbedtls="$out" \
        --without-zlib --without-brotli --without-zstd \
        --without-libidn2 --without-libpsl --without-nghttp2 --without-libssh2 --without-librtmp \
        --disable-ftp --disable-file --disable-ldap --disable-ldaps --disable-rtsp \
        --disable-dict --disable-telnet --disable-tftp --disable-pop3 --disable-imap \
        --disable-smtp --disable-gopher --disable-mqtt \
        --disable-manual --disable-libcurl-option --disable-alt-svc --disable-hsts \
        --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt \
        CC="$cc" AR="$ar" RANLIB="$ranlib" STRIP="$strip")
fi
make -C "$src/curl-$curl_ver" -j4
make -C "$src/curl-$curl_ver" install
"$ranlib" "$out/lib/libcurl.a"
echo "built $out/lib/libcurl.a"
