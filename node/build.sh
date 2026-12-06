#!/bin/sh
# Node, built for one platform by its own build (configure and make), compiled
# as neojac compiles C++ so that what the slice ships links into a neojac
# program: the LLVM release's Clang, with libc++ and libc++abi from the
# runtimes slice (their headers and their static libraries, which neojac's
# C++ links), on Linux the glibc headers neojac compiles against, for glibc
# 2.28, and on Windows its mingw-w64 (the Universal CRT's), against which the
# release's Clang compiles for x86_64-w64-windows-gnu (MSYS2's CLANG64); there
# Node's tree takes the patches in patches/windows/ first (series names each
# and where it is from). Node links the clibs slice's OpenSSL, zlib,
# Zstandard, SQLite and libffi (configure's --shared-* options), as neojac's
# Node does; its Temporal (V8's Temporal API, through the temporal_rs crate)
# is built by the pinned Rust toolchain. Then node/pack.py takes the slice's
# tree from the build.
#
#   node/build.sh <platform> <clibs> <runtimes> <out>
#
#   <platform>  linux-x86_64, linux-aarch64 (natively, on Linux),
#               macos-aarch64 (on an Apple silicon Mac) or windows-x86_64
#               (natively, in MSYS2's CLANG64 shell, for its make, patch and
#               MinGW Python, which Node's MinGW support tests for: Node's gyp
#               builds its host tools for its own platform alone, and its
#               configure leaves the startup snapshot out of a cross build)
#   <clibs>     the clibs slice's tree for <platform> (clibs/<platform>/ of
#               clibs-v<set>-<revision>)
#   <runtimes>  the runtimes slice's tree (runtimes-v<llvm>-<revision>)
#   <out>       where node/pack.py writes node/<platform>/ and node/npm/
#
# On Windows COMPILER_LAUNCHER, when set, names a program each compile is run
# through (a compiler cache: ccache).
#
# The build runs Node's own tests' smoke check (node -e) before packing.
NODE_DIR="$(cd "$(dirname "$0")" && pwd)"
RUNTIMES_DIR="$NODE_DIR/../runtimes"
SOURCES="$NODE_DIR/sources.txt $RUNTIMES_DIR/sources.txt"
. "$RUNTIMES_DIR/lib.sh"
platform="$1"
clibs="$(native_dir "$2")"
rt="$(native_dir "$3")"
out="$(mkdir -p "$4" && native_dir "$4")"
NODE_VERSION=26.13.0

# patch_tree <series> <tree>: the patches <series> lists, each checked
# against its pinned sha256 and applied with patch -p1 in its directory of
# <tree>; one that does not apply stops the build.
patch_tree() {
    grep -v '^#' "$1" | grep -v '^$' | while read -r file sum dir origin; do
        got="$(sha256_of "$(dirname "$1")/$file")"
        [ "$got" = "$sum" ] || die "$file: sha256 $got, pinned $sum"
        log "patching with $file ($origin)"
        patch -p1 --forward --batch --no-backup-if-mismatch -d "$2/$dir" -i "$(dirname "$1")/$file" ||
            die "$file does not apply"
    done
}

llvm_toolchain
# What only some platforms have: configure's options, the patches to Node's
# tree (patches/<series>), and the executables' suffix.
configure_os=""
series=""
exe=""
case "$platform" in
    linux-x86_64 | linux-aarch64)
        arch="${platform#linux-}"
        [ "$(uname -m)" = "$arch" ] || die "$platform builds natively; this is $(uname -m)"
        triple="$arch-linux-gnu"
        tdir="$arch-linux-gnu"
        kernel="x86_64-linux-kernel"
        libc_arch="x86-linux-gnu"
        if [ "$arch" = aarch64 ]; then
            kernel="aarch64-linux-kernel"
            libc_arch="aarch64-linux-gnu"
        fi
        # The C library's headers neojac compiles with (the runtimes slice's,
        # for glibc 2.28), not the runner's newer glibc's, whose headers
        # redirect calls to symbols glibc 2.28 lacks (__isoc23_strtol).
        cflags="-nostdinc -isystem $LLVM/lib/clang/22/include -isystem $rt/libc/include/$libc_arch -isystem $rt/libc/include/generic-glibc -isystem $rt/libc/include/$kernel -D__GLIBC_MINOR__=28"
        cxx_runtime="$rt/targets/$tdir/libc++.a $rt/targets/$tdir/libc++abi.a $rt/targets/$tdir/libunwind.a"
        link_flags="-fuse-ld=lld"
        link_libs="-lpthread"
        dest_cpu="$arch"
        [ "$arch" = aarch64 ] && dest_cpu=arm64
        [ "$arch" = x86_64 ] && dest_cpu=x64
        # The libraries link into a shared object as well as into a program:
        # position-independent code, and V8's thread-local variables in the
        # model a library may use (the local-exec model, V8's default, is
        # valid in an executable alone, and its relocations are refused in a
        # -shared link). These are what Node's own build adds when its V8
        # libraries go into a shared object (common.gypi's -fPIC and v8.gyp's
        # V8_TLS_USED_IN_LIBRARY, under node_shared and
        # node_enable_v8debughelper); neither of those builds can be asked
        # for here, the one making libnode a shared object and the other
        # needing V8's tests, which a release's tarball leaves out.
        cflags="$cflags -fPIC -DV8_TLS_USED_IN_LIBRARY"
        ;;
    macos-aarch64)
        triple="arm64-apple-macos14.0"
        tdir="aarch64-macos"
        # The system root neojac compiles and links macOS programs against,
        # the runtimes slice's (libc/darwin: libSystem's and the frameworks'
        # stubs; libc/include/darwin: the SDK's headers), not the machine's
        # Xcode SDK, whose stubs a newer Xcode writes in a form the LLVM
        # release's linker may not read.
        darwin="$rt/libc/darwin"
        cflags="-isysroot $darwin -nostdinc -isystem $LLVM/lib/clang/22/include -isystem $rt/libc/include/darwin -iframework $darwin/System/Library/Frameworks"
        # libm, libdl, libpthread and libc are libSystem, as the SDK's stubs
        # of them are.
        syslibs="$WORK/darwin-libs"
        mkdir -p "$syslibs"
        for l in System m dl pthread c; do cp "$darwin/libSystem.tbd" "$syslibs/lib$l.tbd"; done
        # compiler-rt's builtins for the target, as neojac links them.
        link_flags="-fuse-ld=lld -nodefaultlibs -L$syslibs"
        link_libs="$rt/targets/$tdir/libclang_rt.builtins.a -lSystem"
        cxx_runtime="$rt/targets/$tdir/libc++.a $rt/targets/$tdir/libc++abi.a"
        dest_cpu=arm64
        ;;
    windows-x86_64)
        case "$(uname -s)" in
            MINGW* | MSYS*) ;;
            *) die "$platform builds natively, in MSYS2's CLANG64 shell; this is $(uname -s)" ;;
        esac
        [ "${MSYSTEM:-}" = CLANG64 ] || die "$platform builds in MSYS2's CLANG64 shell; MSYSTEM is ${MSYSTEM:-unset}"
        triple="x86_64-w64-windows-gnu"
        tdir="x86_64-windows-gnu"
        mingw="$rt/targets/$tdir"
        # mingw-w64's headers, as neojac compiles for Windows (a Windows file
        # system needs no overlay for their names' case).
        cflags="-nostdinc -isystem $LLVM/lib/clang/22/include -isystem $rt/libc/include/mingw-w64"
        cxx_runtime="$mingw/libc++.a $mingw/libc++abi.a $mingw/libunwind.a"
        # The start files (crt2.o, crt2u.o for -municode's wmain, crtbegin.o,
        # crtend.o) from the slice's mingw-w64 (-B), and what neojac links a
        # Windows program with in place of the driver's default libraries:
        # mingw-w64's runtime against the Universal CRT (its libmsvcrt.a),
        # compiler-rt's builtins, winpthreads, and the system's DLLs.
        link_flags="-fuse-ld=lld -nodefaultlibs -B$mingw -L$mingw"
        link_libs="-lmingw32 $mingw/libclang_rt.builtins.a -lmoldname -lmingwex -lmsvcrt -lpthread -ladvapi32 -lshell32 -luser32 -lkernel32"
        dest_cpu=x64
        # --clang-cl: on Windows configure.py asks no compiler its version, so
        # this names the Clang, as an MSVC build's ClangCL would.
        configure_os="--dest-os=win --clang-cl=$LLVM_VERSION"
        series=windows
        exe=.exe
        ;;
    *) die "no Node slice for '$platform'" ;;
esac

# The compilers, as wrappers gyp's make calls with its own flags after these.
bin="$WORK/node-bin"
mkdir -p "$bin"
cat > "$bin/cc" << EOF
#!/bin/sh
# A link (no -c, -E, -S or -M among the arguments) takes the platform's
# link flags and libraries.
link=1
for a in "\$@"; do
    case "\$a" in -c | -E | -S | -M | -MM) link=0 ;; esac
done
if [ "\$link" = 1 ]; then
    exec "$LLVM/bin/clang" --target=$triple $cflags $link_flags "\$@" $link_libs
fi
exec "$LLVM/bin/clang" --target=$triple $cflags "\$@"
EOF
cat > "$bin/c++" << EOF
#!/bin/sh
# libc++'s headers, then its configuration for the target (__config_site), as
# neojac's C++ compiles; a link (no -c, -E, -S or -M among the arguments)
# takes the runtimes' libc++, never the system's, and the platform's link
# flags and libraries.
link=1
for a in "\$@"; do
    case "\$a" in -c | -E | -S | -M | -MM) link=0 ;; esac
done
if [ "\$link" = 1 ]; then
    exec "$LLVM/bin/clang++" --target=$triple -nostdinc++ -isystem "$rt/libcxx/include" -isystem "$rt/targets/$tdir/include" $cflags $link_flags -nostdlib++ "\$@" $cxx_runtime $link_libs
fi
exec "$LLVM/bin/clang++" --target=$triple -nostdinc++ -isystem "$rt/libcxx/include" -isystem "$rt/targets/$tdir/include" $cflags "\$@"
EOF
chmod +x "$bin/cc" "$bin/c++"
if [ "$platform" = windows-x86_64 ]; then
    # gyp's make for mingw-w64 runs the archiver and the resource compiler
    # by name (ar, windres): the release's.
    printf '#!/bin/sh\nexec "%s/bin/llvm-ar" "$@"\n' "$LLVM" > "$bin/ar"
    printf '#!/bin/sh\nexec "%s/bin/llvm-windres" --target=pe-x86-64 -I"%s/libc/include/mingw-w64" "$@"\n' "$LLVM" "$rt" > "$bin/windres"
    chmod +x "$bin/ar" "$bin/windres"
    PATH="$(cygpath -u "$bin"):$PATH"
    export PATH
fi
export CC="$bin/cc" CXX="$bin/c++" CC_host="$bin/cc" CXX_host="$bin/c++" LINK="$bin/c++"
if [ "$platform" = windows-x86_64 ]; then
    # configure.py, a native Python, runs CC itself (OpenSSL's version, from
    # its header), and Windows runs no shell script for it: the compilers
    # as the commands the wrappers run for a compile, which is all gyp's
    # make uses CC and CXX for (it links with LINK).
    # COMPILER_LAUNCHER (ccache, say) runs each compile when it is set.
    launch="${COMPILER_LAUNCHER:+$COMPILER_LAUNCHER }"
    CC="$launch$LLVM/bin/clang.exe --target=$triple $cflags"
    CXX="$launch$LLVM/bin/clang++.exe --target=$triple -nostdinc++ -isystem $rt/libcxx/include -isystem $rt/targets/$tdir/include $cflags"
    # gyp builds every target a second time, for a host toolset, whenever
    # CC_host or CXX_host is set (CrossCompileRequested), V8 among them; a
    # native build has none (configure sets want_separate_host_toolset 0),
    # and gyp's make falls back to CC and CXX for the host's tools.
    unset CC_host CXX_host
fi
export AR="$LLVM/bin/llvm-ar" RANLIB="$LLVM/bin/llvm-ranlib" STRIP="$LLVM/bin/llvm-strip"

src="$WORK/node"
unpack "node-v$NODE_VERSION.tar.xz" "$src"
[ -z "$series" ] || patch_tree "$NODE_DIR/patches/$series/series" "$src"
cargo --version >&2 || die "no Rust toolchain: Node's Temporal needs cargo"
inc="$clibs/include"
lib="$clibs/lib"
# shellcheck disable=SC2086
(cd "$src" && python3 configure.py --use_clang --dest-cpu="$dest_cpu" $configure_os \
    --with-intl=full-icu --without-lief \
    --shared-openssl --shared-openssl-includes="$inc" --shared-openssl-libpath="$lib" \
    --shared-zlib --shared-zlib-includes="$inc" --shared-zlib-libpath="$lib" \
    --shared-zstd --shared-zstd-includes="$inc" --shared-zstd-libpath="$lib" \
    --shared-sqlite --shared-sqlite-includes="$inc" --shared-sqlite-libpath="$lib" \
    --shared-ffi --shared-ffi-includes="$inc" --shared-ffi-libpath="$lib")
grep -q '"v8_enable_temporal_support": 1' "$src/config.gypi" || die "configure left Temporal out"
# gyp's make keeps the link command configure saw. MSVC's link.exe, which
# links the build scripts of Node's Rust crates (the MSVC host's Rust),
# reads LINK as options of its own, so on Windows make runs without it.
[ "$platform" != windows-x86_64 ] || unset LINK
make -s -C "$src" -j"$JOBS"
"$src/out/Release/node$exe" -e 'if (typeof Temporal !== "object" || process.versions.openssl === undefined) process.exit(1); console.log(process.version, process.versions.v8)'
python3 -I "$NODE_DIR/pack.py" "$src" "$platform" "$out"
log "$platform: $(du -sh "$out/node/$platform" | cut -f1)"
