#!/bin/sh
# build zlib (zlib licence) for ginnOS: the static library libz.a and its
# headers, for programs that are built against the sysroot (rat reads
# gzip-compressed packages with it). the image gets no files.
#
# zlib's configure script looks at the build host, so this script
# compiles the library sources directly with the cross compiler.
# Z_HAVE_UNISTD_H tells zlib that unistd.h is there (for lseek in gzlib).
#
# the pinned release is fetched once, and its SHA-256 is checked.
#
# usage: ports/zlib/build.sh <cross prefix> <source cache> <work> <root> <sysroot>
#   <cross prefix>  the ginnOS toolchain, as /path/to/x86_64-ginnos-
#   <source cache>  the release archive is kept here between builds
#   <work>          the folder to build in (made empty first)
#   <root>          the files for the image go here (made empty first)
#   <sysroot>       the library and the headers go into its usr/

set -eu

ZLIB_VERSION="1.3.1"
ZLIB_URL="https://github.com/madler/zlib/releases/download/v$ZLIB_VERSION/zlib-$ZLIB_VERSION.tar.gz"
ZLIB_SHA256="9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23"

cross="$1"
cache="$2"
work="$3"
root="$4"
sysroot="$5"
archive="$cache/zlib-$ZLIB_VERSION.tar.gz"

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | cut -d ' ' -f 1
    else
        shasum -a 256 "$1" | cut -d ' ' -f 1
    fi
}

mkdir -p "$cache"
if [ ! -f "$archive" ] || [ "$(sha256_of "$archive")" != "$ZLIB_SHA256" ]; then
    echo "zlib: fetching $ZLIB_URL"
    curl -sfL -o "$archive.tmp" "$ZLIB_URL"
    if [ "$(sha256_of "$archive.tmp")" != "$ZLIB_SHA256" ]; then
        echo "zlib: the download does not have the expected SHA-256" >&2
        rm -f "$archive.tmp"
        exit 1
    fi
    mv "$archive.tmp" "$archive"
fi

rm -rf "$work" "$root"
mkdir -p "$work" "$root"
tar -xzf "$archive" -C "$work" --strip-components 1
cd "$work"

sources="adler32 compress crc32 deflate gzclose gzlib gzread gzwrite infback inffast
         inflate inftrees trees uncompr zutil"
objects=""
for s in $sources; do
    "${cross}gcc" -O2 -DZ_HAVE_UNISTD_H -c "$s.c" -o "$s.o"
    objects="$objects $s.o"
done
"${cross}ar" rcs libz.a $objects

mkdir -p "$sysroot/usr/include" "$sysroot/usr/lib" "$sysroot/usr/share/doc/zlib"
cp zlib.h zconf.h "$sysroot/usr/include/"
cp libz.a "$sysroot/usr/lib/libz.a"
cp LICENSE "$sysroot/usr/share/doc/zlib/LICENSE"
echo "zlib: the library and the headers in the sysroot ($ZLIB_VERSION)"
