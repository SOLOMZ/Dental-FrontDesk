#!/usr/bin/env python3
"""Trains DentNet-Micro-v1 on the panoramic films of DENTEX and writes the weights that ship.

  python tools/train_dentex.py DIR            fetch the films into DIR (0.4 GB), train, export
  python tools/train_dentex.py DIR --measure  only measure the exported weights on the held-out films

DENTEX (Hamamci et al., 2023, arXiv 2305.19112; zenodo.org/records/7812323, CC BY 4.0; the authors'
page on Hugging Face says CC BY-NC-SA 4.0) marks four things on whole-jaw films: impacted teeth, caries, deep
caries, periapical lesions. The network learns these four and nothing else, on adults' films from few
machines. Needs torch, torchvision, opencv-python and, to fetch, pyarrow. About an hour on a small GPU.

  1. coarse net: where teeth with a finding are, on the whole film at 256 x 256; which pictures are no
     whole-jaw film at all (pieces of films, films upside down, photos, text, noise: refused)
  2. fine net: which tooth, and which finding if any, on 224 x 224 windows; its "nothing here" examples are
     healthy teeth and the places where the coarse net is wrong
  3. the thresholds built into the engines (0.35, 0.50) are met by shifting the outputs, on validation films
"""
import argparse
import hashlib
import io
import json
import os
import sys
import time
import urllib.request

import cv2
import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F
from torchvision.ops import box_iou, complete_box_iou_loss, sigmoid_focal_loss

import train_export_dnet as dn

BASE = 'https://huggingface.co/datasets/tirandazdylan/dentex-panoramic/resolve/main/'
FILES = {
    'diagnosis/test-00000-of-00001': '6baf1a2c74bc052df2b4acb2965c772fb8315037887e968b2c53182f242caf83',
    'diagnosis/train-00000-of-00001': 'be89066026604e4c70df1781768db9c333cdc641fe14e29e620a3d0534870247',
    'diagnosis/validation-00000-of-00001': '5d65132ba147b35962bc90f14b24579892d4b4ce02eec0259b6e3f4f85433bdc',
    'enumeration/test-00000-of-00001': '77b4defccacb05cfaa56ea576ab4568e81906da6acc22bb21dffb95f4398f52b',
    'enumeration/train-00000-of-00001': '9b982533fc4bd6b5670230990c74ff780a1ae1a2b5f6af0c705f15c0e03cf68f',
    'enumeration/validation-00000-of-00001': '3f2d1bb1cda79972cb0e0141d64b6566ca40a70ffa6a9a3b99a90c26b145ade7'}
CODES = ['K01.1', 'K02.52', 'K04.5', 'K02.53']          # impacted, caries, periapical lesion, deep caries
HEAD = [dn.PATHO.index(c) for c in CODES]
PATCH, FINE, GRID, MAX_ROI = 288, dn.FINE_RES, dn.GRID, int(dn.CFG['MAX_ROI'])
DEV = 'cuda' if torch.cuda.is_available() else 'cpu'


def fetch(folder):
    import pyarrow.parquet as pq
    films = {}
    for name, sha in FILES.items():
        kind, split = name.split('/')[0], name.split('/')[1].split('-')[0]
        buf, h = io.BytesIO(), hashlib.sha256()
        with urllib.request.urlopen(BASE + name + '.parquet', timeout=60) as r:
            while part := r.read(1 << 20):
                buf.write(part)
                h.update(part)
        assert h.hexdigest() == sha, name + ' is not the file it was'
        for batch in pq.ParquetFile(buf).iter_batches(16):
            for row in batch.to_pylist():
                f = films.setdefault(row['film_id'], {'split': split, 'size': [row['width'], row['height']]})
                assert f['split'] == split
                f[kind] = row['objects']
                f['file'] = hashlib.md5(str(row['film_id']).encode()).hexdigest()[:16] + '.webp'
                path = os.path.join(folder, f['file'])
                if not os.path.exists(path):
                    g = cv2.imdecode(np.frombuffer(row['image']['bytes'], np.uint8), cv2.IMREAD_GRAYSCALE)
                    with open(path, 'wb') as out:
                        out.write(cv2.imencode('.webp', g, [cv2.IMWRITE_WEBP_QUALITY, 90])[1].tobytes())
        print(name, len(films), flush=True)
    with open(os.path.join(folder, 'films.json'), 'w') as f:
        json.dump(films, f)


def load(folder):
    """-> films in a fixed order; teeth: [cx, cy, w, h (pixels), index in FDI, findings (4) or None if unknown]"""
    with open(os.path.join(folder, 'films.json')) as f:
        films = [v for _, v in sorted(json.load(f).items())]
    for f in films:
        teeth = {}
        for kind in ('diagnosis', 'enumeration'):
            o = f.get(kind)
            for k in range(len(o['bbox']) if o else 0):
                x, y, w, h = o['bbox'][k]
                fdi = dn.FDI.index(o['quadrant'][k] * 10 + o['tooth'][k])
                hit = None if kind == 'diagnosis' else next(
                    (t for t in teeth.values() if t[4] == fdi or (abs(t[0] - x - w / 2) < w / 4 and abs(t[1] - y - h / 2) < h / 4)), None)
                if hit is None:
                    t = teeth.setdefault((fdi, len(teeth) if kind == 'enumeration' else 0),
                                         [x + w / 2, y + h / 2, w, h, fdi, np.zeros(4, np.float32) if 'diagnosis' in f else None])
                    if kind == 'diagnosis':
                        t[5][o['diagnosis'][k]] = 1
        f['teeth'] = list(teeth.values())
    return films


def read(folder, f):
    return cv2.imread(os.path.join(folder, f['file']), cv2.IMREAD_GRAYSCALE)


# ----------------------------------------------------------------------------- 1. the whole film

def small(img):
    """What downsample256 makes of 8-bit gray, as 8 bits."""
    return (dn.downsample(img.astype(np.uint16) * 257) >> 8).astype(np.uint8)


def no_film(img, rng):
    """Something that is not a whole-jaw film the right way up."""
    h, w = img.shape
    k = rng.integers(9)
    if k <= 3:                                                   # a piece, the size of a small film
        s = rng.uniform(0.12, 0.42)
        a, b = int(w * s), int(w * s * rng.uniform(0.7, 1.4))
        b = min(b, h - 2)
        x, y = rng.integers(0, w - a), rng.integers(0, h - b)
        return small(np.ascontiguousarray(np.rot90(img[y:y + b, x:x + a], rng.integers(4))))
    if k == 4:
        return small(np.ascontiguousarray(np.rot90(img, rng.integers(1, 4))))
    if k == 5:                                                   # negative, or nearly black or white
        return small(255 - img if rng.random() < 0.6 else (img * 0.06 + rng.choice([0, 235])).astype(np.uint8))
    if k == 6:                                                   # text, lines and boxes
        p = np.full((900, 900), rng.integers(200, 256), np.uint8)
        for y in range(40, 880, rng.integers(22, 70)):
            cv2.putText(p, ''.join(chr(rng.integers(33, 123)) for _ in range(rng.integers(5, 60))), (rng.integers(10, 200), y),
                        cv2.FONT_HERSHEY_SIMPLEX, rng.uniform(0.4, 1.2), int(rng.integers(0, 90)), 1 + int(rng.integers(3)))
        return small(p if rng.random() < 0.7 else 255 - p)
    n = rng.normal(0, 1, (int(rng.integers(3, 60)),) * 2).astype(np.float32)      # clouds and noise
    n = cv2.resize(n, (300, 300), interpolation=cv2.INTER_CUBIC) + rng.normal(0, rng.uniform(0, 0.5), (300, 300))
    return small(np.uint8(np.clip(n * rng.uniform(15, 70) + rng.uniform(40, 200), 0, 255)))


def coarse_set(folder, films, rng, variants):
    """Pictures [n, 256, 256], and for each its teeth in parts of the picture; None = no film."""
    pics, teeth = [], []
    for f in films:
        img = read(folder, f)
        h, w = img.shape
        for v in range(variants):
            s = rng.uniform(0.8, 1.0, 2) if v else np.ones(2)
            a, b = int(w * s[0]), int(h * s[1])
            x, y = int(rng.uniform(0, w - a + 0.99)), int(rng.uniform(0, h - b + 0.99))
            pics.append(small(img[y:y + b, x:x + a]))
            t = [[(c[0] - x) / a, (c[1] - y) / b, c[2] / a, c[3] / b, c[4], -1 if c[5] is None else float(c[5].any())] for c in f['teeth']]
            teeth.append(np.array([c for c in t if 0 < c[0] < 1 and 0 < c[1] < 1], np.float32).reshape(-1, 6))
        if variants > 1:
            for _ in range(3):
                pics.append(no_film(img, rng))
                teeth.append(None)
    return np.stack(pics), teeth


MIRROR = torch.tensor([dn.FDI.index({1: 2, 2: 1, 3: 4, 4: 3, 5: 6, 6: 5, 7: 8, 8: 7}[c // 10] * 10 + c % 10) for c in dn.FDI])


def shade(x, noise=0.05):
    """Another machine, another exposure. x: [n, 1, r, r] in 0..1"""
    n = len(x)
    r = lambda lo, hi: torch.empty(n, 1, 1, 1, device=x.device).uniform_(lo, hi)
    x = x.clamp(0, 1) ** torch.exp(r(-0.4, 0.4))
    x = (x - 0.5) * r(0.75, 1.25) + 0.5 + r(-0.1, 0.1)
    return (x + torch.randn_like(x) * r(0, noise)).clamp(0, 1)


def train_coarse(folder, films, rng, epochs):
    use = [f for f in films if f['split'] == 'train']
    pics, teeth = coarse_set(folder, use, rng, 8)
    net, aux = dn.DentNetCoarse().to(DEV), nn.Conv2d(128, 33, 1).to(DEV)     # aux: which tooth is where; not exported
    ema = torch.optim.swa_utils.AveragedModel(net, multi_avg_fn=torch.optim.swa_utils.get_ema_multi_avg_fn(0.998), use_buffers=True)
    good, bad = [i for i, t in enumerate(teeth) if t is not None], [i for i, t in enumerate(teeth) if t is None]
    steps, batch = epochs * len(use) // 32, 32
    opt = torch.optim.AdamW([*net.parameters(), *aux.parameters()], lr=2e-3, weight_decay=0.03)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, 3e-3, total_steps=steps, pct_start=0.1)
    seen, t0 = 0.0, time.time()
    net.train()
    for step in range(steps):
        idx = np.concatenate([rng.choice(good, batch), rng.choice(bad, batch // 4)])
        x = torch.from_numpy(pics[idx]).to(DEV)[:, None].float() / 255
        flip = rng.random(len(idx)) < 0.5
        x[torch.from_numpy(flip)] = x[torch.from_numpy(flip)].flip(3)
        x = shade(x) * 2 - 1
        f = net.body(x)
        ml, roi, which = net.modality(f.mean((2, 3))), net.roi(f).float(), aux(f).float()
        want = torch.tensor([3] * batch + [0] * (batch // 4), device=DEV)
        obj, w_obj = torch.zeros(batch, GRID, GRID), torch.zeros(batch, GRID, GRID)
        tooth = torch.full((batch, GRID, GRID), -100)
        pos, box, quad = [], [], []
        for b in range(batch):
            t = teeth[idx[b]].copy()
            if flip[b]:
                t[:, 0] = 1 - t[:, 0]
                t[:, 4] = MIRROR[t[:, 4].astype(int)]
            ci, cj = np.minimum((t[:, 1] * GRID).astype(int), GRID - 1), np.minimum((t[:, 0] * GRID).astype(int), GRID - 1)
            if len(t) > 20:                                             # all teeth of this film are marked
                tooth[b] = 32
                tooth[b, ci, cj] = torch.from_numpy(t[:, 4].astype(np.int64))
            if not len(t) or (t[:, 5] < 0).all():
                continue
            w_obj[b] = 1
            for k in np.flatnonzero(t[:, 5] == 1):                      # the cells around it are neither yes nor no
                i, j = ci[k], cj[k]
                w_obj[b, max(i - 1, 0):i + 2, max(j - 1, 0):j + 2] = 0
            for k in np.flatnonzero(t[:, 5] == 1):
                obj[b, ci[k], cj[k]] = w_obj[b, ci[k], cj[k]] = 1
                pos.append((b, ci[k], cj[k]))
                box.append(t[k, :4])
                quad.append((dn.FDI[int(t[k, 4])] // 10 - 0.5) / 4)
        loss = F.cross_entropy(ml.float(), want)
        loss = loss + 0.5 * F.cross_entropy(which[:batch], tooth.to(DEV), ignore_index=-100, weight=torch.tensor([1.0] * 32 + [0.05], device=DEV))
        if pos:
            p = torch.tensor(np.array(pos), device=DEV)
            r = torch.sigmoid(roi[p[:, 0], :, p[:, 1], p[:, 2]])
            g = torch.tensor(np.array(box), device=DEV)
            pc = torch.stack([(p[:, 2] + r[:, 1]) / GRID, (p[:, 1] + r[:, 2]) / GRID], 1)
            pb = torch.cat([pc - r[:, 3:5] / 2, pc + r[:, 3:5] / 2], 1)
            gb = torch.cat([g[:, :2] - g[:, 2:] / 2, g[:, :2] + g[:, 2:] / 2], 1)
            loss = loss + (sigmoid_focal_loss(roi[:batch, 0], obj.to(DEV), alpha=0.6) * w_obj.to(DEV)).sum() / len(pos)
            loss = loss + 2 * complete_box_iou_loss(pb, gb, reduction='mean') + F.l1_loss(pc, g[:, :2]) * GRID
            loss = loss + F.mse_loss(r[:, 5], torch.tensor(quad, device=DEV, dtype=torch.float32)) * 5
        opt.zero_grad()
        loss.backward()
        nn.utils.clip_grad_norm_(net.parameters(), 5)
        opt.step()
        sched.step()
        ema.update_parameters(net)
        seen += loss.item()
        if (step + 1) % 400 == 0:
            print(f'coarse {step + 1}/{steps}  loss {seen / 400:.3f}  {time.time() - t0:.0f} s', flush=True)
            seen = 0.0
    return ema.module.eval()


# ----------------------------------------------------------------------------- the engine's way through a film

@torch.no_grad()
def look(net, pics):
    """pics: uint8 [n, 256, 256] -> modality [n, 4], grid [n, 256, 6] after the sigmoid"""
    m, g = [], []
    for i in range(0, len(pics), 64):
        a, b = net(torch.from_numpy(pics[i:i + 64]).to(DEV)[:, None].float() / 127.5 - 1)
        m.append(a.softmax(1).cpu())
        g.append(b.sigmoid().flatten(2).transpose(1, 2).cpu())
    return torch.cat(m).numpy(), torch.cat(g).numpy()


def select(g, floor, most=MAX_ROI):
    """select_rois of fd_dentcpu.c -> [obj, cx, cy, w, h] in parts of the film"""
    j, i = np.arange(GRID * GRID) % GRID, np.arange(GRID * GRID) // GRID
    r = np.stack([g[:, 0], (j + g[:, 1]) / GRID, (i + g[:, 2]) / GRID, g[:, 3], g[:, 4]], 1)
    b = torch.from_numpy(np.concatenate([r[:, 1:3] - r[:, 3:5] / 2, r[:, 1:3] + r[:, 3:5] / 2], 1))
    out, left = [], r[:, 0] >= floor
    while left.any() and len(out) < most:
        k = int(np.argmax(np.where(left, r[:, 0], -1)))
        out.append(r[k])
        left &= ~(box_iou(b[k:k + 1], b)[0].numpy() > 0.45)
        left[k] = False
    return np.array(out).reshape(-1, 5)


def match(rois, f):
    """For each place the marked tooth it is on, or -1: its middle in the tooth's box, the nearest one."""
    w, h = f['size']
    out = []
    for r in rois:
        d = [(abs(r[1] * w - t[0]) / t[2] + abs(r[2] * h - t[1]) / t[3], k) for k, t in enumerate(f['teeth'])
             if abs(r[1] * w - t[0]) < t[2] / 2 and abs(r[2] * h - t[1]) < t[3] / 2]
        out.append(min(d)[1] if d else -1)
    return out


# ----------------------------------------------------------------------------- 2. one tooth

def fine_set(folder, films, coarse, rng, where):
    """Windows of 288 x 288 around teeth, healthy places and the mistakes of the coarse net."""
    rows = []
    use = [f for f in films if f['split'] == 'train']
    for f in use:
        img = f['img'] = read(folder, f)
        h, w = img.shape
        items = [(t[0], t[1], t[4], t[5]) for t in f['teeth']]
        if 'diagnosis' in f:
            sick = [t for t in f['teeth'] if t[5].any()]
            _, g = look(coarse, small(img)[None])
            far = lambda x, y: all(abs(x - t[0]) > 0.45 * t[2] or abs(y - t[1]) > 0.45 * t[3] for t in sick)
            spots = [(r[1] * w, r[2] * h) for r in select(g[0], 0.02, 14)]
            spots += [(w - t[0], t[1]) for t in sick]                   # the same tooth on the other side
            items += [(x, y, -1, np.zeros(4, np.float32)) for x, y in spots if 0 < x < w and 0 < y < h and far(x, y)]
        rows += [(f, *i) for i in items]
        del f['img']
    n = len(rows)
    pics = np.lib.format.open_memmap(where, 'w+', np.uint8, (n, PATCH, PATCH))
    last, img = None, None
    for k, (f, x, y, *_rest) in enumerate(rows):
        if f is not last:
            last, img = f, np.pad(read(folder, f), PATCH // 2)
        pics[k] = img[int(y):int(y) + PATCH, int(x):int(x) + PATCH]
    fdi = np.array([r[3] for r in rows])
    known = np.array([r[4] is not None for r in rows])
    lab = np.stack([np.zeros(4, np.float32) if r[4] is None else r[4] for r in rows])
    return pics, fdi, known, lab


def equalize(x):
    """dn.clahe for a batch; x: [n, 1, r, r] in 0..1 -> -1..1"""
    n, px = len(x), FINE * FINE
    v = (x * 255).round().long().clamp(0, 255).view(n, -1)
    hist = torch.zeros(n, 256, device=x.device, dtype=torch.long).scatter_add_(1, v, torch.ones_like(v))
    clip = dn.CLAHE_CLIP * px // 256
    more = (hist - clip).clamp(min=0).sum(1, keepdim=True)
    hist = hist.clamp(max=clip) + more // 256 + (torch.arange(256, device=x.device)[None] < more % 256)
    lut = (hist.cumsum(1) * 65535 // px).float() * (2.0 / 65535.0) - 1
    return lut.gather(1, v).view_as(x)


def windows(p, rng):
    """224 x 224 out of 288 x 288, turned, moved and resized a little."""
    n = len(p)
    x = torch.from_numpy(p).to(DEV)[:, None].float() / 255
    a = torch.empty(n, device=DEV).uniform_(-0.1, 0.1)
    s = torch.empty(n, device=DEV).uniform_(0.82, 1.16) * FINE / PATCH
    d = (torch.randn(n, 2, device=DEV) * 12).clamp(-30, 30) / (PATCH / 2)
    m = torch.stack([torch.stack([a.cos() * s, -a.sin() * s, d[:, 0]], 1), torch.stack([a.sin() * s, a.cos() * s, d[:, 1]], 1)], 1)
    return F.grid_sample(x, F.affine_grid(m, (n, 1, FINE, FINE), align_corners=False), align_corners=False)


def train_fine(data, rng, epochs, batch=48):
    pics, fdi, known, lab = data
    print(f'fine: {len(pics)} windows, {int(known.sum())} with a known state, findings {lab.sum(0).astype(int).tolist()}', flush=True)
    p = np.where(known, 1.0, 0.5) + lab @ np.array([0.5, 0.5, 5.0, 1.5])
    p /= p.sum()
    net = dn.DentNetFine().to(DEV)
    ema = torch.optim.swa_utils.AveragedModel(net, multi_avg_fn=torch.optim.swa_utils.get_ema_multi_avg_fn(0.999), use_buffers=True)
    steps = epochs * len(pics) // batch
    opt = torch.optim.AdamW(net.parameters(), lr=2e-3, weight_decay=0.05)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, 3e-3, total_steps=steps, pct_start=0.1)
    scaler = torch.amp.GradScaler(enabled=DEV == 'cuda')
    seen, t0 = np.zeros(2), time.time()
    drop = nn.Dropout(0.3)
    net.train()
    for step in range(steps):
        idx = np.sort(rng.choice(len(pics), batch, p=p))
        with torch.no_grad():
            x = windows(pics[idx], rng)
            flip = torch.rand(batch) < 0.5
            x[flip] = x[flip].flip(3)
            x = equalize(shade(x, 0.03))
            x = x + torch.randn_like(x) * 0.02
        ft = torch.from_numpy(fdi[idx])
        ft = torch.where(flip & (ft >= 0), MIRROR[ft.clamp(min=0)], ft).to(DEV)
        kt, lt = torch.from_numpy(known[idx]).to(DEV), torch.zeros(batch, 32, device=DEV)
        lt[:, HEAD] = torch.from_numpy(lab[idx]).to(DEV)
        with torch.autocast(DEV, torch.float16, enabled=DEV == 'cuda'):
            g = drop(net.body(x).mean((2, 3)))
            fl, pl = net.fdi(g), net.path(g)
        l1 = F.cross_entropy(fl.float(), ft, ignore_index=-1, label_smoothing=0.05)
        l2 = F.binary_cross_entropy_with_logits(pl.float()[kt], lt[kt] * 0.95 + 0.01, reduction='none')[:, HEAD].sum(1).mean()
        opt.zero_grad()
        scaler.scale(0.5 * l1 + l2).backward()
        scaler.unscale_(opt)
        nn.utils.clip_grad_norm_(net.parameters(), 5)
        scaler.step(opt)
        scaler.update()
        sched.step()
        ema.update_parameters(net)
        seen += l1.item(), l2.item()
        if (step + 1) % 500 == 0:
            print(f'fine {step + 1}/{steps}  tooth {seen[0] / 500:.3f}  finding {seen[1] / 500:.3f}  {time.time() - t0:.0f} s', flush=True)
            seen[:] = 0
    net = ema.module.eval()
    with torch.no_grad():                                               # the 28 findings that it never saw stay silent
        off = [k for k in range(32) if k not in HEAD]
        net.path.weight[off] = 0
        net.path.bias[off] = -12
    return net


@torch.no_grad()
def judge(folder, films, coarse, fine, floor):
    """The whole way, as the engines go it: for each film its places, teeth and findings."""
    out = []
    for f in films:
        img = read(folder, f)
        m, g = look(coarse, small(img)[None])
        rois = select(g[0], floor)
        probs, teeth = np.zeros((0, 4)), np.zeros(0, int)
        if len(rois):
            c = np.stack([dn.normalize(dn.clahe(dn.crop(img.astype(np.uint16) * 257, r[1], r[2]))).astype(np.float32) for r in rois])
            fl, pl = fine(torch.from_numpy(c)[:, None].to(DEV))
            probs, teeth = pl[:, HEAD].sigmoid().cpu().numpy(), fl.argmax(1).cpu().numpy()
        out.append((m[0], rois, probs, teeth, match(rois, f)))
    return out


def score(films, found, at):
    """at: a threshold for each finding. -> for each: found, missed, wrong alarms; and the teeth named right"""
    n = np.zeros((4, 3), int)
    named = [0, 0]
    for f, (_, _, probs, teeth, on) in zip(films, found):
        got = {(on[k], c) if on[k] >= 0 else (-1 - k, c) for k in range(len(probs)) for c in range(4) if probs[k, c] >= at[c]}
        real = {(k, c) for k, t in enumerate(f['teeth']) for c in range(4) if t[5][c]}
        for c in range(4):
            a, b = {x for x in got if x[1] == c}, {x for x in real if x[1] == c}
            n[c] += len(a & b), len(b - a), len(a - b)
        for k, o in enumerate(on):
            if o >= 0:
                named[0] += f['teeth'][o][4] == teeth[k]
                named[1] += 1
    return n, named


def report(what, films, found, at):
    n, named = score(films, found, at)
    print(f'{what}: {len(films)} films, {sum(len(x[1]) for x in found) / len(films):.1f} places looked at in each, '
          f'tooth named right {named[0]}/{named[1]}')
    for c, code in enumerate(CODES):
        hit, miss, wrong = n[c]
        print(f'  {code:7} found {hit:3}/{hit + miss:3} = {hit / max(1, hit + miss):4.0%}   right when it says so {hit:3}/{hit + wrong:3} = '
              f'{hit / max(1, hit + wrong):4.0%}   wrong alarms {wrong / len(films):.2f} a film')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('dir')
    ap.add_argument('--measure', action='store_true')
    ap.add_argument('--coarse-epochs', type=int, default=260)
    ap.add_argument('--fine-epochs', type=int, default=24)
    args = ap.parse_args()
    torch.manual_seed(0)
    torch.backends.cudnn.benchmark = True
    rng = np.random.default_rng(0)
    if not os.path.exists(os.path.join(args.dir, 'films.json')):
        fetch(args.dir)
    films = load(args.dir)
    val, test = ([f for f in films if f['split'] == s and 'diagnosis' in f] for s in ('validation', 'test'))
    keep = [os.path.join(args.dir, n) for n in ('coarse.pt', 'fine.pt', 'windows.npy')]
    nets = []
    for path, make in ((keep[0], lambda: train_coarse(args.dir, films, rng, args.coarse_epochs)),
                       (keep[1], lambda: train_fine(fine_set(args.dir, films, nets[0], rng, keep[2]), rng, args.fine_epochs))):
        if os.path.exists(path):                                        # goes on where it was stopped
            net = (dn.DentNetCoarse, dn.DentNetFine)[len(nets)]()
            net.load_state_dict(torch.load(path, weights_only=True))
            nets.append(net.to(DEV).eval())
        else:
            assert not args.measure, 'nothing trained yet'
            nets.append(make())
            torch.save(nets[-1].state_dict(), path)
    coarse, fine = nets
    floor = 0.05                                                        # 8 places at most, and the fine net sorts out
    found = judge(args.dir, val, coarse, fine, floor)
    at = []
    for c in range(4):                                                  # most right for least wrong, on validation films
        t = np.arange(0.05, 0.95, 0.01)
        f1 = []
        for v in t:
            h, m, w = score(val, found, [v if k == c else 2 for k in range(4)])[0][c]
            f1.append(2 * h / max(1, 2 * h + m + w))
        f1 = np.convolve(np.pad(f1, 3, 'edge'), np.ones(7) / 7, 'valid')
        at.append(float(t[int(np.argmax(f1))]))
    print('thresholds', [round(a, 2) for a in at])
    report('validation', val, found, at)
    report('TEST (never used for anything else)', test, judge(args.dir, test, coarse, fine, floor), at)
    logit = lambda p: float(np.log(p / (1 - p)))
    with torch.no_grad():
        coarse.roi.bias[0] += logit(float(dn.CFG['OBJ_THRESH'])) - logit(floor)
        for c, h in enumerate(HEAD):
            fine.path.bias[h] -= logit(at[c])
    m = np.array([x[0] for x in judge(args.dir, test, coarse, fine, 0.35)])
    odd = look(coarse, np.stack([no_film(read(args.dir, f), rng) for f in test for _ in range(4)]))[0]
    print(f'whole-jaw films let in {np.mean((m.argmax(1) == 3) & (m[:, 3] >= 0.7)):.1%}, other pictures let in '
          f'{np.mean((odd.argmax(1) != 0) & (odd.max(1) >= 0.7)):.1%}')
    if args.measure:
        return
    coarse, fine = coarse.cpu(), fine.cpu()
    tensors = dn.export_tensors(coarse, fine)
    print(f'folding differs by {dn.self_check(coarse, fine, tensors):.1e}')
    digest, size, _ = dn.write_dnet(os.path.join(dn.ROOT, 'dentnet_v1.dnet'), tensors)
    dn.patch_config(digest, untrained=False, n=len(tensors))
    print(f'dentnet_v1.dnet: {size} bytes; now rebuild dentasm (build/build_win64.bat)')


if __name__ == '__main__':
    sys.exit(main())
