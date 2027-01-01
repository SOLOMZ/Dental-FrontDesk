#!/usr/bin/env python3
"""Build the DentBank knowledge index (SQLite) from markdown topic files.

Parses the deterministic YAML frontmatter of every knowledge/dentbank/**/*.md
file (hand-rolled subset parser - no PyYAML dependency) and emits
knowledge/knowledge.db with:

  topics(topic_id, slug, title, specialty, subspecialty, path,
         evidence_level, safety_level, status, review_status,
         is_stub, n_sources, sources)
  topic_codes(code, topic_id, kind)   -- kind in {icd10, cdt, mesh}

Quarantine/incomplete stubs are indexed but flagged (is_stub=1) so the
client can label them; lookups prefer exact > non-stub > sourced counts.

Usage: python tools/build_knowledge_index.py
       [--src knowledge/dentbank] [--db knowledge/knowledge.db]
"""
import argparse
import re
import sqlite3
import sys
from pathlib import Path

LIST_KEYS = {"icd10_codes", "cdt_codes", "mesh_terms", "canonical_sources",
             "sources", "keywords"}
# Exact quarantine-banner phrases only - loose markers like "not completed"
# false-positive on real articles ("has not completed a claim-by-claim
# source audit").
STUB_MARKERS = ("coverage status: not completed", "quarantined topic stub",
                "explicitly quarantined")
STUB_STATUS_WORDS = ("quarantine", "stub")


def parse_frontmatter(text):
    """Return (meta dict, body) for a '---' fenced YAML block, or ({}, text)."""
    if not text.startswith("---"):
        return {}, text
    lines = text.split("\n")
    end = None
    for i in range(1, len(lines)):
        if lines[i].strip() == "---":
            end = i
            break
    if end is None:
        return {}, text
    block, body = lines[1:end], "\n".join(lines[end + 1:])
    meta = {}
    key = None
    for raw in block:
        if not raw.strip():
            continue
        m = re.match(r"^([A-Za-z_][A-Za-z0-9_]*):\s*(.*)$", raw)
        if m:
            key = m.group(1)
            val = m.group(2).strip()
            # strip YAML anchors ("&id001") and inline empty lists
            val = re.sub(r"&\w+\s*$", "", val).strip()
            if val == "[]":
                meta[key] = []
            elif val.startswith("*"):  # alias reference - unresolved, skip
                meta[key] = []
            elif val:
                meta[key] = val.strip('"').strip("'")
            else:
                meta[key] = None  # multi-line list follows
        elif key in LIST_KEYS and raw.lstrip().startswith("- "):
            item = raw.lstrip()[2:].strip().strip('"').strip("'")
            if item and item not in ("null", "~"):
                if not isinstance(meta.get(key), list):
                    meta[key] = []  # key was 'None' (multi-line list follows)
                meta[key].append(item)
    return meta, body


def as_list(v):
    if isinstance(v, list):
        return [str(x) for x in v if x]
    if isinstance(v, str) and v:
        return [v]
    return []


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default="knowledge/dentbank")
    ap.add_argument("--db", default="knowledge/knowledge.db")
    args = ap.parse_args()

    src = Path(args.src)
    if not src.is_dir():
        print(f"[knowledge] source dir not found: {src}", file=sys.stderr)
        return 2

    db_path = Path(args.db)
    db_path.parent.mkdir(parents=True, exist_ok=True)
    if db_path.exists():
        db_path.unlink()

    con = sqlite3.connect(str(db_path))
    con.executescript("""
        PRAGMA journal_mode=DELETE; -- one file, readable from a read-only folder
        CREATE TABLE topics(
            topic_id INTEGER PRIMARY KEY,
            slug TEXT UNIQUE NOT NULL,
            doc_id TEXT NOT NULL DEFAULT '',
            title TEXT NOT NULL DEFAULT '',
            specialty TEXT NOT NULL DEFAULT '',
            subspecialty TEXT NOT NULL DEFAULT '',
            path TEXT NOT NULL DEFAULT '',
            evidence_level TEXT NOT NULL DEFAULT '',
            safety_level TEXT NOT NULL DEFAULT '',
            status TEXT NOT NULL DEFAULT '',
            review_status TEXT NOT NULL DEFAULT '',
            is_stub INTEGER NOT NULL DEFAULT 0,
            n_sources INTEGER NOT NULL DEFAULT 0,
            sources TEXT NOT NULL DEFAULT ''
        );
        CREATE TABLE topic_codes(
            code TEXT NOT NULL,
            topic_id INTEGER NOT NULL REFERENCES topics(topic_id),
            kind TEXT NOT NULL
        );
        CREATE INDEX idx_codes ON topic_codes(kind, code);
    """)

    n_files = n_stub = n_sourced = 0
    code_count = 0
    for md in sorted(src.rglob("*.md")):
        # skip build/backup trees and hidden dirs (duplicate copies)
        parts = {p.lower() for p in md.relative_to(src).parts[:-1]}
        if any(p.startswith("_") or p.startswith(".") for p in parts):
            continue
        try:
            text = md.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        meta, body = parse_frontmatter(text)
        n_files += 1

        review = str(meta.get("review_status", "") or "")
        status = str(meta.get("status", "") or "")
        rl, sl, head = review.lower(), status.lower(), body[:2000].lower()
        is_stub = int(any(m in head for m in STUB_MARKERS)
                      or any(w in rl or w in sl
                             for w in STUB_STATUS_WORDS))
        n_stub += is_stub
        sources = as_list(meta.get("canonical_sources"))
        # some topics use the shorter 'sources:' key (e.g. AAE consensus files)
        for s in as_list(meta.get("sources")):
            if s not in sources:
                sources.append(s)
        n_sourced += int(bool(sources) and not is_stub)

        cur = con.execute(
            "INSERT INTO topics(slug,doc_id,title,specialty,subspecialty,"
            "path,evidence_level,safety_level,status,review_status,is_stub,"
            "n_sources,sources) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)",
            (str(md.relative_to(src)).replace("\\", "/")[:256],
             str(meta.get("id", "") or "")[:120],
             str(meta.get("title", "") or "")[:160],
             str(meta.get("specialty", "") or "")[:96],
             str(meta.get("subspecialty", "") or "")[:96],
             str(md.relative_to(src))[:256],
             str(meta.get("evidence_level", "") or "")[:96],
             str(meta.get("clinical_safety_level", "") or "")[:96],
             status[:64], review[:96], is_stub, len(sources),
             "\n".join(sources)[:2048]))
        topic_id = cur.lastrowid

        for code in as_list(meta.get("icd10_codes")):
            con.execute("INSERT INTO topic_codes VALUES(?,?, 'icd10')",
                        (code[:16], topic_id))
            code_count += 1
        for code in as_list(meta.get("cdt_codes")):
            con.execute("INSERT INTO topic_codes VALUES(?,?, 'cdt')",
                        (code[:16], topic_id))
            code_count += 1
        for term in as_list(meta.get("mesh_terms")):
            con.execute("INSERT INTO topic_codes VALUES(?,?, 'mesh')",
                        (term[:96], topic_id))
            code_count += 1

    con.commit()
    icd = con.execute("SELECT COUNT(DISTINCT code) FROM topic_codes "
                      "WHERE kind='icd10'").fetchone()[0]
    con.close()
    print(f"[knowledge] indexed {n_files} topics "
          f"({n_stub} quarantined stubs, {n_sourced} with canonical sources)")
    print(f"[knowledge] {code_count} code rows, {icd} unique ICD-10 codes")
    print(f"[knowledge] wrote {db_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
