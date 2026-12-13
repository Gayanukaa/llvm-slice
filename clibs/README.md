# The clibs slice

The C libraries neojac carries, for every platform, one copy of each. Those
the runtimes it compiles from their C are built on: CPython's standard
library's (zlib, bzip2, xz's liblzma, Zstandard, SQLite, libffi, OpenSSL) and
Node's (zlib, Zstandard, SQLite, libffi, OpenSSL). And raylib, the library a
program's window is, for a desktop and for a page. It is published as release
`clibs-v<set>-<revision>`, `<set>` naming the set of library releases by when
it was chosen (`2026.11`): `clibs-<set>-dev.zip`, a zip in the dev slices'
format (one DEFLATE member per file and a central directory, so a client
range-fetches what it needs), and `clibs-<set>-manifest.json`, which names
every member's size and sha256 (`docs/manifest-schema.md`). A consumer pins the
manifest by its sha256; neojac ships the tree in its `lib/`, beside the
runtimes slice's, and its CPython and Node link from it
(`{lib}/clibs/{platform}/`), as a program that opens a window links raylib.
The Node slice (`node/`) is built against it.

| Path | What |
|---|---|
| `clibs/<platform>/lib/` | `libz.a`, `libbz2.a`, `liblzma.a`, `libzstd.a`, `libsqlite3.a`, `libffi.a`, `libcrypto.a`, `libssl.a`, `libraylib.a`, for `linux-x86_64`, `linux-aarch64`, `macos-aarch64` and `windows-x86_64`; `macos-x86_64` (Intel Macs, not an officially supported host) only when a dispatch of `build-clibs.yml` asks for it |
| `clibs/wasm32-wasi/lib/` | `libraylib.a` alone: raylib for a page |
| `clibs/<platform>/include/` | their public headers, as each installs them; raylib's are `raylib.h`, `raymath.h` and `rlgl.h` |
| `clibs/<platform>/licenses/<library>/` | their licenses |
| `clibs/SOURCES.txt` | every pinned input |

Every library is static, and every symbol it defines is hidden: it is
compiled `-fvisibility=hidden`, and the APIs that would ask for default
visibility (Zstandard's, liblzma's) are built without it. A program that
exports its own C API, as an interpreter linked with `--export-dynamic` does
for its extension modules and addons, then exports none of theirs, and an
extension module bundling its own copy of a library binds to its own.
`check_hidden.py` proves it for the ELF and Mach-O platforms (PE exports only
what a DLL names).

Each library is at the release the newest of its consumers needs: SQLite
3.54.0 with every feature either enables (python.org's interpreters' and
Node's `deps/sqlite/sqlite.gyp`'s: sessions and their pre-update hook, RBU,
percentile functions), libffi 3.8.0 (Node calls `FFI_VERSION_STRING`, which
3.5 added) and OpenSSL 3.5.9, the releases Node 26.13.0 bundles.

## How each is made

Every input is pinned by sha256 in `sources.txt` (the LLVM release and
mingw-w64 in `runtimes/sources.txt`); `clibs.sh` builds each library by its
own build system.

| Platform | How |
|---|---|
| Linux | natively on each architecture, in a manylinux_2_28 container: its GCC, against glibc 2.28 |
| macOS | the LLVM release's Clang with the runner's SDK, for macOS 14.0, both architectures |
| Windows | on Linux, the LLVM release's Clang against mingw-w64 as `runtimes/mingw.sh` builds it (the Universal CRT) |
| WebAssembly | anywhere, the LLVM release's Clang against wasi-sdk's sysroot (wasi-libc), as the runtimes slice ships it |

| Library | How |
|---|---|
| zlib | its configure, static (its MinGW makefile on Windows) |
| bzip2 | its Makefile's `libbz2.a` |
| liblzma | xz's configure, without its programs |
| Zstandard | its library's Makefile, multithreaded, without the legacy formats or the deprecated API |
| SQLite | its amalgamation, compiled with the features above |
| libffi | its configure |
| OpenSSL | its Configure: libcrypto and libssl, without assembly, loadable modules, engines or the legacy provider |
| raylib | its sources as its Makefile compiles them, with the JPEG and TGA decoders its release leaves out |

## raylib

raylib 6.0 is one library with a platform under it, and the slice builds it
with two.

- **On a desktop its window is GLFW's**, which raylib carries, drawing with
  OpenGL 3.3. GLFW loads a display's libraries as the program runs (X11's and
  OpenGL's on Linux), and miniaudio the system's audio the same way, so the
  archive asks a link for the platform's own libraries alone: AppKit,
  CoreGraphics and IOKit on macOS (whose stubs the runtimes slice ships),
  `opengl32`, `gdi32`, `winmm` and `shell32` on Windows, and nothing of X11 or
  OpenGL on Linux, which `clibs.sh` checks. The X11 headers GLFW is compiled
  against are the build container's (`libX11-devel` and the extensions'). One
  function of raylib's own calls Xlib directly, `GetClipboardImage`, and is
  built out on Linux (`SUPPORT_CLIPBOARD_IMAGE=0`): it answers no image there,
  as it does on macOS.
- **On a page its window is a canvas** (`wasm32-wasi`), and its platform is
  this directory's: `raylib/rcore_web_host.c` and `raylib/raudio_web_host.c`,
  which `raylib/web-host.patch` includes from raylib's `rcore.c` and
  `raudio.c` under `PLATFORM_WEB_HOST`. The graphics API is OpenGL ES 3.0,
  compiled against Khronos's headers at a pinned commit of its registries.

The module a page's program is linked into leaves five kinds of function to
the page that hosts it, each by its name:

| The module imports | The page |
|---|---|
| `web_host_open`, `web_host_width`, `web_host_height`, `web_host_render_width`, `web_host_render_height`, `web_host_scale`, `web_host_size`, `web_host_title`, `web_host_cursor`, `web_host_cursor_look`, `web_host_fullscreen`, `web_host_open_url` | Makes the canvas's WebGL 2 context, sizes it (for a window of high DPI at the display's own pixels, as many to each of the page's as its device pixel ratio) and names the page; captures, hides and shapes the pointer; opens a URL in a tab of its own |
| `web_host_frame`, `web_host_wait` | Suspends the module: until it has shown the frame and is ready for the next, or until a time has passed. A program's loop is the one it writes for a desktop |
| `web_host_clipboard_text`, `web_host_clipboard_set` | Suspends the module until the browser has read or written the clipboard, or refused to, and says why where it refused |
| `web_host_audio_open`, `web_host_audio_close` | Starts and stops its audio output |
| `web_host_gamepad_vibration` | Shakes a gamepad, where the browser and the gamepad can |
| `gl*` | OpenGL ES 3.0, which WebGL 2 is |

And the page tells the module what its user does by calling what it exports,
while the module is suspended: `web_key`, `web_char`, `web_mouse_move`,
`web_mouse_button`, `web_mouse_wheel`, `web_cursor_captured`,
`web_fullscreen`, `web_focused`, `web_close`; for the gamepads the browser
shows it `web_gamepad` (one is there, with its name and how many axes it has,
or is gone), `web_gamepad_button` and `web_gamepad_axis`, by raylib's own
numbers for a button and an axis; for a touch of the canvas `web_touch`, its
action (`TOUCH_ACTION_*`) and how many points follow, then `web_touch_point`
for each, the lifted among them; for files dropped on the canvas `web_drop`,
how many, then `web_dropped` with the path of each, once the page has put it
where the module opens it. Each is taken in when the program next polls its
input, as a desktop's events are: a touch drives the gestures and, by its
first point, the mouse, as on raylib's own touch screens. And
`web_key_name`, the name of a key under the keyboard's layout, which the page
reads where the browser has a map of it; `web_audio_pull` for the next frames
of the mix; `web_alloc` for room in the module's memory. neojac's runtime is
that page (`rt/hosts/js/` there).

`.github/workflows/build-clibs.yml` runs it all, and `scripts/pack_slice.jac`
packs the tree.
