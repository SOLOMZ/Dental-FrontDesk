"""Every text the program translates has an Arabic one that takes the same
arguments. Run by make test: python tools/check_lang.py"""
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parent.parent
STR = r'"(?:[^"\\]|\\.)*"'
CONV = re.compile(r"%[-+0 #]*(\d+|\*)?(\.(?:\d+|\*))?(ll|l|z|h)?([a-z%])")


def join(text):
    return "".join(s[1:-1] for s in re.findall(STR, text))


def args(s):
    return [("*" * m[0].count("*"), m[3], m[4]) for m in CONV.finditer(s)]


bad = []
ar = {}
table = (root / "src/core/fd_lang_ar.h").read_text(encoding="utf-8")
for m in re.finditer(r"\{ ((?:%s\s*)+),\s*((?:%s\s*)+)\}," % (STR, STR), table):
    en, text = join(m[1]), join(m[2])
    if en in ar:
        bad.append("twice: " + en)
    if args(en) != args(text):
        bad.append("other arguments: " + en)
    ar[en] = text
for f in sorted((root / "src").rglob("*.c")):
    src = re.sub(r"/\*.*?\*/", " ", f.read_text(encoding="utf-8"), flags=re.S)
    for m in re.finditer(r"\b(?:T|N_|toast|menu_add|draw_text|draw_wrap|draw_centered)\(", src):
        depth, i, start = 1, m.end(), m.end()
        while depth:  # up to the bracket that closes it
            s = re.match(STR + r"|'(?:[^'\\]|\\.)*'", src[i:])
            depth += 0 if s else (src[i] == "(") - (src[i] == ")")
            i += s.end() if s else 1
        for lit in re.finditer(r"(?:%s\s*)+" % STR, src[start:i]):
            en = join(lit[0])
            words = src[m.start() : m.end()] in ("T(", "N_(") or " " in en.strip()
            if en in ar or not words or re.search("[\u0600-\u06ff]", en) or en == "◆ FrontDesk":
                continue
            if re.search("[A-Za-z]{%d}" % (2 if src[m.start()] in "TN" else 3), CONV.sub("", en)):
                bad.append("%s: no Arabic for: %s" % (f.name, en))
    for m in re.finditer(r"\{ (%s), '.', (%s), (%s) \}" % (STR, STR, STR), src):  # the fields of the forms
        bad += ["%s: no Arabic for: %s" % (f.name, t) for t in (m[2][1:-1], m[3][1:-1]) if t and t not in ar]
print("%d Arabic texts, %d problems" % (len(ar), len(bad)))
print("\n".join(sorted(set(bad))))
sys.exit(bool(bad))
