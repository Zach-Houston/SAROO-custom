#!/bin/bash
# Build the sh-elf (SH-2, big-endian) cross toolchain used for Firm_Saturn:
# binutils + GCC (C only) + newlib, installed into ~/x-tools/sh-elf.
# Tested on Ubuntu 24.04 (WSL). Needs: build-essential bison flex texinfo
# libgmp-dev libmpfr-dev libmpc-dev wget xz-utils gpg.
#
# Afterwards:  export PATH=$HOME/x-tools/sh-elf/bin:$PATH ; cd Firm_Saturn ; make
set -euo pipefail

BINUTILS=binutils-2.42
GCC=gcc-13.2.0
NEWLIB=newlib-4.4.0.20231231
GNU_MIRROR=https://mirrors.kernel.org/gnu   # ftp.gnu.org can stall in the TLS handshake
NEWLIB_URL=https://sourceware.org/pub/newlib
PREFIX=${PREFIX:-$HOME/x-tools/sh-elf}
SRC=${SRC:-$HOME/x-tools/src}
JOBS=$(nproc)

mkdir -p "$SRC"
cd "$SRC"

fetch() {
	[ -f "$2" ] || wget -nv "$1/$2"
	[ -f "$2.sig" ] || wget -nv "$1/$2.sig"
}

echo "== download"
[ -f gnu-keyring.gpg ] || wget -nv "$GNU_MIRROR/gnu-keyring.gpg"
fetch "$GNU_MIRROR/binutils" "$BINUTILS.tar.xz"
fetch "$GNU_MIRROR/gcc/$GCC" "$GCC.tar.xz"
[ -f "$NEWLIB.tar.gz" ] || wget -nv "$NEWLIB_URL/$NEWLIB.tar.gz"
wget -nv -O newlib-sha512.sum "$NEWLIB_URL/sha512.sum"

echo "== verify"
gpgv --keyring ./gnu-keyring.gpg "$BINUTILS.tar.xz.sig" "$BINUTILS.tar.xz"
gpgv --keyring ./gnu-keyring.gpg "$GCC.tar.xz.sig" "$GCC.tar.xz"
grep " $NEWLIB.tar.gz\$" newlib-sha512.sum | sha512sum -c -

[ -d "$BINUTILS" ] || tar xf "$BINUTILS.tar.xz"
[ -d "$GCC" ] || tar xf "$GCC.tar.xz"
[ -d "$NEWLIB" ] || tar xf "$NEWLIB.tar.gz"

export PATH=$PREFIX/bin:$PATH

echo "== binutils"
rm -rf build-binutils && mkdir build-binutils && cd build-binutils
"../$BINUTILS/configure" --target=sh-elf --prefix="$PREFIX" --disable-nls --disable-werror > configure.log
make -j"$JOBS" > make.log 2>&1
make install > install.log 2>&1
cd ..

echo "== gcc"
rm -rf build-gcc && mkdir build-gcc && cd build-gcc
"../$GCC/configure" --target=sh-elf --prefix="$PREFIX" --enable-languages=c \
	--without-headers --with-newlib --disable-nls --disable-libssp --disable-shared \
	--disable-threads --with-multilib-list=m2 > configure.log
make -j"$JOBS" all-gcc all-target-libgcc > make.log 2>&1
make install-gcc install-target-libgcc > install.log 2>&1
cd ..

echo "== newlib"
rm -rf build-newlib && mkdir build-newlib && cd build-newlib
"../$NEWLIB/configure" --target=sh-elf --prefix="$PREFIX" --disable-nls \
	--disable-newlib-supplied-syscalls > configure.log
make -j"$JOBS" > make.log 2>&1
make install > install.log 2>&1
cd ..

echo "== done"
sh-elf-gcc --version | head -1
ls "$PREFIX/sh-elf/lib/m2/libc.a" "$(sh-elf-gcc -m2 -print-libgcc-file-name)"
