"""Collect the Node slice's tree for one platform from a build of Node.

    python3 node/pack.py <node> <platform> <out>

<node> is an unpacked Node release, configured and built by node/build.sh
(out/Release/ holds the build; out/*.mk, or on Windows the *.mk at the tree's
top, are gyp's make files, which say what each target compiles and links).
Writes, under <out>/node/:

  <platform>/lib/          the static libraries `node` links that the toolchain
                           ships prebuilt: V8 and what V8 is built on, ICU,
                           and Node's other dependencies, but not Node's own
                           C++ (node_base), libuv or the C libraries the
                           clibs slice ships, which neojac compiles or links
                           itself
  <platform>/include/      every header Node's own C++ reads from those
                           libraries, by the path it includes it as (their
                           include directories merged; two different files
                           of one name are an error)
  <platform>/gen/          what Node's build generates that Node's own C++ is
                           compiled with: node_javascript.cc (its JavaScript,
                           js2c), node_snapshot.cc (its startup snapshot,
                           node_mksnapshot), the inspector's protocol code,
                           and the generated headers they and Node's C++ read
  <platform>/build.json    how Node's own C++ and libuv, which neojac
                           compiles (rt/node), are built for <platform>, as
                           this build compiled them: each one's "sources",
                           "defines", "cflags", "cflags_c", "cflags_cc" and
                           "include" directories (relative to Node's tree,
                           or "gen/..." and "include" for the slice's), and
                           "reads", every file of Node's tree its compiles
                           read; and how a program links the slice:
                           "archives", of which "whole_archives" are linked
                           whole (as Node's own link does: every V8 API
                           function, for the addons it loads), the system
                           "libs" and, on macOS, "frameworks"
  npm/                     npm, as Node's install lays it out
                           (lib/node_modules/npm), the same on every platform
  LICENSE                  Node's license, which covers its dependencies'

What "Node's own C++" reads is what the depfiles of node_base's and libnode's
objects list, so the tree holds exactly the headers a compile of it needs.
"""

import json
import os
import re
import shutil
import subprocess
import sys

# Archives `node` links that are not the slice's: Node's own C++ and libuv,
# which neojac compiles (rt/node), and its startup snapshot, whose source
# (gen/node_snapshot.cc) the slice ships instead.
NOT_SLICE = {"libnode.a", "libnode_base.a", "libuv.a"}


def die(msg):
    sys.exit(f"node/pack.py: {msg}")


def posix_rel(path, start):
    """`path` relative to `start`, with forward slashes, as build.json names
    every path whatever platform the slice was built on (Windows' Python
    writes its own separator)."""
    return os.path.relpath(path, start).replace(os.sep, "/")


def make_dir_path(word, mk_dir, node, build):
    """A directory a make file names ($(srcdir)/..., $(obj)/..., or a path
    relative to where make runs, as gyp writes one on Windows) as an
    absolute, normalized path."""
    d = word.replace("$(srcdir)", node).replace("$(obj)", os.path.join(build, "obj"))
    return os.path.normpath(d if os.path.isabs(d) else os.path.join(mk_dir, d))


def mk_list(text, name):
    """The words of the make variable `name` (a `name := \\` list)."""
    m = re.search(rf"^{re.escape(name)} :=(.*?)(?:\n\n|\n[A-Za-z#])", text, re.M | re.S)
    if not m:
        return []
    return [w for w in m.group(1).replace("\\\n", " ").split() if w]


def whole_archive(thin, out):
    """`thin`, an archive gyp's make writes thin (naming its members' objects
    where they are), as an ordinary one holding them, at `out`; an ordinary
    archive (cargo's) as it is, or, when it holds import members (Rust's
    raw-dylib imports on Windows), made again from its members; each without
    debug information. AR names the archiver (the LLVM release's llvm-ar)."""
    with open(thin, "rb") as f:
        magic = f.read(8)
    if magic == b"!<arch>\n":
        # Already an ordinary archive (cargo's).
        members = archive_members(thin)
        if any(is_import_member(data) for _, data in members):
            strip_members(members, out)
            return
        shutil.copyfile(thin, out)
    else:
        ar = os.environ.get("AR", "ar").split()
        listed = subprocess.run(ar + ["t", thin], capture_output=True, text=True, check=True).stdout.split()
        base = os.path.dirname(thin)
        members = [m if os.path.isabs(m) else os.path.join(base, m) for m in listed]
        if os.path.exists(out):
            os.remove(out)
        # The members in a response file: V8's archives name more than a
        # command line holds on Windows (32767 characters).
        rsp = out + ".members"
        with open(rsp, "w") as f:
            f.write("\n".join(m.replace(os.sep, "/") for m in members) + "\n")
        subprocess.run(ar + ["rcsD", out, "@" + rsp], check=True)
        os.remove(rsp)
    # Without debug information, as every slice ships its libraries: Node's
    # build compiles macOS with -gdwarf-2 (gyp's Xcode default), which makes
    # V8's archives gigabytes. STRIP names the stripper (the LLVM release's
    # llvm-strip).
    subprocess.run(os.environ.get("STRIP", "strip").split() + ["--strip-debug", out], check=True)


def archive_members(path):
    """An ordinary archive's members, in order, as (name, bytes): the GNU and
    COFF formats' (a name ending in '/', or '/<offset>' into the '//' table,
    where GNU ends a name with '/\\n' and COFF with a NUL) and the BSD
    format's ('#1/<length>', the name before the data); the symbol tables
    left out."""
    with open(path, "rb") as f:
        data = f.read()
    members = []
    names = b""
    k = 8
    while k + 60 <= len(data):
        header = data[k : k + 60]
        raw = header[:16].decode().rstrip()
        size = int(header[48:58].decode())
        body = data[k + 60 : k + 60 + size]
        k += 60 + size + (size & 1)
        if raw in ("/", "/SYM64/") or raw.startswith("__.SYMDEF"):
            continue
        if raw == "//":
            names = body
            continue
        if raw.startswith("#1/"):
            n = int(raw[3:])
            name, body = body[:n].rstrip(b"\0").decode(), body[n:]
            if name.startswith("__.SYMDEF"):
                continue
        elif raw.startswith("/"):
            # GNU ends a long name with "/\n", COFF with a NUL.
            start = int(raw[1:])
            end = min(e for e in (names.find(b"/\n", start), names.find(b"\0", start)) if e >= 0)
            name = names[start:end].decode()
        else:
            name = raw[:-1] if raw.endswith("/") else raw
        members.append((name, body))
    return members


def is_import_member(data):
    """Whether an archive member is a COFF short import object (an import
    library's entry for one function of a DLL: Sig1 0, Sig2 0xFFFF, version
    0; a bigobj object shares the signatures with version 2), which Rust
    writes into a staticlib for each raw-dylib import on Windows."""
    return data[:6] == b"\0\0\xff\xff\0\0"


def strip_members(members, out):
    """An archive at `out` of `members` (archive_members'), in their order,
    each object without debug information and each import member as it is:
    a stripper refuses an archive holding import members."""
    work = out + ".members.d"
    if os.path.isdir(work):
        shutil.rmtree(work)
    paths = []
    objects = []
    for k, (name, data) in enumerate(members):
        d = os.path.join(work, str(k))
        os.makedirs(d)
        path = os.path.join(d, os.path.basename(name))
        with open(path, "wb") as f:
            f.write(data)
        paths.append(path)
        if not is_import_member(data):
            objects.append(path)
    strip_rsp = os.path.join(work, "strip.rsp")
    with open(strip_rsp, "w") as f:
        f.write("\n".join(p.replace(os.sep, "/") for p in objects) + "\n")
    subprocess.run(os.environ.get("STRIP", "strip").split() + ["--strip-debug", "@" + strip_rsp], check=True)
    ar_rsp = os.path.join(work, "ar.rsp")
    with open(ar_rsp, "w") as f:
        f.write("\n".join(p.replace(os.sep, "/") for p in paths) + "\n")
    if os.path.exists(out):
        os.remove(out)
    ar = os.environ.get("AR", "ar").split()
    subprocess.run(ar + ["rcsD", out, "@" + ar_rsp], check=True)
    shutil.rmtree(work)


def depfile_paths(text):
    """The dependencies of the rule in a gyp make depfile (its `cmd_` line
    first, then `<object>: <dependency>...`)."""
    m = re.search(r"^[^\s:]+\.o:(.*?)(?:\n\n|\Z)", text, re.M | re.S)
    if not m:
        return []
    # gyp's fixed-up depfiles follow the rule with an empty one for each
    # dependency (`<header>:`), which name nothing more.
    return [w for w in m.group(1).replace("\\\n", " ").split() if w and w != "\\" and not w.endswith(":")]


def target_facts(mk_dir, build, node, gen, mk_names, gen_sources):
    """What the make files `mk_names` compile: their sources (relative to
    Node's tree; a generated one as gen/<path>), defines, flags and include
    directories (Node's tree's relative; the build's generated directories
    as gen/<path>; any other's as "include", the slice's merged headers)."""
    facts = {"sources": [], "defines": [], "cflags": [], "cflags_c": [], "cflags_cc": [], "include": []}
    for mk in mk_names:
        with open(os.path.join(mk_dir, mk)) as f:
            text = f.read()
        base = os.path.dirname(os.path.join(mk_dir, mk))
        rel_base = os.path.relpath(base, mk_dir)
        for w in mk_list(text, "OBJS"):
            if "/gen/" in w:
                facts["sources"].append("gen/" + gen_sources[w.split("/gen/", 1)[1][: -len(".o")]])
                continue
            stem = w.split("$(TARGET)/", 1)[1][: -len(".o")]
            for ext in [".cc", ".cpp", ".c", ".S", ".s"]:
                if os.path.isfile(os.path.join(node, stem + ext)):
                    facts["sources"].append(stem + ext)
                    break
            else:
                die(f"no source for {w} in {mk}")
        for key, name in [("defines", "DEFS_Release"), ("cflags", "CFLAGS_Release"), ("cflags_c", "CFLAGS_C_Release"), ("cflags_cc", "CFLAGS_CC_Release")]:
            for w in mk_list(text, name):
                if key == "defines":
                    w = w.strip("'")[2:]
                if w not in facts[key]:
                    facts[key].append(w)
        for w in mk_list(text, "INCS_Release"):
            if not w.startswith("-I"):
                continue
            d = make_dir_path(w[2:], mk_dir, node, build)
            if d.startswith(gen + os.sep) or d == gen:
                d = "gen/" + posix_rel(d, gen) if d != gen else "gen"
            elif any(d == t or d.startswith(t + os.sep) for t in [os.path.join(node, "src"), os.path.join(node, "deps", "uv")]):
                d = posix_rel(d, node)
            else:
                d = "include"
            if d not in facts["include"]:
                facts["include"].append(d)
    return facts


def main():
    if len(sys.argv) != 4:
        die("usage: pack.py <node> <platform> <out>")
    node, platform, out = (os.path.abspath(a) for a in sys.argv[1:])
    platform = sys.argv[2]
    build = os.path.join(node, "out", "Release")
    gen = os.path.join(build, "obj", "gen")
    # Where gyp wrote the make files, and where make ran (the depfiles'
    # relative paths start there): tools/gyp_node.py has gyp write them into
    # out/, but on Windows (a win32 Python) into the tree's top.
    mk_dir = node if platform.startswith("windows-") else os.path.join(node, "out")
    with open(os.path.join(mk_dir, "node.target.mk")) as f:
        node_mk = f.read()
    with open(os.path.join(mk_dir, "node_base.target.mk")) as f:
        base_mk = f.read()
    dest = os.path.join(out, "node", platform)
    if os.path.isdir(dest):
        shutil.rmtree(dest)
    for d in ["lib", "include", "gen"]:
        os.makedirs(os.path.join(dest, d))
    sources = []

    # The archives, from the link of `node`.
    m = re.search(r"^\$\(builddir\)/node: LD_INPUTS := (.*)$", node_mk, re.M)
    if not m:
        die("node.target.mk has no LD_INPUTS for node")
    archives = []
    for w in m.group(1).split():
        if not w.endswith(".a"):
            continue
        # gyp's make names a static library by $(obj) (Linux) or by the
        # product directory, $(builddir) (macOS).
        path = w.replace("$(obj)", os.path.join(build, "obj")).replace("$(builddir)", build)
        name = os.path.basename(path)
        if name in NOT_SLICE:
            continue
        if not os.path.isfile(path):
            die(f"node links {path}, which is not there")
        whole_archive(path, os.path.join(dest, "lib", name))
        archives.append(name)
    whole = []
    flags = mk_list(node_mk, "LDFLAGS_Release")
    inside = False
    for w in flags:
        if w == "-Wl,--whole-archive":
            inside = True
        elif w == "-Wl,--no-whole-archive":
            inside = False
        elif w.startswith("-Wl,-force_load,"):
            # macOS: one archive linked whole.
            name = os.path.basename(w[len("-Wl,-force_load,") :])
            if name in archives and name not in whole:
                whole.append(name)
        elif inside and os.path.basename(w) in archives and os.path.basename(w) not in whole:
            whole.append(os.path.basename(w))
    libs = [w[2:] for w in mk_list(node_mk, "LIBS") if w.startswith("-l")]
    # mingw-w64: -pthread on the link is winpthreads (-lpthread), which the
    # driver's defaults do not link and Node's C++ needs (V8's Abseil keeps
    # its per-thread identity in a pthread key there). On Linux and macOS
    # the threads are the C library's, which every program links.
    if platform.startswith("windows-") and "-pthread" in flags and "pthread" not in libs:
        libs.append("pthread")
    # Static libraries `node` links by path in LIBS: the Rust crates V8's
    # Temporal is built on (libnode_crates.a, cargo's).
    for w in mk_list(node_mk, "LIBS"):
        if w.endswith(".a"):
            path = os.path.normpath(w.replace("$(obj)", os.path.join(build, "obj")).replace("$(builddir)", build))
            name = os.path.basename(path)
            if not os.path.isfile(path):
                die(f"node links {path}, which is not there")
            if name not in archives:
                whole_archive(path, os.path.join(dest, "lib", name))
                archives.append(name)
    # macOS: the frameworks Node's link names (-framework <name>).
    frameworks = []
    words = mk_list(node_mk, "LIBS") + flags
    for k, w in enumerate(words):
        if w == "-framework" and k + 1 < len(words) and words[k + 1] not in frameworks:
            frameworks.append(words[k + 1])

    # The headers Node's own C++ reads outside its tree and libuv, by the
    # include directory each is found through; the generated sources and
    # headers.
    roots = []
    for w in mk_list(base_mk, "INCS_Release"):
        if not w.startswith("-I"):
            continue
        roots.append(make_dir_path(w[2:], mk_dir, node, build))
    own = [os.path.join(node, "src"), os.path.join(node, "deps", "uv"), gen]
    placed = {}
    reads = {"node": set(), "uv": set()}
    deps_dir = os.path.join(build, ".deps")
    for walked, _, names in os.walk(deps_dir):
        target = walked.replace("\\", "/") + "/"
        if "/obj.target/libuv/" in target:
            for name in names:
                if name.endswith(".o.d"):
                    with open(os.path.join(walked, name)) as f:
                        for p in depfile_paths(f.read()):
                            p = os.path.normpath(p if os.path.isabs(p) else os.path.join(mk_dir, p))
                            if p.startswith(os.path.join(node, "deps", "uv") + os.sep):
                                reads["uv"].add(posix_rel(p, node))
            continue
        if "/obj.target/node_base/" not in target and "/obj.target/libnode/" not in target:
            continue
        for name in names:
            if not name.endswith(".o.d"):
                continue
            with open(os.path.join(walked, name)) as f:
                for p in depfile_paths(f.read()):
                    p = os.path.normpath(p if os.path.isabs(p) else os.path.join(mk_dir, p))
                    if not p.startswith(node + os.sep):
                        continue  # the toolchain's and the system's
                    if p.startswith(gen + os.sep):
                        rel = os.path.relpath(p, gen)
                        os.makedirs(os.path.dirname(os.path.join(dest, "gen", rel)), exist_ok=True)
                        shutil.copyfile(p, os.path.join(dest, "gen", rel))
                        continue
                    if any(p.startswith(o + os.sep) for o in own):
                        reads["node"].add(posix_rel(p, node))
                        continue
                    root = max((r for r in roots if p.startswith(r + os.sep)), key=len, default="")
                    if root == "":
                        die(f"Node's C++ reads {p}, under none of its include directories")
                    rel = os.path.relpath(p, root)
                    if rel in placed and placed[rel] != p:
                        die(f"two headers are included as {rel}: {placed[rel]} and {p}")
                    placed[rel] = p
    for rel, p in sorted(placed.items()):
        os.makedirs(os.path.dirname(os.path.join(dest, "include", rel)), exist_ok=True)
        shutil.copyfile(p, os.path.join(dest, "include", rel))
    # The generated sources Node's own C++ is compiled with.
    sources = []
    gen_sources = {}
    for mk in ["node_base.target.mk", "libnode.target.mk"]:
        with open(os.path.join(mk_dir, mk)) as f:
            for w in mk_list(f.read(), "OBJS"):
                if "/gen/" in w:
                    stem = w.split("/gen/", 1)[1][: -len(".o")]
                    for ext in [".cc", ".cpp"]:
                        if os.path.isfile(os.path.join(gen, stem + ext)):
                            rel = stem + ext
                            break
                    else:
                        die(f"no generated source for {w}")
                    os.makedirs(os.path.dirname(os.path.join(dest, "gen", rel)), exist_ok=True)
                    shutil.copyfile(os.path.join(gen, rel), os.path.join(dest, "gen", rel))
                    sources.append(rel)
                    gen_sources[stem] = rel
    facts = {
        "node": target_facts(mk_dir, build, node, gen, ["node_base.target.mk", "libnode.target.mk"], gen_sources),
        "uv": target_facts(mk_dir, build, node, gen, [os.path.join("deps", "uv", "libuv.target.mk")], gen_sources),
        "archives": archives,
        "whole_archives": whole,
        "libs": libs,
        "frameworks": frameworks,
    }
    facts["node"]["reads"] = sorted(reads["node"])
    facts["uv"]["reads"] = sorted(reads["uv"])
    with open(os.path.join(dest, "build.json"), "w") as f:
        json.dump(facts, f, indent=2)
        f.write("\n")

    # npm, as `make install` lays it out, and Node's license.
    npm = os.path.join(out, "node", "npm")
    if os.path.isdir(npm):
        shutil.rmtree(npm)
    shutil.copytree(os.path.join(node, "deps", "npm"), npm, symlinks=True)
    shutil.copyfile(os.path.join(node, "LICENSE"), os.path.join(out, "node", "LICENSE"))
    print(
        f"node/pack.py: {platform}: {len(archives)} archives ({len(whole)} whole), "
        f"{len(placed)} headers, {len(sources)} generated sources"
    )


if __name__ == "__main__":
    main()
