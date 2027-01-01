#!/usr/bin/env python3
"""get_llm.py - fetches llama.cpp (MIT), which runs the agent's language model on
this computer, into the folder llm/ beside the programs (`make llm`).

    python get_llm.py [FOLDER [SYSTEM]]     SYSTEM = one of SHA256, for another one

Only the server and its libraries are kept. A model comes separately: any .gguf
with a chat template, in the folder models/ or where the settings say.
"""
import hashlib
import io
import platform
import re
import sys
import tarfile
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = "b13368"  # the release v1.2.0
URL = "https://github.com/ggml-org/llama.cpp/releases/download/{0}/llama-{0}-bin-{1}"
SHA256 = {  # there is none for 32-bit ARM or Macs with an Intel processor
    "windows-x86_64": ("win-vulkan-x64.zip",
                       "77549767d85ad0fa04d8c5823394baad7b24ee032e2f444b065c65d51e125a07"),
    "linux-x86_64": ("ubuntu-vulkan-x64.tar.gz",
                     "cf3808175fe69d93f2b5283a9585638603cb61a7b4e6bb7e03fc2f8994ebddd5"),
    "linux-arm64": ("ubuntu-vulkan-arm64.tar.gz",
                    "fc115b1915440b027e787cbeb323afca71c79f461ac3e264f0df744b0c4f31be"),
    "macos-arm64": ("macos-arm64.tar.gz",
                    "615d610946ca893197d29d6fe4fced29db4a65aafc06c6883617902cdf8b066c"),
}
LIBRARY = re.compile(r"\.dll$|\.so(\.\d+)?$|\.\d+\.dylib$|-impl\.dylib$")


def wanted(name):
    if name.startswith("LICENSE") or name in ("llama-server", "llama-server.exe"):
        return True
    return bool(LIBRARY.search(name)) and ("-impl" not in name or "llama-server-impl" in name)


def files(system):
    """[(name, bytes)] for a system, or [] when llama.cpp has none for it."""
    if system not in SHA256:
        return []
    asset, digest = SHA256[system]
    path = ROOT / "build" / f"llama-{BUILD}-{asset}"
    if not path.is_file():
        path.parent.mkdir(exist_ok=True)
        print(f"Fetching {path.name} ...", flush=True)
        with urllib.request.urlopen(URL.format(BUILD, asset), timeout=60) as r:
            path.write_bytes(r.read())
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise SystemExit(f"{path} is not the expected file: delete it and try again")
    if asset.endswith(".zip"):
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            licence = (ROOT / "third_party/llama.cpp/LICENSE").read_bytes()  # not in this one
            return [("LICENSE", licence)] + [(n, z.read(n)) for n in sorted(z.namelist()) if wanted(n)]
    out = {}
    with tarfile.open(fileobj=io.BytesIO(data)) as tar:
        links = {m.name.split("/")[-1] for m in tar if m.issym()}
        for m in tar:
            name = m.name.split("/")[-1]
            # libx.so -> libx.so.1 -> libx.so.1.2.0: programs ask for the middle one
            middle = re.search(r"\.so\.\d+$|[a-z]\.\d+\.dylib$", name)
            if not wanted(name) or not (m.isfile() or m.issym()) or (name in links and not middle):
                continue
            out[name] = tar.extractfile(m).read()
    return sorted((n, b) for n, b in out.items() if not re.search(r"\.\d+\.\d+\.\d+\.dylib$", n))


def this_system():
    machine = platform.machine().lower()
    system = {"darwin": "macos", "windows": "windows", "linux": "linux"}.get(
        platform.system().lower().split("-")[0].replace("msys_nt", "windows"), "")
    return f"{system}-{ {'amd64': 'x86_64', 'aarch64': 'arm64'}.get(machine, machine)}"


def main():
    folder = Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "llm")
    system = sys.argv[2] if len(sys.argv) > 2 else this_system()
    got = files(system)
    if not got:
        sys.exit(f"llama.cpp has no program for {system}: use another provider (settings, O)")
    folder.mkdir(parents=True, exist_ok=True)
    for name, data in got:
        (folder / name).write_bytes(data)
        (folder / name).chmod(0o755)
    print(f"Installed in {folder}: {len(got)} files, "
          f"{sum(len(b) for _, b in got) / 1048576:.0f} MB")


if __name__ == "__main__":
    main()
