"""Every file and name in the map for small models (AGENTS.md) is really there, every link in the
documentation leads somewhere, and docs/reference.md has every option and variable of the programs.
Run by make test: python tools/check_map.py"""
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parent.parent
rows = re.findall(r"^\| [^|]+ \| `([^`]+)` \| ([^|]+) \|$", (root / "AGENTS.md").read_text(encoding="utf-8"), re.M)
bad = []
for path, names in rows:
    text = (root / path).read_text(encoding="utf-8") if (root / path).is_file() else ""
    bad += [f"{path}: {n}" for n in re.findall(r"`([^`]+)`", names) if not re.search(r"(?<!\w)" + re.escape(n), text)]


def anchors(path):
    """The names that GitHub gives to the headings of a page."""
    heads = re.findall(r"^#+ (.+)$", re.sub(r"```.*?```", "", path.read_text(encoding="utf-8"), flags=re.S), re.M)
    return {re.sub(r"[^\w\- ]", "", re.sub(r"\[([^]]*)\]\([^)]*\)", r"\1", h).lower()).strip().replace(" ", "-") for h in heads}


links = 0
for page in [*root.glob("*.md"), *(root / "docs").glob("*.md"), root / "cloudflare/README.md"]:
    text = re.sub(r"```.*?```|`[^`\n]*`", "", page.read_text(encoding="utf-8"), flags=re.S)
    for to in re.findall(r"\]\((?!https?:)([^)\s]*)\)", text):
        links += 1
        file, _, name = to.partition("#")
        at = (page.parent / file).resolve() if file else page
        if not at.exists() or name and name not in anchors(at):
            bad.append(f"{page.name}: {to} leads nowhere")

ref = (root / "docs/reference.md").read_text(encoding="utf-8")
code = {p: p.read_text(encoding="utf-8") for p in [*(root / "src").rglob("*.c"), *(root / "tools").glob("*.py")]}
told = {n for t in code.values() for n in re.findall(r"""(?:getenv\(|environ(?:\.get\(|\[))["']([A-Z_]+)""", t)}
for name in ("tui/fd_tui.c", "client/fd_chat_app.c", "net/fd_host.c", "net/fd_server.c", "app/fd_seed.c"):
    told |= set(re.findall(r"(?:strcmp\(\w+(?:\[\w+\])?, |\{ )\"(--[a-z-]+)\"(?:, &|\))", code[root / "src" / name]))
bad += [f"docs/reference.md does not have {n}" for n in sorted(told - {"--help", "--child", "MSYS"}) if f"`{n}" not in ref]
print(f"{len(rows)} rows of the map, {links} links, {len(told)} options and variables, {len(bad)} problems", *bad, sep="\n")
sys.exit(bool(bad) or len(rows) < 30 or links < 100 or len(told) < 50)
