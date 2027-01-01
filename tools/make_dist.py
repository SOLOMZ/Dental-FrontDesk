#!/usr/bin/env python3
"""make_dist.py - packages for Windows, Linux and macOS in dist/ (`make dist`).

Windows gets the programs that `make bundle` built. The Linux and macOS ones are
cross-compiled here with zig: static on Linux, so any distribution runs them.
Only fd_voice there needs glibc, to load the speech library, which is included;
where glibc is missing fd_voice_static takes its place. Linux packages carry their own curl,
because many small systems have none; the others come with it.
zig needs no install:  pip install --target DIR ziglang
then                   ZIG=DIR/ziglang/zig make dist
"""
import hashlib
import io
import os
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True
import get_llm

ROOT = Path(__file__).resolve().parent.parent
DIST = ROOT / "dist"
TARGETS = {
    "linux-x86_64": "x86_64-linux-musl",
    "linux-arm64": "aarch64-linux-musl",
    "linux-armv7": "arm-linux-musleabihf",
    "macos-x86_64": "x86_64-macos.11.0",  # the oldest macOS they start on; without
    "macos-arm64": "aarch64-macos.11.0",  # it zig asks for its own newest one
}
PROGRAMS = {
    "fd_tui": "src/tui/fd_tui.c",
    "fd_server": "src/net/fd_server.c",
    "fd_chat": "src/client/fd_chat_app.c",
    "fd_host": "src/net/fd_host.c",
}
VOICE = ["src/client/fd_voice.c", "src/client/fd_net.c", "src/client/fd_json.c",
         "src/client/fd_pair.c"]
TLS = "third_party/mbedtls"  # only in fd_host; the folders as in the Makefile
TLS_INC = ["-DMBEDTLS_CONFIG_FILE=<fd_tls_config.h>", "-DTF_PSA_CRYPTO_CONFIG_FILE=<fd_crypto_config.h>"]
for d in ["", "/include", "/library"] + ["/tf-psa-crypto/" + d for d in (
        "include", "core", "platform", "utilities", "dispatch", "extras",
        "drivers/builtin/include", "drivers/builtin/src")]:
    TLS_INC += ["-isystem", TLS + d]
CURL = "https://github.com/stunnel/static-curl/releases/download/8.24.0/curl-linux-%s-musl-8.24.0.tar.xz"
CURL_SHA256 = {
    "x86_64": "baedef270fcafd7aa5cbf45a53848ac50d8ad26478a205bc1eb5c0c79155b7a6",
    "aarch64": "1ff775b469c890c308c60aa00ce4f1cd418540087ec505ddf3b918515b9c1fe0",
    "armv7": "2b52e0ebd995ae2d16f7a6536163b5cec3fe3e9f436bd4a44922a15b8b9e6bb5",
}
FLAGS = ["-std=c11", "-D_POSIX_C_SOURCE=200809L", "-O2", "-Iinclude", "-Ithird_party/sqlite"]
STRICT = ["-Wall", "-Wextra", "-Werror"]
DATA = {
    "dentharness/dentnet_v1.dnet": "dentnet_v1.dnet",
    "knowledge/knowledge.db": "knowledge/knowledge.db",
}

START = """#!/bin/sh
# Starts FrontDesk. The clinic's data stays in one folder of this account, so a
# new version of the program finds it again.
case $(uname -s) in
    Darwin) data="$HOME/Library/Application Support/FrontDesk" ;;
    *) data="${XDG_DATA_HOME:-$HOME/.local/share}/frontdesk" ;;
esac
umask 077
mkdir -p "$data" || exit 1
exec "$(cd "$(dirname "$0")" && pwd)/fd_tui" --db "$data/frontdesk.db" "$@"
"""

README = """FrontDesk for %(name)s

Start:    %(start)s
Data:     %(data)s
Password: the first start asks for one: it encrypts the database, its copies and the
          patients' files. Write the recovery code down on paper. Turn on the
          computer's own disk encryption as well (%(crypt)s).
Backups:  the folder "backups" beside the data, one a day. This disk can fail as a
          whole: name a folder on another one (A, "Rooms, lock, second backup ...").
Patients: each has a folder in "patients" beside the data: X-rays, images,
          documents (F on the patient's page). Only the second backup has them too.
Sending:  text messages and insurance checks need an account at a service (A, "Text
          messages", "Insurance checks"). Each goes out only when you send it.
X-ray:    F6 gives hints on whole-jaw films. It is no medical device.
Keys:     press ? in the program.
Restore:  %(cmd)s --restore COPY
Speech:   Ctrl+R. With a key it goes to the service in the settings; to keep it
          on this computer: %(voice)s
Agent:    F7, then O for the settings. %(agent)s
Others:   this computer's models can serve the clinic's other computers: in the
          same settings, AI provider "built-in, and it serves ...", or without
          a screen %(host)s. It shows a code; the others choose
          "another computer" and type it. Encrypted; from the internet too.
Language: English or Arabic, asked at the first start; F12 switches.
          Boxes instead of Arabic letters: the terminal's font has none;
          choose DejaVu Sans Mono in the terminal's settings.
Licence:  MIT, LICENSE.txt. Not the X-ray model (dentnet_v1.dnet): research and teaching only,
          ask the authors of its films, DENTEX, before any commercial use.
TLS:      Mbed TLS (https://www.trustedfirmware.org/projects/mbed-tls),
          Apache-2.0, licenses/mbedtls.txt; mlkem-native, licenses/mlkem.txt.
          SQLite3 Multiple Ciphers, MIT, licenses/sqlite.txt.
%(extra)s

Internet: only over quantum-safe connections (X25519MLKEM768), unless the settings
          say otherwise. Ctrl+X disconnects at once.
"""

MAC_NOTE = """Blocked by macOS after a download?  xattr -dr com.apple.quarantine .
curl:     services on the internet need a curl that can do quantum-safe connections;
          the one of macOS may not. "brew install curl", then in this folder:
          ln -s "$(brew --prefix curl)/bin/curl" curl
"""

CURL_NOTE = """curl:     this folder has its own (https://curl.se, licenses/curl.txt; the
          static build of https://github.com/stunnel/static-curl with OpenSSL,
          Apache-2.0). Delete it and the system's is used.
"""


BUILT_IN = "It runs a language model (.gguf with a\n          chat template) by itself: put one into %s,\n          or choose the file there. llama.cpp does the work: llm/LICENSE."
NO_LLM = "llama.cpp has no program for this\n          computer: choose a service, or a server on another computer."


def lib_sources():
    """The library's C files, as the Makefile lists them."""
    text = (ROOT / "Makefile").read_text(encoding="utf-8").replace("\\\n", " ")
    lists = dict(re.findall(r"^(\w+_SRC)\s*=\s*(.*)$", text, re.M))
    names = [n for v in lists.values() for n in v.split() if n.endswith(".c")]
    assert "src/storage/sqlite_store.c" in names, "Makefile lists have moved"
    return names


def sqlite_flags():
    """SQLite's options, as the Makefile passes them."""
    text = (ROOT / "Makefile").read_text(encoding="utf-8").replace("\\\n", " ")
    flags = re.search(r"^SQLITE_DEF\s*=\s*(.*)$", text, re.M)[1].split()
    assert "-DSQLITE_ENABLE_PREUPDATE_HOOK" in flags, "SQLITE_DEF has moved"
    return flags


def static_curl(arch):
    """curl for Linux, fetched once and checked every time."""
    path = ROOT / "build" / f"curl-{arch}.tar.xz"
    if not path.is_file():
        with urllib.request.urlopen(CURL % arch, timeout=60) as r:
            path.write_bytes(r.read())
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != CURL_SHA256[arch]:
        raise SystemExit(f"{path} is not the expected file: delete it and try again")
    with tarfile.open(fileobj=io.BytesIO(data)) as tar:
        return tar.extractfile("curl").read()


def voice_files(name):
    """The speech library that get_voice.sh fetches, or [] where there is none."""
    text = (ROOT / "tools/get_voice.sh").read_text(encoding="utf-8")
    key = name.replace("arm64", "aarch64") if name.startswith("linux") else name
    m = re.search(r"n=(%s-\S+)\s+sum=([0-9a-f]{64})" % re.escape(key), text)
    if not m:
        return []
    v = re.search(r"^V=(\S+)", text, re.M)[1]
    asset = f"transcribe-native-{v}-{m[1]}.tar.gz"
    path = ROOT / "build" / asset
    if not path.is_file():
        url = f"https://github.com/handy-computer/transcribe.cpp/releases/download/v{v}/{asset}"
        with urllib.request.urlopen(url, timeout=60) as r:
            path.write_bytes(r.read())
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != m[2]:
        raise SystemExit(f"{path} is not the expected file: delete it and try again")
    with tarfile.open(fileobj=io.BytesIO(data)) as tar:
        return [("voice/" + t.name.split("/", 1)[1], tar.extractfile(t).read(), 0o755)
                for t in tar if t.isfile() or t.issym()]


def dnet_flags():
    """The weights' hash and "untrained" mark, as the Makefile passes them."""
    text = (ROOT / "dentharness/config.inc").read_text(encoding="utf-8")
    return ["-DFD_DNET_UNTRAINED=" + re.search(r"^%define DNET_UNTRAINED *([01])", text, re.M)[1],
            "-DFD_DNET_SHA256=" + re.search(r"^%define DNET_SHA256 *([0-9a-fx,]*)", text, re.M)[1]]


def run(args):
    r = subprocess.run(args, cwd=ROOT, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(" ".join(map(str, args)) + "\n" + r.stdout + r.stderr)


def cross(zig, targets, extra=()):
    """Builds the programs for all targets side by side, into build/TARGET/."""
    compile_, link = [], []
    for target in targets:
        cc = [zig, "cc", "-target", target, *extra]
        flags = FLAGS + STRICT + (["-D_DARWIN_C_SOURCE"] if "macos" in target else [])
        out = ROOT / "build" / target
        out.mkdir(parents=True, exist_ok=True)
        objs = [out / "sqlite3.o"]
        (out / "sys").mkdir(exist_ok=True)
        (out / "sys/syscall.h").write_text("")  # zig 0.16 has none for macOS, where SQLite only includes it
        compile_.append(cc + sqlite_flags() + ["-idirafter", out, "-O2", "-w", "-c", "third_party/sqlite/sqlite3.c", "-o", objs[0]])
        for src in lib_sources():
            objs.append(out / (Path(src).stem + ".o"))
            more = ["-O3"] + dnet_flags() if src.endswith("fd_dentcpu.c") else []
            compile_.append(cc + flags + more + ["-c", src, "-o", objs[-1]])
        tls = []
        for src in sorted((ROOT / TLS).rglob("*.c")):
            tls.append(out / ("tls_" + src.stem + ".o"))
            compile_.append(cc + ["-std=c11", "-D_GNU_SOURCE", "-O2", "-w", *TLS_INC, "-c", src, "-o", tls[-1]])
        assert len(set(tls)) == len(tls) > 50, "two of Mbed TLS's files have the same name"
        libc = [out / "zig_libc.o"] if "musl" in target else []
        compile_ += [cc + flags + ["-fno-builtin", "-c", "tools/zig_libc.c", "-o", o] for o in libc]
        link += [cc + flags + (TLS_INC + tls if name == "fd_host" else []) +
                 ["-s", src, *libc, *objs, "-lm", "-lpthread", "-o", out / name]
                 for name, src in PROGRAMS.items()]
        voice = flags + ["-s", *VOICE, "-lm", "-lpthread"]
        if "musl" in target:
            glibc = target.replace("musl", "gnu") + ".2.17"  # of 2012: any that is in use has it
            link += [cc + voice + [*libc, "-o", out / "fd_voice_static"],
                     [zig, "cc", "-target", glibc, *extra, *voice, "-ldl", "-o", out / "fd_voice"]]
        else:
            link.append(cc + voice + ["-o", out / "fd_voice"])
    with ThreadPoolExecutor(max(2, (os.cpu_count() or 4) * 2 // 3)) as pool:
        list(pool.map(run, compile_))
        list(pool.map(run, link))


def pack_unix(name, target):
    folder = ROOT / "build" / target
    mac = name.startswith("macos")
    llm = [("llm/" + n, data, 0o755) for n, data in get_llm.files(name)]
    voice = voice_files(name)
    start = "FrontDesk.command" if mac else "frontdesk"
    about = {
        "name": name,
        "start": "./" + start + (" in Terminal, or double-click it" if mac else ""),
        "cmd": "./" + start,
        "data": "~/Library/Application Support/FrontDesk" if mac else "~/.local/share/frontdesk",
        "voice": ("" if voice else "sh get_voice.sh, and ") +
                 "put a speech model\n          (.gguf) into the folder models beside the programs",
        "host": "./fd_host",
        "extra": MAC_NOTE if mac else CURL_NOTE,
        "crypt": "FileVault" if mac else "LUKS",
    }
    text = README % {**about, "agent": BUILT_IN % "the folder models" if llm else NO_LLM}
    names = [*PROGRAMS, "fd_voice"] + ([] if mac else ["fd_voice_static"])
    files = [(p, (folder / p).read_bytes(), 0o755) for p in names] + llm + voice
    files.append(("licenses/mbedtls.txt", (ROOT / TLS / "LICENSE").read_bytes(), 0o644))
    files += [(f"licenses/{n}.txt", (ROOT / "third_party" / n / "LICENSE").read_bytes(), 0o644) for n in ("mlkem", "sqlite")]
    files.append(("get_voice.sh", (ROOT / "tools/get_voice.sh").read_bytes().replace(b"\r", b""), 0o755))
    if not mac:
        files += [("curl", static_curl(name.split("-")[1].replace("arm64", "aarch64")), 0o755),
                  ("licenses/curl.txt", (ROOT / "third_party/curl/COPYING").read_bytes(), 0o644)]
    files += [("LICENSE.txt", (ROOT / "LICENSE").read_bytes(), 0o644), (start, START.encode(), 0o755), ("README.txt", text.encode(), 0o644)]
    files += [(dst, (ROOT / src).read_bytes(), 0o644) for src, dst in DATA.items()]
    path = DIST / f"frontdesk-{name}.tar.xz"
    with tarfile.open(path, "w:xz") as tar:
        for arc, data, mode in files:
            info = tarfile.TarInfo(f"frontdesk-{name}/{arc}")
            info.size, info.mode, info.mtime = len(data), mode, int(ROOT.joinpath("Makefile").stat().st_mtime)
            tar.addfile(info, io.BytesIO(data))
    return path


def pack_windows():
    text = README % {
        "name": "windows-x86_64", "start": "fd_unified.exe", "cmd": "fd_unified.exe",
        "data": "%LOCALAPPDATA%\\fd-unified\\frontdesk.db",
        "voice": "the folder D:\\MODELS or models in your user\n          folder needs a speech model (.gguf), such as Cohere Transcribe\n          Arabic (for English too)",
        "agent": BUILT_IN % "D:\\MODELS or models", "host": "fd_unified.exe --host",
        "extra": "Use Windows Terminal or the normal console window.\n", "crypt": "BitLocker or device encryption",
    }
    path = DIST / "frontdesk-windows-x86_64.zip"
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for f in ("fd_unified.exe", "fd_server.exe", "fd_chat.exe", "msys-2.0.dll"):
            z.write(ROOT / f, "frontdesk-windows-x86_64/" + f)
        z.write(ROOT / "curl.exe", "frontdesk-windows-x86_64/curl.exe")  # fd_chat.exe looks beside itself
        z.write(ROOT / "third_party/curl/COPYING-windows.txt", "frontdesk-windows-x86_64/licenses/curl.txt")
        for n in ("mlkem", "sqlite"):
            z.write(ROOT / "third_party" / n / "LICENSE", f"frontdesk-windows-x86_64/licenses/{n}.txt")
        z.write(ROOT / "LICENSE", "frontdesk-windows-x86_64/LICENSE.txt")
        z.write(ROOT / TLS / "LICENSE", "frontdesk-windows-x86_64/licenses/mbedtls.txt")
        z.write(ROOT / "fonts/LICENSE", "frontdesk-windows-x86_64/licenses/dejavu-font.txt")
        z.writestr("frontdesk-windows-x86_64/README.txt", text.replace("\n", "\r\n"))
    return path


def main():
    zig = os.environ.get("ZIG") or shutil.which("zig")
    if not zig:
        sys.exit(__doc__)
    newest = max(p.stat().st_mtime for d in ("src", "include") for p in (ROOT / d).rglob("*.[ch]"))
    for f in ("fd_unified.exe", "fd_server.exe", "fd_chat.exe"):  # on 2026-12-31 a package was older than its fixes
        if (ROOT / f).is_file() and (ROOT / f).stat().st_mtime < newest:
            sys.exit(f"{f} is older than src/: make bundle first")
    DIST.mkdir(exist_ok=True)
    cross(zig, TARGETS.values())
    done = [pack_unix(*t) for t in TARGETS.items()]
    if (ROOT / "fd_unified.exe").is_file():
        done.append(pack_windows())
    for p in done:
        print(f"{p.relative_to(ROOT)}  {p.stat().st_size / 1048576:.1f} MB")


if __name__ == "__main__":
    main()
