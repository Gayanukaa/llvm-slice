#!/bin/sh
# What a compiler needs to build and link macOS programs without Xcode, from the
# macOS SDK of the machine this runs on (the workflow's runner):
#
#   <out>/include          the SDK's usr/include, but for its libstdc++/libc++
#                          headers (c++/), which LLVM's own libc++ replaces
#   <out>/libSystem.tbd    the SDK's stub of libSystem, restricted to the
#                          architectures the pinned LLVM's TextAPI reads
#   <out>/frameworks/<name>.framework/{Headers/,<name>.tbd}
#                          the frameworks below: each one's headers, and its
#                          stub restricted as libSystem's is; a framework a
#                          program only links (a window's) is its stub alone
#   <out>/root/usr/lib/<name>.tbd
#                          the stubs of the SDK's system libraries (libz, libcurl,
#                          libiconv, libobjc and the rest), restricted as
#                          libSystem's is, where a link's system root finds -l<name>
#                          and resolves a re-export: but for libSystem's own (-lc,
#                          -lm, which name it) and the C++ runtime's, which neojac
#                          links its own of
#   <out>/root/System/Library/Frameworks/...
#                          the stub of every framework one above re-exports,
#                          and of what that re-exports in turn, at its install
#                          name
#   <out>/SDK_VERSION
#   <out>/<arch>/lib       compiler-rt's builtins and LLVM's C++ runtime for
#                          macOS 14.0 and later, arm64 and x86_64
#
#   runtimes/darwin.sh <out>
. "$(dirname "$0")/lib.sh"
out="$(mkdir -p "$1" && cd "$1" && pwd)"
llvm_toolchain
llvm_sources

sdk="$(xcrun --sdk macosx --show-sdk-path)"
xcrun --sdk macosx --show-sdk-version > "$out/SDK_VERSION"
rm -rf "$out/include"
mkdir -p "$out/include"
(cd "$sdk/usr/include" && COPYFILE_DISABLE=1 tar -cf - --exclude ./c++ .) | (cd "$out/include" && tar -xf -)

# A recent SDK's stubs also list architectures (arm64e.x1) that the pinned
# LLVM's TextAPI does not know, and it then rejects the whole stub. Keep, in
# every target list, the targets whose architecture TextAPI knows
# (llvm/TextAPI/Architecture.def at the pinned LLVM). arm64 programs link
# against the arm64e entries, which TextAPI treats as compatible.
python3 "$RUNTIMES_DIR/tbd_targets.py" "$LLVM_SRC/llvm/include/llvm/TextAPI/Architecture.def" \
    "$sdk/usr/lib/libSystem.tbd" "$out/libSystem.tbd"

# The frameworks besides libSystem that the programs neojac builds link:
# CPython's _scproxy, which urllib.request imports on macOS, reads the system's
# proxy settings through SystemConfiguration, whose headers include
# CoreFoundation's and Security's; and rustc itself and Rust programs through
# objc2, Foundation. Each is laid out flat (no Versions/ or
# symbolic links), as Clang's -iframework and LLD's -syslibroot find it.
FRAMEWORKS="CoreFoundation Foundation Security SystemConfiguration"
rm -rf "$out/frameworks"
for f in $FRAMEWORKS; do
    src="$sdk/System/Library/Frameworks/$f.framework"
    dst="$out/frameworks/$f.framework"
    mkdir -p "$dst/Headers"
    (cd "$src/Headers/" && COPYFILE_DISABLE=1 tar -cf - .) | (cd "$dst/Headers" && tar -xf -)
    python3 "$RUNTIMES_DIR/tbd_targets.py" "$LLVM_SRC/llvm/include/llvm/TextAPI/Architecture.def" \
        "$src/$f.tbd" "$dst/$f.tbd"
done

# The frameworks a program links without reading a header of theirs: a window's,
# which the clibs slice's raylib leaves to the link. Each is its stub alone.
LINKED="AppKit CoreGraphics IOKit"
for f in $LINKED; do
    dst="$out/frameworks/$f.framework"
    mkdir -p "$dst"
    python3 "$RUNTIMES_DIR/tbd_targets.py" "$LLVM_SRC/llvm/include/llvm/TextAPI/Architecture.def" \
        "$sdk/System/Library/Frameworks/$f.framework/$f.tbd" "$dst/$f.tbd"
done

# The system's libraries, which any program may name. A linker finds what a framework
# re-exports by its install name, and the frameworks are laid out flat: each stub there
# as well, and the stub of what it re-exports in turn (AppKit's ApplicationServices,
# and that one's parts), which is the SDK's, restricted the same way. libSystem's own
# parts are inlined in its stub.
rm -rf "$out/root"
mkdir -p "$out/root/usr/lib"
for src in "$sdk"/usr/lib/*.tbd; do
    name="$(basename "$src")"
    case "$name" in libSystem* | libc.tbd | libm.tbd | libc++* | libstdc++*) continue ;; esac
    python3 "$RUNTIMES_DIR/tbd_targets.py" "$LLVM_SRC/llvm/include/llvm/TextAPI/Architecture.def" \
        "$src" "$out/root/usr/lib/$name"
done
stubs="$out/frameworks/*/*.tbd"
while [ -n "$stubs" ]; do
    found=""
    # shellcheck disable=SC2086
    for n in $(python3 "$RUNTIMES_DIR/tbd_reexports.py" $stubs); do
        case "$n" in
            /System/Library/Frameworks/*.framework/*)
                [ -f "$out/root$n.tbd" ] && continue
                fw="$(basename "$n")"
                mkdir -p "$(dirname "$out/root$n.tbd")"
                case "$n" in
                    "/System/Library/Frameworks/$fw.framework/"*)
                        if [ -f "$out/frameworks/$fw.framework/$fw.tbd" ]; then
                            cp "$out/frameworks/$fw.framework/$fw.tbd" "$out/root$n.tbd"
                            continue
                        fi
                        ;;
                esac
                [ -f "$sdk$n.tbd" ] || die "a framework re-exports $n, which the SDK has no stub of"
                python3 "$RUNTIMES_DIR/tbd_targets.py" "$LLVM_SRC/llvm/include/llvm/TextAPI/Architecture.def" \
                    "$sdk$n.tbd" "$out/root$n.tbd"
                found="$found $out/root$n.tbd"
                ;;
        esac
    done
    stubs="$found"
done

# The stubs must be ones LLD reads, and the frameworks' headers whole: compile a
# program that includes each framework's umbrella header, with only these
# headers and Clang's own, and link it, calling into each framework, for both
# arches, against these stubs alone (a system root holding only the frameworks;
# what libSystem re-exports resolves inside its stub), as a link on a machine
# without the SDK does.
# Laid out as assemble.sh lays out the runtimes' libc/darwin/: the frameworks,
# then the root's stubs merged over them (a re-exported framework's stub at its
# install name, inside its framework's directory).
rm -rf "$WORK/tbd-root"
mkdir -p "$WORK/tbd-root/System/Library"
cp -R "$out/frameworks" "$WORK/tbd-root/System/Library/Frameworks"
if [ -d "$out/root" ]; then
    cp -R "$out/root/." "$WORK/tbd-root/"
fi
cat > "$WORK/tbd-check.c" <<'EOF'
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <SystemConfiguration/SystemConfiguration.h>

extern void NSLog(CFStringRef, ...);
extern void *NSApp;
extern unsigned int CGMainDisplayID(void);
extern CFMutableDictionaryRef IOServiceMatching(const char *);
extern void *curl_version(void);
extern void *iconv_open(const char *, const char *);
extern const char *sel_getName(void *);
extern const char *zlibVersion(void);

int main(void) {
    unsigned char b[8];
    NSLog(CFSTR("Foundation links"));
    if (NSApp != NULL && CGMainDisplayID() == 0 && IOServiceMatching("") == NULL) {
        return 1;
    }
    if (curl_version() == NULL || iconv_open("", "") == NULL || sel_getName(NULL) == NULL || zlibVersion() == NULL) {
        return 1;
    }
    CFDictionaryRef proxies = SCDynamicStoreCopyProxies(NULL);
    if (proxies != NULL) {
        CFRelease(proxies);
    }
    return SecRandomCopyBytes(kSecRandomDefault, sizeof b, b);
}
EOF
resource="$("$LLVM/bin/clang" -print-resource-dir)/include"
framework_args=""
for f in $FRAMEWORKS $LINKED; do framework_args="$framework_args -framework $f"; done
for t in arm64-apple-macosx14.0 x86_64-apple-macosx14.0; do
    "$LLVM/bin/clang" -target "$t" -nostdinc -isystem "$resource" -isystem "$out/include" \
        -iframework "$out/frameworks" -c "$WORK/tbd-check.c" -o "$WORK/tbd-check.o"
    "$LLVM/bin/ld64.lld" -arch "${t%%-*}" -platform_version macos 14.0 14.0 -syslibroot "$WORK/tbd-root" \
        -fatal_warnings -o "$WORK/tbd-check" \
        "$WORK/tbd-check.o" "$out/libSystem.tbd" $framework_args -lcurl -liconv -lobjc -lz
done

for arch in aarch64 x86_64; do
    triple="$(echo "$arch" | sed 's/^aarch64$/arm64/')-apple-macosx"
    SDKROOT="$sdk" sh "$RUNTIMES_DIR/llvm-runtimes.sh" "$triple" "$out/$arch-builtins" builtins
    SDKROOT="$sdk" sh "$RUNTIMES_DIR/llvm-runtimes.sh" "$triple" "$out/$arch" cxx
    cp "$out/$arch-builtins/lib/libclang_rt.builtins.a" "$out/$arch/lib/"
    rm -rf "$out/$arch-builtins"
done

log "SDK $(cat "$out/SDK_VERSION"): $(find "$out/include" "$out/frameworks" -name '*.h' | wc -l) headers"
