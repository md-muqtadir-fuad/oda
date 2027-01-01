#!/bin/sh
# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
# Builds Open Download Accelerator for Linux: one program file, "oda", that needs nothing
# else on the computer.
#
#   ./build-linux.sh                          for this computer, with its C compiler
#   ZIG=/path/to/zig ./build-linux.sh all     the files of a release: x86_64 and arm64,
#                                             self-contained, under 1 MB each
#
# Needed: a C compiler (or zig, https://ziglang.org), curl or wget, tar, sha256sum.
# Mbed TLS (https) is fetched once into build/linux and checked; MBEDTLS=/folder uses
# one that is already there.
set -eu
cd "$(dirname "$0")"
TLS_VER=3.6.8
TLS_SHA=bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b
WORK=${WORK:-$PWD/build/linux}
OUT=${OUT:-$PWD/build/linux}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 2)}
mkdir -p "$WORK" "$OUT"

if [ -z "${MBEDTLS:-}" ]; then
    MBEDTLS=$WORK/mbedtls-$TLS_VER
    if [ ! -d "$MBEDTLS/library" ]; then
        f=$WORK/mbedtls-$TLS_VER.tar.bz2
        url=https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$TLS_VER/mbedtls-$TLS_VER.tar.bz2
        [ -f "$f" ] || { curl -fL -o "$f.part" "$url" || wget -O "$f.part" "$url"; mv "$f.part" "$f"; }
        echo "$TLS_SHA  $f" | sha256sum -c - || { echo "the Mbed TLS download is damaged: delete $f" >&2; exit 1; }
        tar -xjf "$f" -C "$WORK"
    fi
fi

SRC="src/engine.c src/extract.c src/ftp.c src/hls.c src/host.c src/http.c src/main.c src/task.c src/torrent.c src/util.c
     src/posix/inflate.c src/posix/os.c src/posix/tls.c src/posix/win32.c src/posix/winhttp.c"
# small and hardened (each start at other addresses, tables read-only, stack checks);
# what is not used is dropped when linking
COMMON="-Os -fPIE -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables -fstack-protector-strong
        -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -Isrc/posix -I$MBEDTLS/include -I$MBEDTLS/library
        -DMBEDTLS_CONFIG_FILE=<mbedtls_config.h>"
WARN="-std=gnu11 -Wall -Wextra -Wno-unused-parameter"

# build NAME -pie|-static-pie COMPILER... : compiles everything into $WORK/NAME, links $OUT/NAME/oda
build()
{
    name=$1; pie=$2; shift 2
    obj=$WORK/obj-$name
    mkdir -p "$obj" "$OUT/$name"
    {
        for c in $SRC; do echo "$c $obj/oda-$(basename "$c" .c).o $WARN"; done
        for c in "$MBEDTLS"/library/*.c; do echo "$c $obj/tls-$(basename "$c" .c).o -std=c99"; done
    } | CC_CMD="$*" COMMON="$COMMON ${CFLAGS:-}" xargs -P "$JOBS" -L 1 sh -c '
        src=$0; o=$1; shift
        [ "$o" -nt "$src" ] && [ -z "${REBUILD:-}" ] && case $o in */tls-*) exit 0 ;; esac
        $CC_CMD $COMMON "$@" -c "$src" -o "$o" || { echo "failed: $src" >&2; exit 255; }'
    # shellcheck disable=SC2086
    "$@" ${LDFLAGS:-} -fPIE "$pie" -Wl,--gc-sections,-z,relro,-z,now -s "$obj"/*.o -pthread -o "$OUT/$name/oda"
    echo "$OUT/$name/oda: $(wc -c < "$OUT/$name/oda") bytes"
}

# pack NAME : $OUT/oda-VERSION-linux-NAME.tar.gz with the program, the browser extension and the notes
pack()
{
    ver=$(sed -n 's/^#define UL_VERSION  *"\(.*\)"/\1/p' src/oda.h)
    dir=oda-$ver-linux-$1
    rm -rf "${WORK:?}/pack"
    mkdir -p "$WORK/pack/$dir"
    cp "$OUT/$1/oda" "$WORK/pack/$dir/oda"
    cp installer/linux-readme.txt "$WORK/pack/$dir/README.txt"
    cp installer/linux-third-party.txt "$WORK/pack/$dir/THIRD-PARTY.txt"
    cp LICENSE "$WORK/pack/$dir/LICENSE.txt"
    cp -R extension "$WORK/pack/$dir/extension"
    find "$WORK/pack/$dir" -type d -exec chmod 755 {} + -o -type f -exec chmod 644 {} +
    chmod 755 "$WORK/pack/$dir/oda"
    tar -C "$WORK/pack" --sort=name --owner=0 --group=0 --numeric-owner --mtime=2027-01-01 -cf - "$dir" |
        gzip -9n > "$OUT/$dir.tar.gz"
    size=$(wc -c < "$OUT/$dir.tar.gz")
    unpacked=$(wc -c < "$OUT/$1/oda")
    echo "$OUT/$dir.tar.gz: $size bytes"
    [ "$size" -lt 1000000 ] && [ "$unpacked" -lt 1000000 ] || { echo "too big: both must stay below 1 MB" >&2; exit 1; }
}

release()
{
    case $1 in x86_64) cpu=x86_64 ;; arm64) cpu=aarch64 ;; esac
    build "$1" -static-pie "${ZIG:?set ZIG to the zig program}" cc -target "$cpu-linux-musl"
    pack "$1"
}

case ${1:-here} in
here)         build here -pie ${CC:-cc} ;;
x86_64|arm64) release "$1" ;;
all)          release x86_64; release arm64 ;;
*)            echo "usage: $0 [here | all | x86_64 | arm64]" >&2; exit 2 ;;
esac
