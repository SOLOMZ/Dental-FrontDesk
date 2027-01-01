#!/usr/bin/env python3
"""DentLM: dentasm's own language model, trained from scratch on dental-journal abstracts (no downloaded weights).
Offline tooling like train_export_dnet.py; dentasm itself runs the exported .dlm on its hand-written PTX engine.

  python tools/dentlm.py corpus [--n 60000]    PubMed "Dental journals" subset abstracts -> dentlm/corpus.jsonl
  python tools/dentlm.py tokenizer             byte-level BPE, 8192 tokens, trained on that corpus
  python tools/dentlm.py train [--minutes 25]  the model from random init -> dentlm/dentlm.pt (best held-out loss)
  python tools/dentlm.py eval                  held-out perplexity (fp32 and quantised) + MedMCQA dental as LM scoring
  python tools/dentlm.py export                -> dentlm_v1.dlm (int4 / int8: what dentasm runs) + config.inc binding,
                                               including the choice-scoring calibration (DLM_TEMP / QHAT / CALNOTE)

Documents are "title\\nabstract" only: no journal names, authors or years, so generations cannot pose as citations.
Quantisation: decoder Linears int4 in groups of 64 along the input (w = q * s + m, f16 s and m), embedding (= tied LM
head) int8 per row (w = q * s); norms f32.
"""
import argparse
import hashlib
import json
import math
import os
import re
import struct
import time
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIR = os.path.join(ROOT, 'dentlm')
OUT = os.path.join(ROOT, 'dentlm_v1.dlm')
CFG = dict(V=8192, d=512, L=8, h=8, kv=4, hd=64, ff=1536, ctx=512, eps=1e-5, theta=10000.0)
EOT = '<|endoftext|>'
# pre-tokenizer: a word or one digit or a run of other symbols, each with an optional leading blank; blank runs keep
# their last blank for the next word. ASCII classes only, so dentasm's assembly tokenizer reproduces it byte for byte.
PRE = r' ?[A-Za-z]+| ?[0-9]| ?[^\sA-Za-z0-9]+|\s+(?!\S)|\s+'
G = 64


def path(*p):
    return os.path.join(DIR, *p)


# ---------------------------------------------------------------------------------------------- corpus

EUTILS = 'https://eutils.ncbi.nlm.nih.gov/entrez/eutils/'


def eutils(name, **params):
    params['tool'] = 'dentasm-corpus'                       # NCBI asks for a tool name; nothing personal is sent
    data = urllib.parse.urlencode(params).encode()
    err = None
    for attempt in range(6):
        time.sleep(0.4)                                     # <= 3 requests / s without an API key
        try:
            with urllib.request.urlopen(EUTILS + name, data=data, timeout=180) as r:
                return r.read()
        except Exception as e:                              # noqa: BLE001 - transient network / 429: back off
            err = e
            time.sleep(5 * (attempt + 1))
    raise err


def article(a):
    c = a.find('MedlineCitation')
    art = c.find('Article') if c is not None else None
    if art is None or art.find('Abstract') is None or art.find('ArticleTitle') is None:
        return None

    def clean(s):
        return re.sub(r'\s+', ' ', s).strip()

    title = clean(''.join(art.find('ArticleTitle').itertext()))
    parts = []
    for t in art.find('Abstract').findall('AbstractText'):
        txt, lab = clean(''.join(t.itertext())), t.get('Label')
        if txt:
            parts.append(f'{lab.capitalize()}: {txt}' if lab and lab.upper() not in ('UNLABELLED', 'UNASSIGNED') else txt)
    abstract = ' '.join(parts)
    if len(abstract) < 300 or not title:
        return None
    return {'pmid': c.findtext('PMID'), 'title': title, 'abstract': abstract}


def dental_journals():
    """MEDLINE's currently indexed journals with the NLM Catalog broad subject "Dentistry" (MedlineTA abbreviations)"""
    cache = path('journals.json')
    if not os.path.exists(cache):
        ids = json.loads(eutils('esearch.fcgi', db='nlmcatalog', term='"Dentistry"[st] AND currentlyindexed[All]',
                                retmax=1000, retmode='json'))['esearchresult']['idlist']
        s = json.loads(eutils('esummary.fcgi', db='nlmcatalog', id=','.join(ids), retmode='json'))['result']
        json.dump(sorted({s[i]['medlineta'] for i in ids if s[i].get('medlineta')}), open(cache, 'w'), indent=0)
    return json.load(open(cache))


def corpus(n):
    os.makedirs(DIR, exist_ok=True)
    out = path('corpus.jsonl')
    have = set()
    if os.path.exists(out):
        have = {json.loads(l)['pmid'] for l in open(out, encoding='utf-8')}
    journals = dental_journals()
    print(f'{len(journals)} MEDLINE dental journals (NLM Catalog broad subject "Dentistry")')
    term = '(' + ' OR '.join(f'"{j}"[ta]' for j in journals) + ') AND english[la]'
    months = [(y, m) for y in range(2025, 2004, -1) for m in (2, 5, 8, 11)]   # spread over two decades
    with open(out, 'a', encoding='utf-8') as f:
        for y, m in months:
            if len(have) >= n:
                break
            j = json.loads(eutils('esearch.fcgi', db='pubmed', term=term, datetype='pdat', mindate=f'{y}/{m:02d}',
                                  maxdate=f'{y}/{m:02d}', retmax=10000, retmode='json'))
            ids = [i for i in j['esearchresult']['idlist'] if i not in have]
            for b in range(0, len(ids), 400):
                root = ET.fromstring(eutils('efetch.fcgi', db='pubmed', id=','.join(ids[b:b + 400]), retmode='xml'))
                for a in root.iter('PubmedArticle'):
                    rec = article(a)
                    if rec and rec['pmid'] not in have:
                        have.add(rec['pmid'])
                        f.write(json.dumps(rec, ensure_ascii=False) + '\n')
                f.flush()
                if len(have) >= n:
                    break
            print(f'  {y}-{m:02d}: {len(have)} abstracts', flush=True)
    print(f'corpus: {len(have)} dental-journal abstracts -> {out}')


def docs():
    return [json.loads(l) for l in open(path('corpus.jsonl'), encoding='utf-8')]


def held_out(rec):
    """1 in 50 abstracts (by PMID) is never trained on"""
    return int(rec['pmid']) % 50 == 0


def text(rec):
    return rec['title'] + '\n' + rec['abstract']


# ---------------------------------------------------------------------------------------------- tokenizer

def train_tokenizer():
    from tokenizers import Regex, Tokenizer, decoders, models, pre_tokenizers, trainers
    tok = Tokenizer(models.BPE())
    tok.pre_tokenizer = pre_tokenizers.Sequence([pre_tokenizers.Split(Regex(PRE), behavior='isolated'),
                                                 pre_tokenizers.ByteLevel(add_prefix_space=False, use_regex=False)])
    tok.decoder = decoders.ByteLevel()
    trainer = trainers.BpeTrainer(vocab_size=CFG['V'], special_tokens=[EOT], min_frequency=2,
                                  initial_alphabet=pre_tokenizers.ByteLevel.alphabet(), show_progress=False)
    tok.train_from_iterator((text(r) for r in docs() if not held_out(r)), trainer)
    tok.save(path('tokenizer.json'))
    sample = 'Chronic apical periodontitis (K04.5) of tooth 36: 12.5% of 0.750 mm lesions healed.'
    print(f'tokenizer: {tok.get_vocab_size()} tokens -> {path("tokenizer.json")}\n  {sample!r} -> '
          f'{len(tok.encode(sample).ids)} tokens: {tok.encode(sample).tokens}')


def tokenizer():
    from tokenizers import Tokenizer
    return Tokenizer.from_file(path('tokenizer.json'))


def token_stream(held):
    """every document as <|endoftext|> + tokens, concatenated (uint16)"""
    cache = path('val.npy' if held else 'train.npy')
    if os.path.exists(cache):
        return np.load(cache)
    tok, eot = tokenizer(), tokenizer().token_to_id(EOT)
    sel = [text(r) for r in docs() if held_out(r) == held]
    ids = []
    for i in range(0, len(sel), 2000):
        for e in tok.encode_batch(sel[i:i + 2000]):
            ids.append(eot)
            ids.extend(e.ids)
    a = np.array(ids, dtype=np.uint16)
    np.save(cache, a)
    return a


# ---------------------------------------------------------------------------------------------- model

def rope_tables(ctx, hd, theta):
    inv = theta ** (-torch.arange(0, hd, 2, dtype=torch.float64) / hd)
    ang = torch.arange(ctx, dtype=torch.float64)[:, None] * inv[None]
    return ang.cos().float(), ang.sin().float()             # [ctx, hd/2]


def rope(x, cos, sin):                                      # x [B, H, T, hd], rotate-half form (kernels_llm.ptx)
    a, b = x.chunk(2, -1)
    return torch.cat([a * cos - b * sin, b * cos + a * sin], -1)


class RMSNorm(nn.Module):
    def __init__(self, d, eps):
        super().__init__()
        self.weight, self.eps = nn.Parameter(torch.ones(d)), eps

    def forward(self, x):
        return x * torch.rsqrt(x.float().pow(2).mean(-1, keepdim=True) + self.eps).to(x.dtype) * self.weight


class Block(nn.Module):
    """the layer kernels_llm.ptx runs: fused [q; k; v] and [gate; up] projections, GQA, SwiGLU"""
    def __init__(self, c):
        super().__init__()
        d, h, kv, hd, ff = c['d'], c['h'], c['kv'], c['hd'], c['ff']
        self.c = c
        self.attn_norm, self.mlp_norm = RMSNorm(d, c['eps']), RMSNorm(d, c['eps'])
        self.wqkv = nn.Linear(d, (h + 2 * kv) * hd, bias=False)
        self.wo = nn.Linear(h * hd, d, bias=False)
        self.wgu = nn.Linear(d, 2 * ff, bias=False)
        self.wdown = nn.Linear(ff, d, bias=False)

    def forward(self, x, cos, sin):
        B, T, _ = x.shape
        h, kv, hd = self.c['h'], self.c['kv'], self.c['hd']
        q, k, v = self.wqkv(self.attn_norm(x)).split([h * hd, kv * hd, kv * hd], -1)
        q, k = rope(q.view(B, T, h, hd).transpose(1, 2), cos, sin), rope(k.view(B, T, kv, hd).transpose(1, 2), cos, sin)
        y = F.scaled_dot_product_attention(q, k, v.view(B, T, kv, hd).transpose(1, 2), is_causal=True, enable_gqa=True)
        x = x + self.wo(y.transpose(1, 2).reshape(B, T, h * hd))
        g, u = self.wgu(self.mlp_norm(x)).chunk(2, -1)
        return x + self.wdown(F.silu(g) * u)


class DentLM(nn.Module):
    def __init__(self, c=CFG):
        super().__init__()
        self.c = c
        self.emb = nn.Embedding(c['V'], c['d'])
        self.blocks = nn.ModuleList(Block(c) for _ in range(c['L']))
        self.norm = RMSNorm(c['d'], c['eps'])
        cos, sin = rope_tables(c['ctx'], c['hd'], c['theta'])
        self.register_buffer('cos', cos, persistent=False)
        self.register_buffer('sin', sin, persistent=False)
        for n, p in self.named_parameters():                    # GPT-2 style init, residual projections scaled
            if p.dim() == 2:
                nn.init.normal_(p, 0.0, 0.02 / (math.sqrt(2 * c['L']) if n.endswith(('wo.weight', 'wdown.weight')) else 1))

    def forward(self, ids):
        T = ids.shape[1]
        x = self.emb(ids)
        for b in self.blocks:
            x = b(x, self.cos[:T], self.sin[:T])
        return self.norm(x) @ self.emb.weight.t()           # tied LM head


def load(path_pt=None, device='cuda'):
    ck = torch.load(path_pt or path('dentlm.pt'), map_location='cpu', weights_only=True)
    m = DentLM(ck['cfg'])
    m.load_state_dict(ck['model'])
    return m.to(device).eval(), ck


@torch.no_grad()
def val_loss(model, val, n_seq=200, quant=False):
    ctx = model.c['ctx']
    starts = np.linspace(0, len(val) - ctx - 2, n_seq).astype(np.int64)
    x = torch.from_numpy(np.stack([val[s:s + ctx + 1].astype(np.int64) for s in starts])).cuda()
    tot = 0.0
    for i in range(0, n_seq, 20):
        with torch.autocast('cuda', torch.bfloat16, enabled=not quant):
            lg = model(x[i:i + 20, :-1])
        tot += F.cross_entropy(lg.float().flatten(0, 1), x[i:i + 20, 1:].flatten(), reduction='sum').item()
    return tot / (n_seq * ctx)


def train(minutes, batch, lr):
    torch.manual_seed(0)
    tr, va = token_stream(False), token_stream(True)
    print(f'train {len(tr) / 1e6:.1f}M tokens, held out {len(va) / 1e6:.2f}M')
    model = DentLM().cuda()
    nparam = sum(p.numel() for p in model.parameters())
    print(f'DentLM {nparam / 1e6:.1f}M parameters {CFG}')
    decay = [p for p in model.parameters() if p.dim() == 2]
    other = [p for p in model.parameters() if p.dim() < 2]
    opt = torch.optim.AdamW([{'params': decay, 'weight_decay': 0.1}, {'params': other, 'weight_decay': 0.0}],
                            lr=lr, betas=(0.9, 0.95), fused=True)
    ctx, rng, t0, step, best = CFG['ctx'], np.random.default_rng(0), time.time(), 0, float('inf')
    budget, warm = minutes * 60, 200
    est_steps = None
    while True:
        el = time.time() - t0
        if el > budget:
            break
        if step == 50:                                       # steps the time budget allows, for the cosine schedule
            est_steps = int(budget / (el / 50))
        frac = step / est_steps if est_steps else 0.0
        cur = lr * min(1.0, (step + 1) / warm) * (0.1 + 0.9 * 0.5 * (1 + math.cos(math.pi * min(1.0, frac))))
        for g in opt.param_groups:
            g['lr'] = cur
        s = rng.integers(0, len(tr) - ctx - 1, batch)
        x = torch.from_numpy(np.stack([tr[i:i + ctx + 1].astype(np.int64) for i in s])).cuda(non_blocking=True)
        with torch.autocast('cuda', torch.bfloat16):
            loss = F.cross_entropy(model(x[:, :-1]).float().flatten(0, 1), x[:, 1:].flatten())
        opt.zero_grad(set_to_none=True)
        loss.backward()
        torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
        opt.step()
        step += 1
        if step % 100 == 0:
            print(f'  step {step}  loss {loss.item():.3f}  lr {cur:.2e}  '
                  f'{step * batch * ctx / (time.time() - t0) / 1e3:.0f}k tok/s  {(time.time() - t0) / 60:.1f} min', flush=True)
        if step % 1000 == 0 or time.time() - t0 > budget:
            model.eval()
            vl = val_loss(model, va)
            model.train()
            print(f'  held-out loss {vl:.3f}  perplexity {math.exp(vl):.1f}', flush=True)
            if vl < best:
                best = vl
                torch.save({'cfg': CFG, 'model': model.state_dict(), 'step': step, 'val_loss': vl,
                            'tokens_seen': step * batch * ctx}, path('dentlm.pt'))
    print(f'trained {step} steps ({step * batch * ctx / 1e6:.0f}M tokens) in {(time.time() - t0) / 60:.1f} min; '
          f'best held-out perplexity {math.exp(best):.1f} -> {path("dentlm.pt")}')


# ---------------------------------------------------------------------------------------------- quantisation

def q4(w):
    """[out, in] -> packed uint8 [out, in/2] (low nibble = even column), fp16 scale and min [out, in/G]"""
    o, i = w.shape
    wg = w.float().view(o, i // G, G)
    mn = wg.amin(-1).half().float()
    s = ((wg.amax(-1) - mn) / 15).clamp_min(1e-8).half().float()
    q = ((wg - mn[..., None]) / s[..., None]).round().clamp(0, 15).to(torch.uint8).view(o, i)
    return q[:, 0::2] | (q[:, 1::2] << 4), s.half(), mn.half()


def dq4(p, s, mn):
    o = p.shape[0]
    q = torch.stack([p & 15, p >> 4], -1).view(o, -1, G).float()
    return (q * s.float()[..., None] + mn.float()[..., None]).view(o, -1)


def q8(w):
    """[rows, cols] -> int8 [rows, cols], fp16 scale per row"""
    s = (w.float().abs().amax(1) / 127).clamp_min(1e-8).half().float()
    return (w.float() / s[:, None]).round().clamp(-127, 127).to(torch.int8), s.half()


def quantised(model):
    """the model with exactly the weights dentasm runs (int4 linears, int8 embedding / head), dequantised"""
    import copy
    m = copy.deepcopy(model)
    with torch.no_grad():
        for mod in m.modules():
            if isinstance(mod, nn.Linear):
                mod.weight.copy_(dq4(*q4(mod.weight)))
        q, s = q8(m.emb.weight)
        m.emb.weight.copy_(q.float() * s.float()[:, None])
    return m


# ---------------------------------------------------------------------------------------------- evaluation

@torch.no_grad()
def evaluate(n_mcq):
    model, ck = load()
    va = token_stream(True)
    vl, ql = val_loss(model, va, quant=True), val_loss(quantised(model), va, quant=True)
    print(f'DentLM: {sum(p.numel() for p in model.parameters()) / 1e6:.1f}M params, {ck["tokens_seen"] / 1e6:.0f}M tokens seen')
    print(f'  held-out dental abstracts: perplexity {math.exp(vl):.1f} fp32, {math.exp(ql):.1f} as dentasm runs it '
          f'(int4/int8)')
    cache = os.path.join(os.environ.get('TEMP', '/tmp'), 'dentasm_medmcqa_dental_val.json')
    if not os.path.exists(cache):
        print('  (MedMCQA dental probe skipped: no cached questions)')
        return
    tok, qs = tokenizer(), json.load(open(cache))[:n_mcq]
    right = 0
    for q in qs:                                            # option with the best mean log-likelihood after the question
        ctx_ids = [tok.token_to_id(EOT)] + tok.encode(f"{q['question']}\nAnswer:").ids
        scores = []
        for opt in (q['opa'], q['opb'], q['opc'], q['opd']):
            o = tok.encode(' ' + opt).ids
            ids = torch.tensor([ctx_ids + o], device='cuda')[:, -model.c['ctx']:]
            lp = F.log_softmax(model(ids[:, :-1]).float(), -1)[0, -len(o):].gather(-1, ids[0, -len(o):, None])
            scores.append(lp.mean().item())
        right += int(np.argmax(scores)) == int(q['cop'])
    print(f'  MedMCQA dental (validation, {len(qs)} questions) scored as a language model: {right}/{len(qs)} = '
          f'{100 * right / len(qs):.1f}% (chance 25%) - a knowledge probe, not a claim of clinical accuracy')


# ---------------------------------------------------------------------------------------------- choice calibration

@torch.no_grad()
def choice_scores(model, tok, question, options):
    """dentasm's /choose and -c: mean log-likelihood of ' option' after <|endoftext|> + 'question\nAnswer:'"""
    ctx = [tok.token_to_id(EOT)] + tok.encode(question + '\nAnswer:').ids
    out = []
    for o in options:
        oi = tok.encode(' ' + o).ids
        ids = torch.tensor([ctx + oi], device='cuda')
        lp = F.log_softmax(model(ids[:, :-1]).float(), -1)[0, -len(oi):].gather(-1, ids[0, -len(oi):, None])
        out.append(lp.mean().item())
    return np.array(out)


def calibrate(model, tok, n=600, alpha=0.10):
    """Held-out title matching (4 options, the abstract as the question), scored exactly as dentasm scores choices.
    Temperature (NLL) and the conformal threshold (score 1 - p_true, coverage 1 - alpha) are fit on the first half
    and reported on the second: a proxy task, so this calibrates the method, not clinical answers."""
    rng = np.random.default_rng(0)
    held = [r for r in docs() if held_out(r) and 20 <= len(r['title']) <= 200 and len(r['abstract']) >= 300]
    held = [held[i] for i in rng.permutation(len(held))]
    items = []
    for i, r in enumerate(held):
        if len(items) == n:
            break
        others = [held[j]['title'] for j in rng.choice(len(held), 4, replace=False) if j != i][:3]
        opts = [r['title']] + others
        if any(len(tok.encode(' ' + o).ids) > 48 for o in opts):
            continue
        order = rng.permutation(4)
        sc = choice_scores(model, tok, 'Which title belongs to this abstract? ' + r['abstract'][:700],
                           [opts[k] for k in order])
        items.append((sc, int(np.where(order == 0)[0][0])))
    fit, test = items[:n // 2], items[n // 2:]

    def probs(sc, t):
        z = sc / t
        e = np.exp(z - z.max())
        return e / e.sum()

    grid = np.exp(np.linspace(np.log(0.005), np.log(10), 600))
    t = grid[np.argmin([-sum(np.log(probs(sc, g)[y] + 1e-12) for sc, y in fit) for g in grid])]
    s_fit = np.sort([1 - probs(sc, t)[y] for sc, y in fit])
    k = min(len(s_fit), math.ceil((len(s_fit) + 1) * (1 - alpha)))
    qhat = float(s_fit[k - 1])
    ps = [probs(sc, t) for sc, _ in test]
    ys = [y for _, y in test]
    acc = np.mean([p.argmax() == y for p, y in zip(ps, ys)])
    cover = np.mean([p[y] >= 1 - qhat for p, y in zip(ps, ys)])
    size = np.mean([(p >= 1 - qhat).sum() for p in ps])
    conf, hit = np.array([p.max() for p in ps]), np.array([p.argmax() == y for p, y in zip(ps, ys)])
    bins = np.minimum((conf * 10).astype(int), 9)
    ece = sum(abs(conf[bins == b].mean() - hit[bins == b].mean()) * (bins == b).mean() for b in range(10) if (bins == b).any())
    note = (f'calibrated on {len(fit)} held-out title-matching questions, tested on {len(test)}: accuracy '
            f'{100 * acc:.1f}% (chance 25%), {100 * (1 - alpha):.0f}% set coverage {100 * cover:.1f}%, mean set size '
            f'{size:.2f}, ECE {ece:.3f}')
    print(f'choice calibration: T {t:.4f}, qhat {qhat:.4f}; {note}')
    return t, qhat, note


# ---------------------------------------------------------------------------------------------- .dlm export
#
# dentlm_v1.dlm (little-endian; sections 64-byte aligned; offsets from the file start, so the whole file is uploaded
# to VRAM and a tensor's device address is arena + offset):
#   +0   u32 magic "DLM1", version 1, layers, hidden, heads, kv_heads, head_dim, inter, vocab, ctx, f32 eps,
#        u32 eot id, n_merges, merge_slots (power of 2), parameters, training abstracts
#   +64  u64 offsets: tensor table, rope, vocab offsets, vocab bytes, byte->id table, merges; u64 file bytes
#   +224 sha256 of bytes 256..EOF
#   tensor table: per layer 13 u64 [attn_norm, wqkv, wqkv_scales, 0 (no bias), 0 (no q_norm), 0 (no k_norm), wo,
#        wo_scales, mlp_norm, wgu, wgu_scales, wdown, wdown_scales], then final_norm, embed q8, embed scales, head q8,
#        head scales (the embedding's: tied). An int4 tensor's minimums follow its scales.
#   rope: f32 cos [ctx][hd/2], then sin; vocab: u32 offset [V + 1] into the token byte strings; byte->id: u32 [256];
#   merges: merge_slots x {u32 left, u32 right, u32 rank, u32 merged}, left = 0xFFFFFFFF marks an empty slot,
#        slot = hash(left, right) & (slots - 1), linear probing; hash = (left * 0x9E3779B1) ^ (right * 0x85EBCA77)

MAGIC = 0x314D4C44


def merge_hash(a, b):
    return ((a * 0x9E3779B1) ^ (b * 0x85EBCA77)) & 0xFFFFFFFF


def byte_level_maps():
    bs = list(range(33, 127)) + list(range(161, 173)) + list(range(174, 256))
    cs, n = bs[:], 0
    for b in range(256):
        if b not in bs:
            bs.append(b)
            cs.append(256 + n)
            n += 1
    return {chr(c): b for b, c in zip(bs, cs)}


@torch.no_grad()
def export():
    model, ck = load(device='cpu')
    c = ck['cfg']
    tj = json.load(open(path('tokenizer.json'), encoding='utf-8'))
    u2b = byte_level_maps()
    vocab = tj['model']['vocab']
    V = c['V']
    assert len(vocab) == V, (len(vocab), V)
    tok_bytes = [b''] * V
    for s, i in vocab.items():
        tok_bytes[i] = s.encode() if s == EOT else bytes(u2b[ch] for ch in s)
    byte_id = [vocab[next(k for k, v in u2b.items() if v == b)] for b in range(256)]
    merges = [m.split(' ') if isinstance(m, str) else m for m in tj['model']['merges']]
    slots = 1 << math.ceil(math.log2(2 * len(merges) + 1))
    table = np.full((slots, 4), 0xFFFFFFFF, dtype=np.uint32)
    for rank, (a, b) in enumerate(merges):
        la, rb = vocab[a], vocab[b]
        h = merge_hash(la, rb) & (slots - 1)
        while table[h, 0] != 0xFFFFFFFF:
            h = (h + 1) & (slots - 1)
        table[h] = (la, rb, rank, vocab[a + b])

    blob, tensors = bytearray(b'\0' * 256), []

    def put(b):
        while len(blob) % 64:
            blob.append(0)
        off = len(blob)
        blob.extend(b)
        return off

    def q4put(w):
        p, s, m = q4(w)
        off = put(p.contiguous().numpy().tobytes())
        soff = put(s.contiguous().numpy().tobytes() + m.contiguous().numpy().tobytes())
        return off, soff

    table_off = put(b'\0' * 8 * (13 * c['L'] + 5))
    for b in model.blocks:
        an = put(b.attn_norm.weight.float().numpy().tobytes())
        qkv, qkv_s = q4put(b.wqkv.weight)
        wo, wo_s = q4put(b.wo.weight)
        mn = put(b.mlp_norm.weight.float().numpy().tobytes())
        gu, gu_s = q4put(b.wgu.weight)
        dn, dn_s = q4put(b.wdown.weight)
        tensors += [an, qkv, qkv_s, 0, 0, 0, wo, wo_s, mn, gu, gu_s, dn, dn_s]
    fn = put(model.norm.weight.float().numpy().tobytes())
    eq, es = q8(model.emb.weight)
    e_off, es_off = put(eq.numpy().tobytes()), put(es.numpy().tobytes())
    tensors += [fn, e_off, es_off, e_off, es_off]
    struct.pack_into(f'<{len(tensors)}Q', blob, table_off, *tensors)
    cos, sin = rope_tables(c['ctx'], c['hd'], c['theta'])
    rope_off = put(cos.numpy().tobytes() + sin.numpy().tobytes())
    offs, o = [], 0
    for t in tok_bytes:
        offs.append(o)
        o += len(t)
    offs.append(o)
    voff = put(np.array(offs, dtype=np.uint32).tobytes())
    vbytes = put(b''.join(tok_bytes))
    bid = put(np.array(byte_id, dtype=np.uint32).tobytes())
    moff = put(table.tobytes())
    while len(blob) % 64:
        blob.append(0)
    struct.pack_into('<10If3I', blob, 0, MAGIC, 1, c['L'], c['d'], c['h'], c['kv'], c['hd'], c['ff'], V, c['ctx'],
                     c['eps'], vocab[EOT], len(merges), slots)
    struct.pack_into('<2I', blob, 56, sum(p.numel() for p in model.parameters()),
                     sum(1 for r in docs() if not held_out(r)))
    struct.pack_into('<7Q', blob, 64, table_off, rope_off, voff, vbytes, bid, moff, len(blob))
    digest = hashlib.sha256(blob[256:]).digest()
    blob[224:256] = digest
    with open(OUT, 'wb') as f:
        f.write(blob)
    s = open(os.path.join(ROOT, 'config.inc'), encoding='utf-8').read()
    qm = quantised(model).cuda().eval()                 # calibrate the weights dentasm runs
    t, qhat, note = calibrate(qm, tokenizer())
    del qm
    s = open(os.path.join(ROOT, 'config.inc'), encoding='utf-8').read()
    for name, val in (('DLM_TEMP', f'{t:.6f}'), ('DLM_QHAT', f'{qhat:.6f}'), ('DLM_CALNOTE', f'"{note}"')):
        s, n = re.subn(rf'^(%define\s+{name}\s+).*$', lambda m: m.group(1) + val, s, flags=re.M)
        assert n == 1, f'config.inc lacks %define {name}'
    s, hits = re.subn(r'^(%define\s+DLM_SHA256\s+)\S+', lambda m: m.group(1) + ','.join(f'0x{b:02x}' for b in digest),
                      s, count=1, flags=re.M)
    assert hits == 1, 'config.inc lacks %define DLM_SHA256'
    with open(os.path.join(ROOT, 'config.inc'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(s)
    print(f'exported {OUT}: {len(blob) / 2**20:.1f} MiB, {len(merges)} merges in {slots} slots; config.inc DLM_SHA256 '
          f'{digest.hex()[:16]}... (rebuild dentasm)')


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('corpus').add_argument('--n', type=int, default=60000)
    sub.add_parser('tokenizer')
    t = sub.add_parser('train')
    t.add_argument('--minutes', type=float, default=25)
    t.add_argument('--batch', type=int, default=24)
    t.add_argument('--lr', type=float, default=1.5e-3)
    sub.add_parser('eval').add_argument('--mcq', type=int, default=600)
    sub.add_parser('export')
    a = ap.parse_args()
    {'corpus': lambda: corpus(a.n), 'tokenizer': train_tokenizer, 'train': lambda: train(a.minutes, a.batch, a.lr),
     'eval': lambda: evaluate(a.mcq), 'export': export}[a.cmd]()
