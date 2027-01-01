#!/usr/bin/env python3
"""DentBank -> dentbank.dbk: the passage index dentasm searches with no language model loaded.

  python tools/dentbank.py build [--src DIR]   (default ../knowledge/dentbank) -> dentbank.dbk + config.inc DBK_SHA256 (rebuild dentasm)
  python tools/dentbank.py search "query" [--k 5]      the same ranking in Python (the selftest compares the two)

Indexed: topic articles under the bank's specialty folders. Skipped: quarantined stubs (body says "Coverage status:
NOT COMPLETED"), index/catalog documents, root metadata, _build, schema and caches. A passage is one H2 section (long
ones split near 1500 characters at paragraph breaks); the article title is indexed with every passage.
Tokens: runs of ASCII letters/digits, lower-cased; '.' stays when it sits between a letter/digit and a digit (k04.5,
2.5); a trailing 's' is dropped from words longer than 4 letters that do not end in 'ss'; tokens over 32 bytes are
ignored. Stop words are not indexed, so the query side needs no list. Each posting carries its BM25 weight
(k1 1.2, b 0.75), so a search only adds floats.

dentbank.dbk (little-endian; sections 64-byte aligned; offsets from the file start):
  +0   u32 magic "DBK1", version 1, passages, terms, hash slots (power of 2), postings, articles, signed-off articles
  +40  u64 offsets: passages, slots, terms, postings, strings; u64 file bytes
  +88  build date (16 bytes), +104 source path (64 bytes)      +224 sha256 of bytes 256..EOF
  passage: u32 text off, len, title off, len, section off, len, path off; u16 path len; u8 review; u8 0
           (review: 0 unverified, 1 source-referenced, 2 source-linked, 3 clinician-signed-off)
  slot: u32 term index or 0xFFFFFFFF; slot = fnv1a32(term) & (slots - 1), linear probing
  term: u32 string off, len, first posting, postings        posting: u32 passage, f32 weight
"""
import argparse
import datetime
import hashlib
import math
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'dentbank.dbk')
K1, B = 1.2, 0.75
STUB = 'Coverage status: NOT COMPLETED'
SKIP_DIRS = {'_build', 'schema', '.laya_cache', '__pycache__', 'articles'}
REVIEW = {'clinician_signed_off': 3, 'ai_drafted_source_linked_pending_clinician_signoff': 2,
          'ai_drafted_source_referenced_pending_clinician_signoff': 1}
STOP = set('''a an the and or of to in on for with by is are was were be been being as at from that this it its into
than then these those which who whom whose when where while not no nor but if can may might should must will would
shall has have had do does did per via vs also such each other more most less very within without between over under
about after before during both either neither all any some only same so too our their there them they he she his her
we you your i e g eg ie etc us one two use used using see based include includes including'''.split())


def is_alnum(c):
    return 48 <= c <= 57 or 65 <= c <= 90 or 97 <= c <= 122


def tokens(text):
    b = text.encode('utf-8') if isinstance(text, str) else text
    out, i, n = [], 0, len(b)
    while i < n:
        if not is_alnum(b[i]):
            i += 1
            continue
        j = i
        while j < n and (is_alnum(b[j]) or (b[j] == 46 and j + 1 < n and 48 <= b[j + 1] <= 57)):
            j += 1
        w = b[i:j].lower()
        if len(w) > 4 and w.endswith(b's') and not w.endswith(b'ss'):
            w = w[:-1]
        if len(w) <= 32:
            out.append(w)
        i = j
    return out


def front(text):
    """(frontmatter dict of simple scalar keys, body)"""
    if not text.startswith('---'):
        return {}, text
    end = text.find('\n---', 3)
    if end < 0:
        return {}, text
    meta = {}
    for line in text[3:end].splitlines():
        m = re.match(r'^([A-Za-z_]+):\s*(.*)$', line)
        if m:
            meta[m.group(1)] = m.group(2).strip().strip('"\'')
    return meta, text[end + 4:].lstrip('\n')


def clean(s):
    out = []
    for line in s.splitlines():
        t = line.rstrip()
        if re.match(r'^\s*\|?\s*:?-{3,}', t) or t.strip() in ('> [!CAUTION]', '> [!WARNING]', '> [!NOTE]', '> [!IMPORTANT]'):
            continue
        t = re.sub(r'^#+\s*', '', t)
        t = re.sub(r'^>\s?', '', t)
        t = t.replace('**', '').replace('`', '')
        out.append(t)
    s = '\n'.join(out)
    return re.sub(r'\n{3,}', '\n\n', s).strip()


def passages(path, rel):
    text = open(path, encoding='utf-8', errors='replace').read()
    if STUB in text:
        return None
    meta, body = front(text)
    if meta.get('document_type', 'clinical_article') in ('index', 'catalog'):
        return None
    title = meta.get('title') or os.path.splitext(os.path.basename(path))[0].replace('_', ' ')
    review = REVIEW.get(meta.get('review_status', ''), 0)
    parts, cur, head = [], [], 'Overview'
    for line in body.splitlines():
        if line.startswith('## '):
            if cur:
                parts.append((head, '\n'.join(cur)))
            head, cur = line[3:].strip().replace('**', ''), []
        elif line.startswith('# ') and not cur:
            continue                                    # the H1 repeats the title
        else:
            cur.append(line)
    if cur:
        parts.append((head, '\n'.join(cur)))
    out = []
    for head, body in parts:
        body = clean(body)
        if len(body) < 40:
            continue
        while len(body) > 1800:                         # split near 1500 at a paragraph or line break
            cut = body.rfind('\n\n', 600, 1500)
            if cut < 0:
                cut = body.rfind('\n', 600, 1500)
            if cut < 0:
                cut = 1500
            out.append((title, head, rel, review, body[:cut].strip()))
            body = body[cut:].strip()
        out.append((title, head, rel, review, body))
    return out


def collect(src):
    arts, ps = [], []
    for dp, dns, fns in os.walk(src):
        dns[:] = sorted(d for d in dns if d not in SKIP_DIRS)
        if os.path.abspath(dp) == os.path.abspath(src):
            continue                                    # root metadata (README, audits, taxonomy)
        for fn in sorted(fns):
            if fn.endswith('.md'):
                rel = os.path.relpath(os.path.join(dp, fn), src).replace('\\', '/')
                got = passages(os.path.join(dp, fn), rel)
                if got:
                    arts.append((rel, got[0][3]))
                    ps.extend(got)
    return arts, ps


def fnv1a(b):
    h = 0x811C9DC5
    for c in b:
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h


def index(ps):
    """-> terms (sorted), {term: [(passage, weight)]}"""
    docs = [tokens(t + '\n' + h + '\n' + body) + tokens(t) for t, h, _, _, body in ps]   # title counted twice
    docs = [[w for w in d if w.decode() not in STOP] for d in docs]
    avg = sum(map(len, docs)) / len(docs)
    tf = {}
    for i, d in enumerate(docs):
        for w in d:
            tf.setdefault(w, {}).setdefault(i, 0)
            tf[w][i] += 1
    n = len(docs)
    post = {}
    for w, occ in tf.items():
        idf = math.log(1 + (n - len(occ) + 0.5) / (len(occ) + 0.5))
        post[w] = [(i, idf * f * (K1 + 1) / (f + K1 * (1 - B + B * len(docs[i]) / avg))) for i, f in sorted(occ.items())]
    return sorted(post), post


def build(src):
    arts, ps = collect(src)
    if not ps:
        sys.exit(f'no articles found under {src}')
    terms, post = index(ps)
    strings = bytearray()

    def s(x):
        b = x.encode('utf-8')
        off = len(strings)
        strings.extend(b)
        return off, len(b)

    precs = bytearray()
    for title, head, rel, review, body in ps:
        to, tl = s(body)
        ho, hl = s(title)
        so, sl = s(head)
        po, pl = s(rel)
        precs += struct.pack('<7IHBB', to, tl, ho, hl, so, sl, po, pl, review, 0)
    slots_n = 1 << math.ceil(math.log2(2 * len(terms) + 1))
    slots = [0xFFFFFFFF] * slots_n
    trecs, posts = bytearray(), bytearray()
    for ti, w in enumerate(terms):
        h = fnv1a(w) & (slots_n - 1)
        while slots[h] != 0xFFFFFFFF:
            h = (h + 1) & (slots_n - 1)
        slots[h] = ti
        wo, wl = len(strings), len(w)
        strings.extend(w)
        trecs += struct.pack('<4I', wo, wl, len(posts) // 8, len(post[w]))
        for i, wt in post[w]:
            posts += struct.pack('<If', i, wt)

    blob = bytearray(b'\0' * 256)
    offs = []
    for sec in (precs, struct.pack(f'<{slots_n}I', *slots), trecs, posts, bytes(strings)):
        while len(blob) % 64:
            blob.append(0)
        offs.append(len(blob))
        blob += sec
    signed = sum(1 for _, r in arts if r == 3)
    struct.pack_into('<8I', blob, 0, 0x314B4244, 1, len(ps), len(terms), slots_n, len(posts) // 8, len(arts), signed)
    struct.pack_into('<6Q', blob, 40, *offs, len(blob))
    blob[88:104] = datetime.date.today().isoformat().encode().ljust(16, b'\0')
    blob[104:168] = os.path.basename(os.path.abspath(src)).encode('utf-8')[:63].ljust(64, b'\0')
    digest = hashlib.sha256(bytes(blob[256:])).digest()
    blob[224:256] = digest
    open(OUT, 'wb').write(blob)
    cfg = os.path.join(ROOT, 'config.inc')
    c = open(cfg, encoding='utf-8').read()
    c, n = re.subn(r'^(%define\s+DBK_SHA256\s+)\S+', lambda m: m.group(1) + ','.join(f'0x{b:02x}' for b in digest),
                   c, flags=re.M)
    assert n == 1, 'config.inc lacks %define DBK_SHA256'
    open(cfg, 'w', encoding='utf-8', newline='\n').write(c)
    by = {}
    for _, r in arts:
        by[r] = by.get(r, 0) + 1
    print(f'dentbank.dbk: {len(arts)} articles, {len(ps)} passages, {len(terms)} terms, {len(posts) // 8} postings, '
          f'{len(blob) / 2**20:.1f} MiB; review status {dict(sorted(by.items()))} '
          f'(0 unverified, 1 source-referenced, 2 source-linked, 3 signed off); config.inc DBK_SHA256 '
          f'{digest.hex()[:16]}... (rebuild dentasm)')


def load(path=OUT):
    b = open(path, 'rb').read()
    np_, nt, ns, npo = struct.unpack_from('<4I', b, 8)
    po, so, to, qo, xo = struct.unpack_from('<5Q', b, 40)
    return b, np_, nt, ns, po, so, to, qo, xo


def search(query, k=5, path=OUT):
    """dentasm's ranking: sum of posting weights per passage over the query tokens (repeats count), best first,
    ties to the lower passage number -> [(passage, score)]"""
    b, np_, nt, ns, po, so, to, qo, xo = load(path)
    acc = [0.0] * np_
    for w in tokens(query):
        h = fnv1a(w) & (ns - 1)
        while True:
            ti = struct.unpack_from('<I', b, so + 4 * h)[0]
            if ti == 0xFFFFFFFF:
                break
            o, l, p0, pn = struct.unpack_from('<4I', b, to + 16 * ti)
            if b[xo + o:xo + o + l] == w:
                for j in range(pn):
                    i, wt = struct.unpack_from('<If', b, qo + 8 * (p0 + j))
                    acc[i] = float(struct.unpack('<f', struct.pack('<f', acc[i] + wt))[0])   # f32 like dentasm
                break
            h = (h + 1) & (ns - 1)
    top = sorted((i for i in range(np_) if acc[i] > 0), key=lambda i: (-acc[i], i))[:k]
    return [(i, acc[i]) for i in top]


def passage(i, path=OUT):
    b, np_, nt, ns, po, so, to, qo, xo = load(path)
    r = struct.unpack_from('<7IHBB', b, po + 32 * i)

    def get(o, n):
        return b[xo + o:xo + o + n].decode('utf-8')

    return {'title': get(r[2], r[3]), 'section': get(r[4], r[5]), 'path': get(r[6], r[7]), 'review': r[8],
            'text': get(r[0], r[1])}


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('build').add_argument('--src', default=os.path.join(ROOT, '..', 'knowledge', 'dentbank'))
    s = sub.add_parser('search')
    s.add_argument('query')
    s.add_argument('--k', type=int, default=5)
    a = ap.parse_args()
    if a.cmd == 'build':
        build(a.src)
    else:
        for i, sc in search(a.query, a.k):
            p = passage(i)
            print(f'{sc:7.3f}  {p["title"]} - {p["section"]}  ({p["path"]})')
