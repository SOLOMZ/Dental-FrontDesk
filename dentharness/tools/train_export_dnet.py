#!/usr/bin/env python3
"""DentNet-Micro-v1 for dentasm: model definition, BatchNorm folding and FP16 .dnet export.

  untrained pipeline-test weights:  python tools/train_export_dnet.py --smoke
  the real ones:                    tools/train_dentex.py, which uses this file

Writes dentnet_v1.dnet next to config.inc and rewrites the [exporter] block of config.inc
(DNET_SHA256 / DNET_UNTRAINED / DNET_NUM_TENSORS); rebuild dentasm afterwards.
The preprocessing helpers mirror the AVX2 host code in src/agent.asm (same float32 op order),
so the network trains on exactly what the harness feeds it.
"""
import argparse
import hashlib
import os
import re
import struct

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def _src(name):
    with open(os.path.join(ROOT, name), encoding='utf-8') as f:
        return f.read()


CFG = dict(re.findall(r'^%define\s+(\w+)\s+([^\s;]+)', _src('config.inc'), re.M))
_DICT = re.sub(r';.*', '', _src('dict_dental.inc'))
PATHO = re.findall(r'^\s*PATHO\s+"([^"]+)"', _DICT, re.M)
FDI = [int(v) for v in re.findall(r'\d+', re.search(r'fdi_lut:((?:\s*db[^\n]*)+)', _DICT).group(1))]
assert len(PATHO) == 32 and len(FDI) == 52, 'dict_dental.inc must define 32 PATHO rows and 52 FDI codes'
MODALITIES = ['Invalid', 'Periapical', 'Bitewing', 'Panoramic_OPG']
COARSE_RES, FINE_RES, GRID, CLAHE_CLIP = (int(CFG[k]) for k in ('COARSE_RES', 'FINE_RES', 'GRID', 'CLAHE_CLIP'))
ACT_BYTES = 2 * int(CFG['BUF_XY_BYTES']) + int(CFG['BUF_E_BYTES']) + int(CFG['BUF_D_BYTES']) + int(CFG['BUF_OUT_BYTES'])
COARSE = (16, [(16, 32, 2), (32, 64, 3), (64, 128, 3)])     # stem channels, (cin, cout, blocks) per stage
FINE = (32, [(32, 64, 2), (64, 128, 3), (128, 256, 3)])
F32 = np.float32


# ----------------------------------------------------------------------------- model

def conv_bn(cin, cout, k=1, stride=1, groups=1, act=True):
    layers = [nn.Conv2d(cin, cout, k, stride, k // 2, groups=groups, bias=False), nn.BatchNorm2d(cout)]
    return nn.Sequential(*layers, nn.Hardswish()) if act else nn.Sequential(*layers)


class MBConv(nn.Module):
    """Inverted residual: 1x1 expand (x4) + HardSwish -> 3x3 depthwise + HardSwish -> 1x1 linear project."""

    def __init__(self, cin, cout, stride):
        super().__init__()
        hid = cin * 4
        self.expand, self.dw = conv_bn(cin, hid), conv_bn(hid, hid, 3, stride, hid)
        self.project = conv_bn(hid, cout, act=False)
        self.res = stride == 1 and cin == cout

    def forward(self, x):
        y = self.project(self.dw(self.expand(x)))
        return x + y if self.res else y


def backbone(stem, stages):
    layers = [conv_bn(1, stem, 3, 2)]
    for cin, cout, n in stages:
        layers += [MBConv(cin if i == 0 else cout, cout, 2 if i == 0 else 1) for i in range(n)]
    return nn.Sequential(*layers)


class DentNetCoarse(nn.Module):
    """1x256x256 -> modality logits [4], ROI grid [6,16,16] (obj, dx, dy, dw, dh, quadrant; pre-sigmoid)."""

    def __init__(self):
        super().__init__()
        self.body, self.modality, self.roi = backbone(*COARSE), nn.Linear(128, 4), nn.Conv2d(128, 6, 1)

    def forward(self, x):
        f = self.body(x)
        return self.modality(f.mean((2, 3))), self.roi(f)


class DentNetFine(nn.Module):
    """Nx1x224x224 ROI patches -> FDI logits [52], pathology logits [32]."""

    def __init__(self):
        super().__init__()
        self.body, self.fdi, self.path = backbone(*FINE), nn.Linear(256, 52), nn.Linear(256, 32)

    def forward(self, x):
        g = self.body(x).mean((2, 3))
        return self.fdi(g), self.path(g)


# ----------------------------------------------------------------------------- preprocessing (== agent.asm)

def _axis(n, out):
    s = (np.arange(out, dtype=F32) + F32(0.5)) * (F32(n) / F32(out)) - F32(0.5)
    s = np.minimum(np.maximum(s, F32(0)), F32(n - 1))
    i0 = np.minimum(s.astype(np.int32), n - 2)
    return i0, s - i0.astype(F32)


def downsample(img, out=COARSE_RES):
    """Bilinear u16 resize to out x out (downsample256: same float32 op order, no FMA, round-half-even)."""
    x0, fx = _axis(img.shape[1], out)
    y0, fy = _axis(img.shape[0], out)
    p = img.astype(F32)
    top = p[y0][:, x0] + fx * (p[y0][:, x0 + 1] - p[y0][:, x0])
    bot = p[y0 + 1][:, x0] + fx * (p[y0 + 1][:, x0 + 1] - p[y0 + 1][:, x0])
    return np.rint(top + fy[:, None] * (bot - top)).astype(np.uint16)


def crop(img, cx, cy, size=FINE_RES):
    """size x size window centred on normalised (cx, cy), shifted inside the image, zero padded if smaller."""
    h, w = img.shape
    x0 = max(min(int(F32(cx) * F32(w)) - size // 2, w - size), 0)
    y0 = max(min(int(F32(cy) * F32(h)) - size // 2, h - size), 0)
    out = np.zeros((size, size), np.uint16)
    sub = img[y0:y0 + size, x0:x0 + size]
    out[:sub.shape[0], :sub.shape[1]] = sub
    return out


def clahe(patch):
    """Contrast-limited histogram equalisation of one ROI patch (256 bins, clip = CLAHE_CLIP x mean bin)."""
    n = patch.size
    clip = CLAHE_CLIP * n // 256
    hist = np.bincount((patch >> 8).ravel(), minlength=256).astype(np.int64)
    excess = int(np.maximum(hist - clip, 0).sum())
    hist = np.minimum(hist, clip) + excess // 256
    hist[:excess % 256] += 1
    lut = (np.cumsum(hist) * 65535 // n).astype(np.uint16)
    return lut[patch >> 8]


def normalize(u16):
    """k_clahe_roi_prep: u16 [0, 65535] -> fp16 [-1, 1]."""
    return (u16.astype(F32) * F32(2.0 / 65535.0) - F32(1.0)).astype(np.float16)


NATIVE_TS = ('1.2.840.10008.1.2.1', '1.2.840.10008.1.2')     # Explicit / Implicit VR Little Endian


def is_dicom(path):
    with open(path, 'rb') as f:
        head = f.read(132)
    return len(head) == 132 and head[128:] == b'DICM'


def dicom_to_u16(path):
    """DICOM Part 10 -> 16-bit presentation image through the grayscale pipeline of src/dicom.asm, step for
    step: Bits Stored mask, two's complement for Pixel Representation 1, Rescale Slope/Intercept, VOI
    (Window LINEAR / LINEAR_EXACT / SIGMOID, else the first VOI LUT Sequence item, else min..max),
    MONOCHROME1 inverted; float64 in the same operation order. Unsupported input raises ValueError with
    the reason dentasm prints. pydicom parses the file independently of the assembly parser."""
    import pydicom
    ds = pydicom.dcmread(path)
    ts = str(ds.file_meta.get('TransferSyntaxUID', ''))
    if ts not in NATIVE_TS:
        raise ValueError(f'DICOM_TRANSFER_SYNTAX {ts}')
    if 'PixelData' not in ds:
        raise ValueError('DICOM_NO_PIXEL_DATA')
    if 'ModalityLUTSequence' in ds:
        raise ValueError('DICOM_MODALITY_LUT_SEQUENCE')
    photo = str(ds.get('PhotometricInterpretation', '')).strip()
    if int(ds.get('SamplesPerPixel', 1)) != 1 or photo not in ('MONOCHROME1', 'MONOCHROME2'):
        raise ValueError(f'DICOM_NOT_GRAYSCALE {photo}')
    if int(ds.get('NumberOfFrames', 1)) != 1:
        raise ValueError('DICOM_MULTIFRAME')
    rows, cols = int(ds.Rows), int(ds.Columns)
    ba, bs, hb, pr = (int(ds.get(k, -1)) for k in ('BitsAllocated', 'BitsStored', 'HighBit', 'PixelRepresentation'))
    if ba not in (8, 16) or not 1 <= bs <= ba or hb != bs - 1 or pr not in (0, 1):
        raise ValueError('DICOM_BITS')
    raw = np.frombuffer(ds.PixelData, '<u2' if ba == 16 else np.uint8, rows * cols).astype(np.int64)
    sign = 1 << (bs - 1) if pr else 0
    idx = (raw & ((1 << bs) - 1)) ^ sign                     # LUT index = stored value in offset binary

    def first(v):
        return float(v[0] if isinstance(v, pydicom.multival.MultiValue) else v)

    m = (np.arange(1 << bs, dtype=np.float64) - sign) * first(ds.get('RescaleSlope', 1.0)) \
        + first(ds.get('RescaleIntercept', 0.0))
    with np.errstate(divide='ignore', invalid='ignore'):
        if 'WindowCenter' in ds and 'WindowWidth' in ds:
            c, w = first(ds.WindowCenter), first(ds.WindowWidth)
            fn = str(ds.get('VOILUTFunction', '') or 'LINEAR').strip()
            if fn == 'LINEAR' and w >= 1:
                t, h = c - 0.5, (w - 1.0) / 2.0
                y = np.where(m <= t - h, 0.0, np.where(m > t + h, 1.0, (m - t) / (w - 1.0) + 0.5))
            elif fn == 'LINEAR_EXACT' and w > 0:
                h = w / 2.0
                y = np.where(m <= c - h, 0.0, np.where(m > c + h, 1.0, (m - c) / w + 0.5))
            elif fn == 'SIGMOID' and w > 0:
                y = 1.0 / (1.0 + np.exp(np.clip((m - c) * -4.0 / w, -700.0, 700.0)))
            else:
                raise ValueError('DICOM_VOI')
        elif 'VOILUTSequence' in ds:
            item = ds.VOILUTSequence[0]
            n, lut_first, bits = (int(v) for v in item.LUTDescriptor)
            n = n or 65536
            if pr and lut_first >= 32768:
                lut_first -= 65536
            data = item.LUTData
            data = np.frombuffer(data, '<u2') if isinstance(data, bytes) else np.asarray(data, np.int64)
            if not 8 <= bits <= 16 or len(data) < n:
                raise ValueError('DICOM_VOI')
            y = data[np.clip(np.rint(m) - lut_first, 0, n - 1).astype(np.int64)] / float((1 << bits) - 1)
        else:
            ends = m[[idx.min(), idx.max()]]
            lo, hi = ends.min(), ends.max()
            y = (m - lo) / (hi - lo) if hi > lo else np.zeros_like(m)
    if photo == 'MONOCHROME1':
        y = 1.0 - y
    lut = np.rint(np.minimum(np.maximum(y, 0.0), 1.0) * 65535.0).astype(np.uint16)
    return lut[idx].reshape(rows, cols)


def load_u16(path):
    if is_dicom(path):
        return dicom_to_u16(path)
    import cv2
    img = cv2.imread(path, cv2.IMREAD_UNCHANGED)
    if img is None:
        raise FileNotFoundError(path)
    if img.ndim == 3:
        img = cv2.cvtColor(img[..., :3], cv2.COLOR_BGR2GRAY)
    return img.astype(np.uint16) * 257 if img.dtype == np.uint8 else img.astype(np.uint16)


# ----------------------------------------------------------------------------- untrained (pipeline test) export

def textures(n, res, g):
    """Smooth random oriented-sinusoid fields + noise in [-1, 1]: stand-in image statistics."""
    yy, xx = torch.meshgrid(torch.arange(res, dtype=torch.float32), torch.arange(res, dtype=torch.float32), indexing='ij')
    out = []
    for _ in range(n):
        f = torch.randn(res, res, generator=g) * 0.3
        for fx, fy, ph in torch.rand(8, 3, generator=g):
            f += torch.sin((fx - 0.5) * 0.3 * xx + (fy - 0.5) * 0.3 * yy + ph * 6.283)
        out.append((f - f.min()) / (f.max() - f.min()) * 2 - 1)
    return torch.stack(out)[:, None]


def calibrate_untrained(coarse, fine, seed, smoke):
    """Plain random init collapses the signal over ~25 layers (outputs stop depending on the input), which
    would make the end-to-end test blind. Set BatchNorm statistics from textures so every layer is unit
    scale, as training would (this also exercises the folding with real statistics), then scale each head
    to unit-std logits. smoke: modality bias opens the gate (Panoramic_OPG) and objectness is switched on."""
    g = torch.Generator().manual_seed(seed)
    bns = [m for net in (coarse, fine) for m in net.modules() if isinstance(m, nn.BatchNorm2d)]
    with torch.no_grad():
        for bn in bns:
            bn.weight.copy_(torch.rand(bn.num_features, generator=g) + 0.5)
            bn.bias.copy_(torch.randn(bn.num_features, generator=g) * 0.1)
            bn.reset_running_stats()
            bn.momentum = None                                         # cumulative average
        coarse.train()
        fine.train()
        for _ in range(4):
            coarse(textures(8, COARSE_RES, g))
            fine(textures(8, FINE_RES, g))
        coarse.eval()
        fine.eval()
        ml, roi = coarse(textures(8, COARSE_RES, g))
        fl, pl = fine(textures(8, FINE_RES, g))
        for head, z, std in ((coarse.modality, ml, 0.2 if smoke else 1.0), (coarse.roi, roi, 1.0),
                             (fine.fdi, fl, 1.0), (fine.path, pl, 1.0)):
            head.weight.mul_(std / (z - head.bias.view(1, -1, *[1] * (z.dim() - 2))).std())
        if smoke:
            coarse.modality.bias.copy_(torch.tensor([-4.0, -4.0, -4.0, 4.0]))        # -> Panoramic_OPG
            coarse.roi.bias.copy_(torch.tensor([2.0, 0.0, 0.0, -2.0, -2.0, 0.0]))   # objectness on, ~12% boxes


# ----------------------------------------------------------------------------- export

def fold(seq):
    """Conv2d(bias=False) + BatchNorm2d (eval stats) -> fused (weight, bias)."""
    conv, bn = seq[0], seq[1]
    s = bn.weight / torch.sqrt(bn.running_var + bn.eps)
    return conv.weight * s[:, None, None, None], bn.bias - bn.running_mean * s


def pack_conv(w, b):
    """[K,C,R,S] -> [K8,R,S,C8] (KRSC, K and C zero-padded to multiples of 8 for 16-byte cp.async)."""
    k, c, r, s = w.shape
    k8, c8 = -(-k // 8) * 8, -(-c // 8) * 8
    wp, bp = w.new_zeros(k8, r, s, c8), b.new_zeros(k8)
    wp[:k, :, :, :c] = w.permute(0, 2, 3, 1)
    bp[:k] = b
    return [wp, bp]


def pack_dw(w, b):
    """[C,1,3,3] -> [3,3,C] so k_dwconv3x3_f16 reads 8 channels per 16-byte load."""
    return [w[:, 0].permute(1, 2, 0), b]


def net_tensors(body):
    t = pack_conv(*fold(body[0]))
    for blk in body[1:]:
        t += pack_conv(*fold(blk.expand)) + pack_dw(*fold(blk.dw)) + pack_conv(*fold(blk.project))
    return t


def export_tensors(coarse, fine):
    """File order consumed by cuda_drv.asm: coarse body, modality fc, roi conv, fine body, fdi fc, pathology fc."""
    t = net_tensors(coarse.body) + [coarse.modality.weight, coarse.modality.bias]
    t += pack_conv(coarse.roi.weight, coarse.roi.bias)
    t += net_tensors(fine.body) + [fine.fdi.weight, fine.fdi.bias, fine.path.weight, fine.path.bias]
    return [x.detach().float().cpu().contiguous() for x in t]


def write_dnet(path, tensors):
    """64-byte header, 32-byte TensorDesc per tensor, 64-byte aligned fp16 payload; sha256 covers offset 64..EOF."""
    pos = -(-(64 + 32 * len(tensors)) // 64) * 64
    descs, chunks = b'', []
    for t in tensors:
        data = t.half().numpy().tobytes()
        descs += struct.pack('<Q4III', pos, *(list(t.shape) + [0] * (4 - t.dim())), 1, 0)   # dtype 1 = fp16
        chunks.append((pos, data))
        pos = -(-(pos + len(data)) // 64) * 64
    buf = bytearray(pos)
    buf[64:64 + len(descs)] = descs
    for off, data in chunks:
        buf[off:off + len(data)] = data
    digest = hashlib.sha256(buf[64:]).digest()
    vram = -(-len(buf) // 256) * 256 + ACT_BYTES
    buf[:64] = struct.pack('<4I32s16x', 0x54454E44, 1, len(tensors), vram, digest)
    with open(path, 'wb') as f:
        f.write(buf)
    return digest, len(buf), vram


def read_dnet(path):
    """-> float32 tensors (holding the fp16 values) in file order."""
    with open(path, 'rb') as f:
        buf = f.read()
    magic, ver, n = struct.unpack_from('<3I', buf)
    assert magic == 0x54454E44 and ver == 1, 'not a .dnet v1 file'
    out = []
    for i in range(n):
        off, *dims, _dtype, _pad = struct.unpack_from('<Q4III', buf, 64 + 32 * i)
        shape = [d for d in dims if d]
        out.append(torch.from_numpy(np.frombuffer(buf, np.float16, int(np.prod(shape)), off).astype(F32)).reshape(shape))
    return out


def ref_forward(tensors, net, x, half_acts=True):
    """Float32 reference of the sm_86 pipeline from packed tensors; half_acts emulates fp16 activation storage."""
    it = iter(tensors)
    q = (lambda t: t.half().float()) if half_acts else (lambda t: t)

    def conv(x, act, stride=1, res=None):
        w, b = next(it), next(it)
        y = F.conv2d(x, w.permute(0, 3, 1, 2), b, stride, w.shape[1] // 2)
        y = F.hardswish(y) if act == 1 else torch.sigmoid(y) if act == 2 else y
        return q(y if res is None else y + res)

    def dw(x, stride):
        w, b = next(it), next(it)
        return q(F.hardswish(F.conv2d(x, w.permute(2, 0, 1)[:, None], b, stride, 1, groups=w.shape[2])))

    def fc(g, sigmoid):
        w, b = next(it), next(it)
        z = g @ w.t() + b
        return torch.sigmoid(z) if sigmoid else torch.softmax(z, 1)

    stem, stages = COARSE if net == 'coarse' else FINE
    x = conv(F.pad(x, (0, 0, 0, 0, 0, 7)), 1, 2)          # k_clahe_roi_prep zero-pads 1 -> 8 channels
    for cin, cout, n in stages:
        for i in range(n):
            ci, s = (cin, 2) if i == 0 else (cout, 1)
            x = conv(dw(conv(x, 1), s), 0, res=x if s == 1 and ci == cout else None)
    g = x.mean((2, 3))
    if net == 'coarse':
        return fc(g, False), conv(x, 2)                   # modality probs [N,4], roi grid [N,8,16,16]
    return fc(g, False), fc(g, True)                      # fdi probs [N,52], pathology probs [N,32]


def self_check(coarse, fine, tensors):
    """Folded + packed tensors must reproduce the PyTorch modules (fp32, before fp16 rounding)."""
    half = len(tensors) // 2
    with torch.no_grad():
        x = torch.rand(2, 1, COARSE_RES, COARSE_RES) * 2 - 1
        ml, roi = coarse(x)
        pm, pr = ref_forward(tensors[:half], 'coarse', x, half_acts=False)
        err = max((pm - ml.softmax(1)).abs().max(), (pr[:, :6] - roi.sigmoid()).abs().max())
        x = torch.rand(3, 1, FINE_RES, FINE_RES) * 2 - 1
        fl, pl = fine(x)
        pf, pp = ref_forward(tensors[half:], 'fine', x, half_acts=False)
        err = float(max(err, (pf - fl.softmax(1)).abs().max(), (pp - pl.sigmoid()).abs().max()))
    assert err < 1e-4, f'BN folding self-check failed: max err {err:.2e}'
    return err


def patch_config(digest, untrained, n):
    s = _src('config.inc')
    for key, val in (('DNET_SHA256', ','.join(f'0x{b:02x}' for b in digest)),
                     ('DNET_UNTRAINED', int(untrained)), ('DNET_NUM_TENSORS', n)):
        s, hits = re.subn(rf'^(%define\s+{key}\s+)\S+', lambda m: m.group(1) + str(val), s, count=1, flags=re.M)
        assert hits == 1, f'config.inc lacks %define {key}'
    with open(os.path.join(ROOT, 'config.inc'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(s)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--seed', type=int, default=0)
    ap.add_argument('--smoke', action='store_true',
                    help='untrained export biased to pass the modality gate and propose ROIs (pipeline test only)')
    ap.add_argument('--out', default=os.path.join(ROOT, 'dentnet_v1.dnet'))
    args = ap.parse_args()

    torch.manual_seed(args.seed)
    coarse, fine = DentNetCoarse(), DentNetFine()
    calibrate_untrained(coarse, fine, args.seed, args.smoke)
    coarse.eval()
    fine.eval()
    tensors = export_tensors(coarse, fine)
    err = self_check(coarse, fine, tensors)
    digest, size, vram = write_dnet(args.out, tensors)
    patch_config(digest, untrained=True, n=len(tensors))
    params = sum(p.numel() for net in (coarse, fine) for p in net.parameters())
    print(f'{args.out}: {len(tensors)} tensors, {params / 1e6:.2f}M params, {size} bytes, '
          f'VRAM arena {vram / 2**20:.1f} MiB, fold check {err:.1e}, untrained')
    print('%define DNET_SHA256 ' + ','.join(f'0x{b:02x}' for b in digest))


if __name__ == '__main__':
    main()
