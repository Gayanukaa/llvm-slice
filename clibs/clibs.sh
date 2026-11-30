#!/bin/sh
# The C libraries neojac carries, for one platform. Those the runtimes it
# compiles from their C are built on (CPython's standard library, Node): zlib,
# bzip2, xz's liblzma, Zstandard, SQLite, libffi and OpenSSL, each a static
# library built by its own build system (SQLite's amalgamation is one file,
# compiled as SQLite's documentation says). And the one a program's window is:
# raylib, compiled as its Makefile compiles it, for a desktop and for a page.
# Every object is compiled -fvisibility=hidden and no library's API asks for
# default visibility, so a program that exports its own C API (an interpreter
# linked with --export-dynamic) exports none of theirs, and a wheel bundling
# its own copy of one never binds to these. check_hidden.py proves it.
#
#   clibs/clibs.sh <platform> <out>
#
#   linux-x86_64, linux-aarch64   natively, in a manylinux_2_28 container: its
#                                 GCC, against glibc 2.28 (neojac's programs
#                                 link against 2.29); PYTHON names a Python 3
#   macos-aarch64, macos-x86_64   on macOS, the LLVM release's Clang and the
#                                 runner's SDK, for macOS 14.0 (neojac's floor)
#   windows-x86_64                on Linux, the LLVM release's Clang and the
#                                 mingw-w64 runtimes/mingw.sh builds (its <out>
#                                 is MINGW_SYSROOT), against the Universal CRT
#   wasm32-wasi                   anywhere, the LLVM release's Clang against
#                                 wasi-sdk's sysroot (wasi-libc): raylib alone,
#                                 with its platform for a page (clibs/raylib/)
#
# Writes <out>/include/ (every library's public headers), <out>/lib/lib*.a and
# <out>/licenses/<library>/.
CLIBS_DIR="$(cd "$(dirname "$0")" && pwd)"
RUNTIMES_DIR="$CLIBS_DIR/../runtimes"
SOURCES="$CLIBS_DIR/sources.txt $RUNTIMES_DIR/sources.txt"
. "$RUNTIMES_DIR/lib.sh"
platform="$1"
out="$(mkdir -p "$2" && cd "$2" && pwd)"
rm -rf "${out:?}"/*
mkdir -p "$out/include" "$out/lib" "$out/licenses"

# host: configure's --host ("" for a native build); CC, AR, RANLIB, CFLAGS:
# what every build compiles with, and LDFLAGS what a configure check links
# with besides; ossl: OpenSSL's Configure target.
host=""
RC=""
LDFLAGS=""
# libraries: what the platform has, in the order built.
runtimes="zlib bzip2 xz zstd sqlite libffi openssl"
libraries="$runtimes raylib"
PYTHON="${PYTHON:-python3}"
# Hidden, and a section per function and datum, as neojac compiles a C
# module's own C, so that a program's link keeps only what it reaches.
hidden="-fvisibility=hidden -ffunction-sections -fdata-sections"
case "$platform" in
    linux-x86_64 | linux-aarch64)
        arch="${platform#linux-}"
        [ "$(uname -m)" = "$arch" ] || die "$platform builds natively; this is $(uname -m)"
        CC=gcc AR=ar RANLIB=ranlib
        CFLAGS="-O2 -fPIC $hidden"
        ossl="linux-$arch"
        check="readelf"
        ;;
    macos-aarch64 | macos-x86_64)
        arch="${platform#macos-}"
        march="$arch"
        [ "$arch" = aarch64 ] && march=arm64
        llvm_toolchain
        sdk="$(xcrun --sdk macosx --show-sdk-path)"
        CC="$LLVM/bin/clang -target $march-apple-macos14.0 -isysroot $sdk"
        AR="$LLVM/bin/llvm-ar" RANLIB="$LLVM/bin/llvm-ranlib"
        CFLAGS="-O2 $hidden"
        host="$arch-apple-darwin"
        ossl="darwin64-$march-cc"
        check="$LLVM/bin/llvm-nm"
        ;;
    windows-x86_64)
        llvm_toolchain
        [ -d "${MINGW_SYSROOT:-}/x86_64-w64-mingw32" ] || die "MINGW_SYSROOT is not runtimes/mingw.sh's output"
        # As runtimes/mingw.sh builds zlib for Windows (compiler-rt's builtins
        # are where it put them, in the Clang's resource directory); the link's
        # own flags apart, which a compile would warn are unused (and xz's
        # configure refuses flags that warn).
        CC="$LLVM/bin/clang --target=x86_64-w64-mingw32 --sysroot=$MINGW_SYSROOT"
        LDFLAGS="-fuse-ld=lld -rtlib=compiler-rt -unwindlib=none"
        AR="$LLVM/bin/llvm-ar" RANLIB="$LLVM/bin/llvm-ranlib"
        RC="$LLVM/bin/llvm-windres --target=pe-x86-64 -I$MINGW_SYSROOT/x86_64-w64-mingw32/include"
        # PE has no symbol visibility: what a DLL exports is what it says.
        CFLAGS="-O2 -ffunction-sections -fdata-sections"
        host=x86_64-w64-mingw32
        ossl=mingw64
        check=""
        ;;
    wasm32-wasi)
        llvm_toolchain
        # wasi-sdk's sysroot, as the runtimes slice ships it: a page is the
        # module's system, and no runtime neojac compiles from C runs in one.
        sysroot="$WORK/wasi-sysroot"
        unpack wasi-sysroot-34.0.tar.gz "$sysroot" "*/include/wasm32-wasip1/*" "*/lib/wasm32-wasip1/*"
        CC="$LLVM/bin/clang --target=wasm32-wasip1 --sysroot=$sysroot"
        AR="$LLVM/bin/llvm-ar" RANLIB="$LLVM/bin/llvm-ranlib"
        # A module exports what its source names (export_name), and nothing by
        # visibility.
        CFLAGS="-O2 -ffunction-sections -fdata-sections"
        libraries="raylib"
        check=""
        ;;
    *) die "unknown platform '$platform'" ;;
esac
export CC AR RANLIB CFLAGS LDFLAGS
# Windows' resource compiler, for the version resources xz's and OpenSSL's
# builds compile.
[ -z "$RC" ] || export RC
log "$platform: $CC $CFLAGS${LDFLAGS:+ (linking $LDFLAGS)}"

licenses() { # licenses <library> <file>...
    name="$1"
    shift
    mkdir -p "$out/licenses/$name"
    cp "$@" "$out/licenses/$name/"
}

# zlib: its configure (static only), or on Windows its MinGW makefile.
build_zlib() {
    src="$WORK/zlib"
    unpack zlib-1.4.tar.gz "$src"
    if [ "$platform" = windows-x86_64 ]; then
        make -s -C "$src" -f win32/Makefile.gcc libz.a CC="$CC" CFLAGS="$CFLAGS" AR="$AR" ARFLAGS=rcs
        cp "$src/libz.a" "$out/lib/"
        cp "$src/zlib.h" "$src/zconf.h" "$out/include/"
    else
        (cd "$src" && CHOST="$host" ./configure --static --prefix="$out")
        make -s -C "$src" -j"$JOBS" libz.a
        make -s -C "$src" install
    fi
    licenses zlib "$src/LICENSE"
}

# bzip2: its Makefile's library.
build_bzip2() {
    src="$WORK/bzip2"
    unpack bzip2-1.0.8.tar.gz "$src"
    make -s -C "$src" -j"$JOBS" libbz2.a CC="$CC" AR="$AR" RANLIB="$RANLIB" CFLAGS="$CFLAGS -D_FILE_OFFSET_BITS=64"
    cp "$src/libbz2.a" "$out/lib/"
    cp "$src/bzlib.h" "$out/include/"
    licenses bzip2 "$src/LICENSE"
}

# xz's liblzma: its configure, without its programs. gl_cv_cc_visibility=no:
# liblzma's API takes no default visibility of its own (HAVE_VISIBILITY 0).
build_xz() {
    src="$WORK/xz"
    unpack xz-5.8.1.tar.gz "$src"
    b="$WORK/xz-build"
    rm -rf "$b" && mkdir -p "$b"
    (cd "$b" && "$src/configure" -q ${host:+--host="$host"} --prefix="$out" \
        --disable-shared --enable-static --with-pic \
        --disable-xz --disable-xzdec --disable-lzmadec --disable-lzmainfo \
        --disable-lzma-links --disable-scripts --disable-doc --disable-nls \
        gl_cv_cc_visibility=no)
    make -s -C "$b" -j"$JOBS"
    make -s -C "$b/src/liblzma" install
    licenses xz "$src/COPYING" "$src/COPYING.0BSD"
}

# Zstandard: its library's Makefile, multithreaded, without the legacy formats
# or the deprecated API; its API without the default visibility its headers
# give it (CPPFLAGS from the environment, which its Makefile adds to).
build_zstd() {
    src="$WORK/zstd"
    unpack zstd-1.5.7.tar.gz "$src"
    CPPFLAGS="-DZSTDLIB_VISIBLE= -DZSTDERRORLIB_VISIBLE= -DZDICTLIB_VISIBLE=" \
        make -s -C "$src/lib" -j"$JOBS" libzstd.a-mt ZSTD_LEGACY_SUPPORT=0 ZSTD_LIB_DEPRECATED=0
    make -s -C "$src/lib" install-static install-includes PREFIX="$out" LIBDIR="$out/lib" INCLUDEDIR="$out/include"
    licenses zstd "$src/LICENSE"
}

# SQLite: its amalgamation, with what python.org's interpreters enable and
# what Node's node:sqlite does (deps/sqlite/sqlite.gyp: sessions and their
# pre-update hook, RBU, percentile functions, no memory statistics).
build_sqlite() {
    src="$WORK/sqlite"
    unpack sqlite-autoconf-3540000.tar.gz "$src"
    # shellcheck disable=SC2086
    $CC $CFLAGS -c "$src/sqlite3.c" -o "$WORK/sqlite3.o" \
        -DSQLITE_THREADSAFE=1 -DSQLITE_ENABLE_FTS3 -DSQLITE_ENABLE_FTS3_PARENTHESIS \
        -DSQLITE_ENABLE_FTS4 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_RTREE \
        -DSQLITE_ENABLE_GEOPOLY -DSQLITE_ENABLE_MATH_FUNCTIONS -DSQLITE_ENABLE_DBSTAT_VTAB \
        -DSQLITE_ENABLE_COLUMN_METADATA -DSQLITE_OMIT_DEPRECATED \
        -DSQLITE_ENABLE_SESSION -DSQLITE_ENABLE_PREUPDATE_HOOK -DSQLITE_ENABLE_RBU \
        -DSQLITE_ENABLE_PERCENTILE -DSQLITE_DEFAULT_MEMSTATUS=0
    rm -f "$out/lib/libsqlite3.a"
    $AR rcs "$out/lib/libsqlite3.a" "$WORK/sqlite3.o"
    cp "$src/sqlite3.h" "$src/sqlite3ext.h" "$out/include/"
    # SQLite is in the public domain, as sqlite3.h's own header says.
    licenses sqlite "$src/sqlite3.h"
}

# libffi: its configure.
build_libffi() {
    src="$WORK/libffi"
    unpack libffi-3.8.0.tar.gz "$src"
    b="$WORK/libffi-build"
    rm -rf "$b" && mkdir -p "$b"
    (cd "$b" && "$src/configure" -q ${host:+--host="$host"} --prefix="$out" \
        --disable-shared --enable-static --with-pic --disable-docs --disable-multi-os-directory)
    make -s -C "$b" -j"$JOBS"
    make -s -C "$b" install
    licenses libffi "$src/LICENSE"
}

# OpenSSL: its Configure, libcrypto and libssl alone, without assembly (its
# ciphers and digests in portable C) and without loadable modules, engines or
# the legacy provider. Linux and macOS read certificates from /etc/ssl.
build_openssl() {
    src="$WORK/openssl"
    unpack openssl-3.5.9.tar.gz "$src"
    dir="--openssldir=/etc/ssl"
    [ "$platform" = windows-x86_64 ] && dir=""
    # The flags go on Configure's command line, which adds them to the target's
    # own; CFLAGS in the environment would replace those.
    # shellcheck disable=SC2086
    (cd "$src" && env -u CFLAGS perl ./Configure "$ossl" no-shared no-tests no-docs no-apps \
        no-module no-engine no-dso no-legacy no-asm $dir --prefix="$out" --libdir=lib $CFLAGS)
    make -s -C "$src" -j"$JOBS" build_libs
    make -s -C "$src" install_dev
    licenses openssl "$src/LICENSE.txt"
}

# raylib: its sources, compiled as its own Makefile compiles them, with the
# decoders of the two image formats its release leaves out (JPEG and TGA). On a
# desktop its window is GLFW's, which raylib carries and which loads the
# system's libraries for a display as it runs (X11's and OpenGL's on Linux), so
# the library asks a link for nothing but the platform's own: AppKit,
# CoreGraphics and IOKit on macOS, the C library on Linux, opengl32, gdi32,
# winmm and shell32 on Windows. On a page (wasm32-wasi) its window is a canvas:
# the platform is clibs/raylib/'s, OpenGL ES 3.0 is what the module imports, and
# its headers are Khronos's.
build_raylib() {
    src="$WORK/raylib"
    unpack raylib-6.0.tar.gz "$src" "*/src/*" "*/LICENSE"
    flags="-std=c99 -fno-strict-aliasing -Wno-missing-braces -Werror=pointer-arith"
    flags="$flags -Werror=implicit-function-declaration -D_GNU_SOURCE"
    flags="$flags -DSUPPORT_FILEFORMAT_JPG=1 -DSUPPORT_FILEFORMAT_TGA=1 -I$src/src"
    units="rcore rshapes rtextures rtext rmodels raudio"
    glfw=""
    case "$platform" in
        wasm32-wasi)
            cp "$CLIBS_DIR/raylib/rcore_web_host.c" "$CLIBS_DIR/raylib/raudio_web_host.c" "$src/src/platforms/"
            (cd "$src" && patch -p1 < "$CLIBS_DIR/raylib/web-host.patch")
            gles="$WORK/gles"
            rm -rf "$gles"
            mkdir -p "$gles/GLES3" "$gles/GLES2" "$gles/KHR"
            cp "$(fetch khronos-gl3.h)" "$gles/GLES3/gl3.h"
            cp "$(fetch khronos-gl3platform.h)" "$gles/GLES3/gl3platform.h"
            cp "$(fetch khronos-gl2.h)" "$gles/GLES2/gl2.h"
            cp "$(fetch khronos-gl2ext.h)" "$gles/GLES2/gl2ext.h"
            cp "$(fetch khronos-gl2platform.h)" "$gles/GLES2/gl2platform.h"
            cp "$(fetch khronos-khrplatform.h)" "$gles/KHR/khrplatform.h"
            # What wasi-libc has of a process only as emulation, which raylib
            # and the decoders it carries include the headers of.
            flags="$flags -DPLATFORM_WEB_HOST -DGRAPHICS_API_OPENGL_ES3 -I$gles"
            flags="$flags -D_WASI_EMULATED_SIGNAL -D_WASI_EMULATED_PROCESS_CLOCKS"
            flags="$flags -D_WASI_EMULATED_MMAN -D_WASI_EMULATED_GETPID"
            ;;
        *)
            flags="$flags -DPLATFORM_DESKTOP_GLFW -DGRAPHICS_API_OPENGL_33 -I$src/src/external/glfw/include"
            units="$units rglfw"
            case "$platform" in
                # GLFW loads X11's libraries as the program runs, and one function
                # of raylib's own calls Xlib where a link would have to find it: the
                # image on the clipboard, which is then Windows' alone, as it is on
                # macOS.
                linux-*) flags="$flags -D_GLFW_X11 -DSUPPORT_CLIPBOARD_IMAGE=0" ;;
                # GLFW's Cocoa window is Objective-C in files named .c.
                macos-*) glfw="-x objective-c" ;;
            esac
            ;;
    esac
    b="$WORK/raylib-build"
    rm -rf "$b" && mkdir -p "$b"
    objects=""
    for unit in $units; do
        lang=""
        # GLFW is not raylib's to hold to _GNU_SOURCE, as raylib's Makefile says.
        [ "$unit" = rglfw ] && lang="$glfw -U_GNU_SOURCE"
        # shellcheck disable=SC2086
        $CC $CFLAGS $flags $lang -c "$src/src/$unit.c" -o "$b/$unit.o"
        objects="$objects $b/$unit.o"
    done
    rm -f "$out/lib/libraylib.a"
    # shellcheck disable=SC2086
    $AR rcs "$out/lib/libraylib.a" $objects
    cp "$src/src/raylib.h" "$src/src/raymath.h" "$src/src/rlgl.h" "$out/include/"
    licenses raylib "$src/LICENSE"
}

for library in $libraries; do
    "build_$library"
done

# The static libraries and their headers alone: no shared libraries,
# pkg-config or CMake files, programs or manuals.
rm -rf "$out/bin" "$out/share" "$out/lib/pkgconfig" "$out/lib/cmake" "$out/lib"/*.la
archives=""
for library in $libraries; do
    case "$library" in
        zlib) made="libz.a" ;;
        bzip2) made="libbz2.a" ;;
        xz) made="liblzma.a" ;;
        zstd) made="libzstd.a" ;;
        sqlite) made="libsqlite3.a" ;;
        libffi) made="libffi.a" ;;
        openssl) made="libcrypto.a libssl.a" ;;
        raylib) made="libraylib.a" ;;
    esac
    archives="$archives $made"
done
for f in $archives; do
    test -f "$out/lib/$f" || die "no $f"
done
for f in "$out/lib"/*; do
    case " $archives " in *" $(basename "$f") "*) ;; *) die "unexpected in lib/: $(basename "$f")" ;; esac
done
# raylib's window loads a Linux display's libraries as it runs: none of X11's
# or OpenGL's functions is the link's to find.
case "$platform" in
    linux-*)
        asked="$(nm -u "$out/lib/libraylib.a" | awk 'NF == 2 { print $2 }' | sort -u | grep -E '^(X[A-Z]|glX|gl[A-Z])' || true)"
        made="$(nm --defined-only "$out/lib/libraylib.a" | awk 'NF == 3 { print $3 }' | sort -u)"
        for s in $asked; do
            echo "$made" | grep -q -x "$s" || die "libraylib.a asks a link for $s"
        done
        ;;
esac
if [ -n "$check" ]; then
    "$PYTHON" -I "$CLIBS_DIR/check_hidden.py" "$check" "$out"/lib/*.a
fi
log "$platform: $(du -sh "$out" | cut -f1)"
