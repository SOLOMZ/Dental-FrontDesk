#!/usr/bin/env python3
"""make_bundle.py - pack the unified single-file bundle (fd_unified.exe).

Appends a payload container to the natively-static MinGW launcher
(tools/fd_launcher.c -> build/fd_launcher.exe) producing one distributable
.exe that carries:

    fd_tui.exe        the cygwin-ABI unified client (operations + clinical)
    fd_voice.exe      speech to text, with transcribe.cpp in voice/
    fd_host.exe       serves the models to the clinic's other computers
    curl.exe          all connections to the internet
    llm/              llama.cpp's server, for the agent's model
    fonts/            joined Arabic letters for the classic Windows console
    msys-2.0.dll      cygwin/MSYS2 runtime (cannot be static-linked; the
                      launcher deploys it next to the client so the pair is
                      self-contained inside the bundle dir)
    dentasm.exe       GPU radiograph engine (dentharness)
    dentnet_v1.dnet   vision weights        dentbank.dbk  BM25 dictionary
    dentlm_v1.dlm     LLM weights           knowledge/knowledge.db (DentBank index)

Container layout (little-endian), appended after the launcher image:
    entries: u32 name_len | name ('/' separated) | u64 size | u64 packed size | data
             packed with LZMS by the Compression API of Windows (cabinet.dll),
             so neither side needs a library for it
    up to 7 zeros, so that a signature, which starts at a multiple of 8, follows at once
    footer (last 16 bytes): u32 magic 'FDB2' | u32 count | u64 blob_offset

Usage: python tools/make_bundle.py   (run via `make bundle`)
"""
import ctypes
import os
import re
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MAGIC = 0x32424446  # 'FDB2' LE
OUT = os.path.join(ROOT, "fd_unified.exe")

# (source path relative to repo root, archive name)
ENTRIES = [
    ("fd_tui.exe", "fd_tui.exe"),
    ("fd_voice.exe", "fd_voice.exe"),  # speech to text; voice/ and llm/ join it below
    ("fd_host.exe", "fd_host.exe"),
    ("curl.exe", "curl.exe"),  # insists on quantum-safe connections, Windows' own cannot
    ("third_party/curl/COPYING-windows.txt", "licenses/curl.txt"),
    ("third_party/sqlite/LICENSE", "licenses/sqlite.txt"),
    ("third_party/mlkem/LICENSE", "licenses/mlkem.txt"),
    ("fonts/DejaVuSansMono.ttf", "fonts/DejaVuSansMono.ttf"),
    ("fonts/LICENSE", "fonts/LICENSE"),
    ("msys-2.0.dll", "usr/bin/msys-2.0.dll"),  # resolved specially below; \
    # the usr/bin location is REQUIRED: the MSYS2 runtime computes its POSIX \
    # root as dll_dir/../.. , so a flat copy next to the exes would give the \
    # bundle the wrong root (getcwd/absolute paths break).
    ("dentharness/build/dentasm.exe", "dentasm.exe"),
    ("dentharness/dentnet_v1.dnet", "dentnet_v1.dnet"),
    ("dentharness/dentbank.dbk", "dentbank.dbk"),
    ("dentharness/dentlm_v1.dlm", "dentlm_v1.dlm"),
    ("knowledge/knowledge.db", "knowledge/knowledge.db"),
]

MISSING = (
    "missing required component %s - run `make all` (and `make knowledge`) "
    "first, or `build.bat` for the full Windows build"
)


def resolve_msys_runtime():
    """Prefer the repo-root copy (build.bat deploys it); fall back to MSYS2."""
    local = os.path.join(ROOT, "msys-2.0.dll")
    if os.path.isfile(local):
        return local
    for cand in (
        r"C:\msys64\usr\bin\msys-2.0.dll",
        os.path.join(os.environ.get("MSYS2_ROOT", r"C:\msys64"),
                     "usr", "bin", "msys-2.0.dll"),
    ):
        if os.path.isfile(cand):
            return cand
    sys.exit("msys-2.0.dll not found (repo root or MSYS2 usr/bin)")


def ensure_knowledge_db():
    db = os.path.join(ROOT, "knowledge", "knowledge.db")
    if os.path.isfile(db):
        return
    print("[bundle] knowledge.db absent - building index ...")
    py = sys.executable
    r = subprocess.run([py, os.path.join(ROOT, "tools",
                                         "build_knowledge_index.py")],
                       cwd=ROOT, capture_output=True, text=True)
    if r.returncode != 0 or not os.path.isfile(db):
        sys.exit("[bundle] knowledge index build failed:\n" + r.stdout +
                 r.stderr)


def lzms(data, size=None):
    """Packs; with size, unpacks what will be that long."""
    cab, n = ctypes.WinDLL("cabinet", use_last_error=True), ctypes.c_size_t()
    kind = "Compress" if size is None else "Decompress"
    room = len(data) + 65536 if size is None else size
    h, out, block = ctypes.c_void_p(), ctypes.create_string_buffer(room + 1), ctypes.c_uint32(64 << 20)
    ok = getattr(cab, f"Create{kind}or")(5, None, ctypes.byref(h))  # COMPRESS_ALGORITHM_LZMS
    if ok and size is None:  # COMPRESS_INFORMATION_CLASS_BLOCK_SIZE: the whole file at once
        ok = cab.SetCompressorInformation(h, 1, ctypes.byref(block), ctypes.c_size_t(4))
    ok = ok and getattr(cab, kind)(h, data, ctypes.c_size_t(len(data)), out, ctypes.c_size_t(room),
                                   ctypes.byref(n))
    error = ctypes.get_last_error()
    getattr(cab, f"Close{kind}or")(h)
    if not ok:
        sys.exit(f"[bundle] {kind}: Windows error {error}")
    return out.raw[:n.value]


def pack(path):
    with open(path, "rb") as f:
        data = f.read()
    small = lzms(data)
    if lzms(small, len(data)) != data:
        sys.exit(f"[bundle] {path} does not come out as it went in")
    return len(data), small


def load_flags(exe):
    """DependentLoadFlags of a 64-bit program: where Windows may look for its DLLs. 0 = anywhere."""
    at = lambda fmt, off: struct.unpack_from("<" + fmt, exe, off)
    pe, = at("I", 0x3C)
    n, opt = at("H", pe + 6)[0], at("H", pe + 20)[0]
    rva, _ = at("II", pe + 24 + 112 + 10 * 8)  # directory 10: the load configuration
    for i in range(n):
        size, start, _, raw = at("4I", pe + 24 + opt + 40 * i + 8)
        if rva and start <= rva < start + size:
            return at("H", raw + rva - start + 78)[0]
    return 0


def check_signed(head):
    """The launcher must find its bundle with a signature behind it too. Tried with one file that is not
    fd_tui.exe: 9007 says that it was unpacked and the client is missing, 9003 that no bundle was found."""
    data = lzms(b"x")
    exe = bytearray(head + struct.pack("<I1sQQ", 1, b"x", 1, len(data)) + data)
    exe += bytes(-len(exe) % 8) + struct.pack("<IIQ", MAGIC, 1, len(head))
    signed = exe + bytes(8)
    pe, = struct.unpack_from("<I", head, 0x3C)
    struct.pack_into("<II", signed, pe + 24 + 112 + 4 * 8, len(exe), 8)  # directory 4: the signature
    for what, image in ("unsigned", exe), ("signed", signed):
        with tempfile.TemporaryDirectory(dir=os.path.join(ROOT, "build")) as tmp:
            path = os.path.join(tmp, "try.exe")
            with open(path, "wb") as f:
                f.write(image)
            r = subprocess.run([path], env={**os.environ, "LOCALAPPDATA": tmp}, capture_output=True, text=True)
        if r.returncode != 9007:
            sys.exit(f"[bundle] the launcher does not work {what}: {r.returncode} {r.stderr}")


def main():
    launcher = os.path.join(ROOT, "build", "fd_launcher.exe")
    if not os.path.isfile(launcher):
        sys.exit(MISSING % "build/fd_launcher.exe (run `make bundle`)")
    ensure_knowledge_db()

    # Users have no MSYS2: msys-2.0.dll is the only DLL of it that we ship.
    for exe in ("fd_tui", "fd_voice", "fd_host", "fd_server", "fd_chat"):
        with open(os.path.join(ROOT, exe + ".exe"), "rb") as f:
            lost = set(re.findall(rb"msys-[\w.+-]+\.dll", f.read())) - {b"msys-2.0.dll"}
        if lost:
            sys.exit(f"[bundle] {exe}.exe needs {lost}, which users do not have")

    with open(launcher, "rb") as f:
        head = f.read()
    if load_flags(head) != 0x800:  # LOAD_LIBRARY_SEARCH_SYSTEM32
        sys.exit("[bundle] the launcher would load a DLL that lies beside it: _load_config_used is not in it")
    check_signed(head)

    blob = bytearray()
    manifest = []
    more = []
    for folder, lost in (("voice", "speech"), ("llm", "the agent")):
        found = [os.path.relpath(os.path.join(d, f), ROOT).replace(os.sep, "/")
                 for d, _, files in os.walk(os.path.join(ROOT, folder)) for f in sorted(files)]
        if not found:
            print(f"[bundle] no {folder}/ (`make {folder}`): {lost} will need a service")
        more += found
    names, paths = [], []
    for src, arc in ENTRIES + [(m, m) for m in more]:
        path = resolve_msys_runtime() if src == "msys-2.0.dll" \
            else os.path.join(ROOT, src.replace("/", os.sep))
        if not os.path.isfile(path):
            sys.exit(MISSING % path)
        names.append(arc)
        paths.append(path)
    with ThreadPoolExecutor(4) as pool:
        for arc, (size, data) in zip(names, pool.map(pack, paths)):
            name = arc.encode("ascii")
            blob += struct.pack("<I", len(name)) + name
            blob += struct.pack("<QQ", size, len(data)) + data
            manifest.append((arc, size, len(data)))

    blob += bytes(-(len(head) + len(blob)) % 8)
    footer = struct.pack("<IIQ", MAGIC, len(manifest), len(head))
    with open(OUT, "wb") as f:
        f.write(head)
        f.write(blob)
        f.write(footer)

    # --- verify: re-read and walk the container ---
    with open(OUT, "rb") as f:
        f.seek(-16, os.SEEK_END)
        magic, count, blob_off = struct.unpack("<IIQ", f.read(16))
        assert magic == MAGIC, "footer magic mismatch"
        assert count == len(manifest), "entry count mismatch"
        f.seek(blob_off)
        for i, (arc, size, packed) in enumerate(manifest):
            (nlen,) = struct.unpack("<I", f.read(4))
            name = f.read(nlen).decode("ascii")
            sizes = struct.unpack("<QQ", f.read(16))
            f.seek(packed, os.SEEK_CUR)
            assert name == arc and sizes == (size, packed), f"entry {i} mismatch"
        assert 0 <= os.path.getsize(OUT) - 16 - f.tell() < 8, "trailing bytes"

    total = os.path.getsize(OUT)
    print("[bundle] fd_unified.exe packed and verified:")
    for arc, size, packed in manifest:
        print(f"         {arc:<34} {size / 1048576:8.2f} MB, packed {packed / 1048576:6.2f}")
    print(f"         {'TOTAL':<34} {sum(m[1] for m in manifest) / 1048576:8.2f} MB,"
          f" the file {total / 1048576:.2f}")
    print("[bundle] run:  fd_unified.exe            (interactive; starts with an empty clinic)")
    print("        fd_unified.exe --db C:\\path\\clinic.db")
    print("        fd_unified.exe --diag <image>   (headless X-ray analysis)")


if __name__ == "__main__":
    main()
