#!/usr/bin/env python3
"""dentasm self-test (needs an NVIDIA GPU + PyTorch; no CUDA toolkit required):
  1. JIT-compiles src/kernels_sm86.ptx through the driver (the ptxas syntax check, with the JIT error log),
  2. checks every kernel against PyTorch on random data,
  3. if build/dentasm[.exe] exists: runs it on a synthetic 1024x1024 16-bit radiograph (file path and stdin pipe),
     compares its TSV with a PyTorch/numpy model of the same FSM, checks the input / tamper exit codes, the TUI and
     that every chat answer (-q) quotes only the dictionary and the TSV's numbers.
Exit status 0 = all checks passed.
"""
import ctypes
import itertools
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

import numpy as np
import torch
import torch.nn.functional as F

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import train_export_dnet as dn  # noqa: E402

ROOT = dn.ROOT
EXE = os.path.join(ROOT, 'build', 'dentasm.exe' if os.name == 'nt' else 'dentasm')
F32 = np.float32
OBJ, IOU, PTH, CONF = (F32(dn.CFG[k]) for k in ('OBJ_THRESH', 'NMS_IOU', 'PATH_THRESH', 'MODALITY_MIN_CONF'))
KERNELS = ('k_im2col_gemm_mma_f16', 'k_dwconv3x3_f16', 'k_gap_fc_f16', 'k_clahe_roi_prep')
failures = 0


def check(name, ok, detail=''):
    global failures
    failures += not ok
    print(f'  [{"ok" if ok else "FAIL"}] {name}  {detail}')


def close(name, got, ref, tol=2e-2):
    err = (got.float() - ref.float()).abs().max().item()
    scale = max(1.0, ref.float().abs().max().item())
    check(name, err <= tol * scale, f'max err {err:.1e}')


# --------------------------------------------------------------------- driver API (ctypes)
cu = ctypes.WinDLL('nvcuda.dll') if os.name == 'nt' else ctypes.CDLL('libcuda.so.1')
cu.cuLaunchKernel.argtypes = [ctypes.c_void_p] + [ctypes.c_uint] * 7 + [ctypes.c_void_p] * 3


def load_module():
    torch.zeros(1, device='cuda')                        # torch makes the primary context current
    with open(os.path.join(ROOT, 'src', 'kernels_sm86.ptx'), 'rb') as f:
        ptx = f.read() + b'\0'
    log = ctypes.create_string_buffer(1 << 16)
    opts = (ctypes.c_int * 2)(5, 6)                     # CU_JIT_ERROR_LOG_BUFFER, ..._SIZE_BYTES
    vals = (ctypes.c_void_p * 2)(ctypes.cast(log, ctypes.c_void_p).value, len(log))
    mod = ctypes.c_void_p()
    r = cu.cuModuleLoadDataEx(ctypes.byref(mod), ptx, 2, opts, vals)
    check('PTX JIT for sm_86', r == 0, log.value.decode(errors='replace') if r else '')
    if r:
        sys.exit(1)
    fns = {}
    for name in KERNELS:
        f = ctypes.c_void_p()
        assert cu.cuModuleGetFunction(ctypes.byref(f), mod, name.encode()) == 0, name
        regs, spill = ctypes.c_int(), ctypes.c_int()
        cu.cuFuncGetAttribute(ctypes.byref(regs), 4, f)      # CU_FUNC_ATTRIBUTE_NUM_REGS
        cu.cuFuncGetAttribute(ctypes.byref(spill), 3, f)     # CU_FUNC_ATTRIBUTE_LOCAL_SIZE_BYTES
        print(f'         {name}: {regs.value} regs, {spill.value} B local')
        fns[name] = f
    return fns


def launch(f, grid, block, ptrs, n=0, h=0, w=0, c=0, k=0, p=0, q=0, r=0, s=0, pad=0, act=0):
    vals = [ctypes.c_uint64(x) for x in ptrs] + [ctypes.c_uint32(x) for x in (n, h, w, c, k, p, q, r, s, pad, act)]
    params = (ctypes.c_void_p * len(vals))(*[ctypes.cast(ctypes.byref(v), ctypes.c_void_p).value for v in vals])
    assert cu.cuLaunchKernel(f, *grid, *block, 0, None, params, None) == 0
    torch.cuda.synchronize()


def test_kernels(fns):
    g = torch.Generator(device='cuda').manual_seed(0)

    def rnd(*shape):
        return torch.randn(*shape, device='cuda', generator=g)

    for n, hw, c, k, r, s, act, res in [(2, 17, 16, 24, 1, 1, 1, False), (1, 8, 64, 64, 1, 1, 0, True),
                                         (2, 34, 8, 32, 3, 2, 1, False), (1, 16, 128, 8, 1, 1, 2, False),
                                         (3, 9, 96, 200, 1, 1, 1, True), (1, 28, 512, 128, 1, 1, 0, True)]:
        pad = r // 2
        p = (hw + 2 * pad - r) // s + 1
        x, w, b = rnd(n, hw, hw, c).half(), (rnd(k, r, r, c) / (r * r * c) ** 0.5).half(), rnd(k).half()
        rs = rnd(n, p, p, k).half() if res else None
        out = torch.empty(n, p, p, k, device='cuda', dtype=torch.half)
        launch(fns['k_im2col_gemm_mma_f16'], (-(-n * p * p // 64), -(-k // 64), 1), (128, 1, 1),
               [x.data_ptr(), w.data_ptr(), b.data_ptr(), rs.data_ptr() if res else 0, out.data_ptr()],
               n, hw, hw, c, k, p, p, r, s, pad, act)
        y = F.conv2d(x.permute(0, 3, 1, 2).float(), w.permute(0, 3, 1, 2).float(), b.float(), s, pad)
        y = (F.hardswish(y) if act == 1 else torch.sigmoid(y) if act == 2 else y).permute(0, 2, 3, 1)
        close(f'gemm   N{n} {hw}x{hw} C{c}->K{k} R{r} s{s} act{act} res{int(res)}', out, y + rs.float() if res else y)

    for n, hw, c, s in [(2, 15, 64, 1), (2, 15, 64, 2), (1, 112, 128, 2), (8, 14, 1024, 1)]:
        p = (hw - 1) // s + 1
        x, w, b = rnd(n, hw, hw, c).half(), (rnd(3, 3, c) / 3).half(), rnd(c).half()
        out = torch.empty(n, p, p, c, device='cuda', dtype=torch.half)
        launch(fns['k_dwconv3x3_f16'], (-(-p // 8), -(-p // 8), n * c // 32), (256, 1, 1),
               [x.data_ptr(), w.data_ptr(), b.data_ptr(), 0, out.data_ptr()], n, hw, hw, c, 0, p, p, 3, s, 1, 1)
        y = F.conv2d(x.permute(0, 3, 1, 2).float(), w.permute(2, 0, 1)[:, None].float(), b.float(), s, 1, groups=c)
        close(f'dw3x3  N{n} {hw}x{hw} C{c} s{s}', out, F.hardswish(y).permute(0, 2, 3, 1))

    for n, hw, c, o, mode in [(3, 7, 128, 4, 0), (8, 14, 256, 52, 0), (8, 14, 256, 32, 1), (1, 16, 128, 4, 0)]:
        x, w, b = rnd(n, hw, hw, c).half(), (rnd(o, c) / c ** 0.5).half(), rnd(o).half()
        out = torch.empty(n, o, device='cuda')
        launch(fns['k_gap_fc_f16'], (n, 1, 1), (256, 1, 1), [x.data_ptr(), w.data_ptr(), b.data_ptr(), 0, out.data_ptr()],
               n, hw, hw, c, o, act=mode)
        z = x.float().mean((1, 2)) @ w.float().t() + b.float()
        close(f'gap_fc N{n} {hw}x{hw} C{c}->O{o} {"sigmoid" if mode else "softmax"}', out,
              torch.sigmoid(z) if mode else torch.softmax(z, 1), 1e-3)

    a = np.random.default_rng(0).integers(0, 65536, (2, 37, 41), dtype=np.uint16)
    t = torch.from_numpy(a.view(np.int16)).cuda()
    out = torch.full((2, 37, 41, 8), 7.0, device='cuda', dtype=torch.half)
    launch(fns['k_clahe_roi_prep'], (-(-a.size // 256), 1, 1), (256, 1, 1), [t.data_ptr(), 0, 0, 0, out.data_ptr()],
           2, 37, 41)
    o = out.cpu().numpy()
    check('prep   u16 -> fp16 x8 channels, bit-exact', np.array_equal(o[..., 0], dn.normalize(a)) and not o[..., 1:].any())


# --------------------------------------------------------------------- end to end
def synthetic_radiograph(w=1024, h=1024):
    """An invented picture that the trained networks take for a whole-jaw film, with places and findings near the
    thresholds: made by gradient ascent on them, so a new training needs a new one. Nobody's film."""
    j = np.fromfile(os.path.join(os.path.dirname(dn.ROOT), 'tests', 'docs', 'jaw.gray'), np.uint8).reshape(64, 64)
    return j[np.arange(h) * 64 // h][:, np.arange(w) * 64 // w].astype(np.uint16) * 257


def nms(grid):
    """nms_select in agent.asm: same decode and float32 arithmetic."""
    boxes, score = [], np.full(256, F32(-1))
    for cell in range(256):
        i, j = divmod(cell, 16)
        o, dx, dy, dw, dh, qv = grid[i, j, :6]
        cx, cy = (F32(j) + dx) * F32(0.0625), (F32(i) + dy) * F32(0.0625)
        x1, y1, x2, y2 = cx - dw * F32(0.5), cy - dh * F32(0.5), cx + dw * F32(0.5), cy + dh * F32(0.5)
        boxes.append((x1, y1, x2, y2, cx, cy, qv, (x2 - x1) * (y2 - y1)))
        if o >= OBJ:
            score[cell] = o
    keep = []
    while len(keep) < int(dn.CFG['MAX_ROI']):
        best = int(np.argmax(score))
        if score[best] < 0:
            break
        a = boxes[best]
        keep.append(a)
        score[best] = F32(-1)
        for cell in range(256):
            if score[cell] >= 0:
                b = boxes[cell]
                iw = max(min(a[2], b[2]) - max(a[0], b[0]), F32(0))
                ih = max(min(a[3], b[3]) - max(a[1], b[1]), F32(0))
                inter = iw * ih
                if inter > IOU * ((a[7] + b[7]) - inter):
                    score[cell] = F32(-1)
    return keep


SHIFTS = [(0, 0)] + [(dx, dy) for dy in (-1, 0, 1) for dx in (-1, 0, 1) if dx or dy]


def reference(img, tensors):
    """-> (modality, conf, rows), rows = [(box5, [(fdi probs[52], pathology probs[32]) per crop shift])], or
    None when gated. The fine outputs are evaluated at the crop centre and its 8 one-pixel neighbours: the
    GPU's fp16 ROI head and this fp32 model may round a centre lying on a pixel boundary differently."""
    half = len(tensors) // 2
    h, w = img.shape
    with torch.no_grad():
        pm, grid = dn.ref_forward(tensors[:half], 'coarse', torch.from_numpy(dn.normalize(dn.downsample(img)).astype(F32))[None, None])
    pm = pm[0].numpy()
    mod = int(np.argmax(pm))
    if mod == 0 or pm[mod] < CONF:
        return mod, float(pm[mod]), None
    rois = nms(grid[0].permute(1, 2, 0).numpy())
    if not rois:
        return mod, float(pm[mod]), []
    patches = []
    for b in rois:
        cxi, cyi = int(b[4] * F32(w)), int(b[5] * F32(h))
        for dx, dy in SHIFTS:
            cx, cy = F32((cxi + dx + 0.5) / w), F32((cyi + dy + 0.5) / h)
            patches.append(dn.normalize(dn.clahe(dn.crop(img, cx, cy))))
    with torch.no_grad():
        pf, pp = dn.ref_forward(tensors[half:], 'fine', torch.from_numpy(np.stack(patches).astype(F32))[:, None])
    pf, pp = pf.numpy().reshape(len(rois), len(SHIFTS), -1), pp.numpy().reshape(len(rois), len(SHIFTS), -1)
    rows = []
    for k, (x1, y1, x2, y2, cx, cy, qv, _) in enumerate(rois):
        lx, ty = max(x1, F32(0)), max(y1, F32(0))
        box = (int(lx * F32(w)), int(ty * F32(h)), int((min(x2, F32(1)) - lx) * F32(w)),
               int((min(y2, F32(1)) - ty) * F32(h)), min(3, int(qv * F32(4))) + 1)
        rows.append((box, list(zip(pf[k], pp[k]))))
    return mod, float(pm[mod]), rows


def parse(stdout):
    mod = conf = None
    rows = {}
    for line in stdout.decode(errors='replace').splitlines():
        f = line.split('\t')
        if f[0] == '# modality':
            mod, conf = dn.MODALITIES.index(f[1]), float(f[2])
        elif f[0].isdigit():
            r = rows.setdefault(int(f[0]), (tuple(int(v) for v in f[1:6]), int(f[6]), float(f[7]), []))
            if f[8] != '-':
                r[3].append((f[8], float(f[10])))
    return mod, conf, [rows[k] for k in sorted(rows)]


def compare(got, ref, tol=3e-3):
    """dentasm prints 3 decimals (+-5e-4); fp16 activations on the GPU vs the fp32 reference add up to
    ~2e-3 on sensitive outputs. Wiring or crop errors show up as 0.1+ (seen while building this test)."""
    (gm, gc, grows), (rm, rc, rrows) = got, ref
    check('e2e modality gate', gm == rm and abs(gc - rc) < tol,
          f'dentasm {dn.MODALITIES[gm] if gm is not None else "?"} {gc} / reference {dn.MODALITIES[rm]} {rc:.4f}')
    if rrows is None:
        return
    check('e2e ROI count after NMS', len(grows) == len(rrows), f'{len(grows)} / {len(rrows)}')
    check('e2e ROIs are distinguishable (test is discriminative)',
          len({tuple(np.round(variants[0][1], 3)) for _, variants in rrows}) == len(rrows))
    idx = {code: i for i, code in enumerate(dn.PATHO)}
    for k, ((gbox, gfdi, gfp, gfind), (rbox, variants)) in enumerate(zip(grows, rrows)):
        gi = dn.FDI.index(gfdi)
        emitted = dict(gfind)
        errs = [max([abs(p - pp[idx[c]]) for c, p in gfind] + [abs(gfp - pf[gi])]) for pf, pp in variants]
        best = int(np.argmin(errs))
        pf, pp = variants[best]
        box_ok = max(abs(a - b) for a, b in zip(gbox, rbox)) <= 2
        fdi_ok = pf[gi] >= pf.max() - tol and abs(gfp - pf[gi]) < tol
        path_ok = errs[best] < tol and all(pp[idx[c]] >= PTH - tol for c in emitted) and \
            all(dn.PATHO[j] in emitted for j in range(32) if pp[j] >= PTH + tol)
        shift = f', crop centre shifted {SHIFTS[best]} px (pixel-boundary rounding)' if best else ''
        check(f'e2e ROI {k + 1}: box/quadrant, FDI, pathologies', box_ok and fdi_ok and path_ok,
              f'box {gbox} vs {rbox}, FDI {gfdi} p={gfp:.3f}, {len(gfind)} findings, max |dp| {errs[best]:.1e}{shift}')


NO_LLM_CFG = os.path.join(tempfile.gettempdir(), 'dentasm-selftest-absent.llm')   # never the user's /model choice


def run(args, **kw):
    kw.setdefault('env', dict(os.environ, DENT_LLM_CONFIG=NO_LLM_CFG))
    return subprocess.run([EXE] + args, cwd=ROOT, capture_output=True, timeout=120, **kw)


def test_e2e():
    if not os.path.exists(EXE):
        print(f'  (skipping end-to-end: {EXE} not built)')
        return
    tmp = tempfile.mkdtemp()
    try:
        img = synthetic_radiograph()
        raw = os.path.join(tmp, 'smoke_1024x1024.raw')
        img.tofile(raw)
        r = run([raw])
        sys.stdout.write(r.stderr.decode(errors='replace'))
        print('\n'.join(r.stdout.decode(errors='replace').splitlines()[:12]) + '\n  ...')
        check('e2e exit status', r.returncode in (0, 1), str(r.returncode))
        compare(parse(r.stdout), reference(img, dn.read_dnet(os.path.join(ROOT, 'dentnet_v1.dnet'))))
        with open(raw, 'rb') as f:
            piped = run([], stdin=f)
        check('stdin pipe == file path', piped.stdout == r.stdout and piped.returncode == r.returncode)
        keys = (b'/roi\r\x1b[B\x1b[B\r'                          # ROI browser: 1 -> 3, Enter prints its block
                b'primary premolars\r\x1b[A\r'                    # a question; Up recalls it and asks again
                + b'/open ' + tmp.encode() + os.sep.encode() + b'smo\t\r'   # Tab completes the path: 2nd analysis
                + b'/qu\r')                                       # the command menu completes and runs /quit
        t = run(['-i', raw], input=keys)
        out = t.stdout.decode('utf-8', 'replace')
        lines = re.split(r'\r\n|\r|\n', re.sub(r'\x1b\[[0-9;?<>=]*[ -/]*[@-~]', '', out))
        at = [i for i, s in enumerate(lines) if s.startswith('● ROI 3: ')]
        block = [lines[at[0]][2:]] + [s[2:] for s in itertools.takewhile(lambda s: s.startswith('  '), lines[at[0] + 1:])] \
            if at else []
        got, names = roi_blocks(block)
        check('tui: /roi, Down, Down, Enter prints ROI 3 = its TSV rows; Up recalls a question; Tab completes a path; '
              '/qu runs /quit', t.returncode == 0 and out.startswith('\x1b[?25l') and out.endswith('\x1b[?25h') and names
              and got == {3: tsv_blocks(r.stdout).get(3)} and sum(s.startswith('● Analyze(') for s in lines) == 2
              and lines.count('● No tooth of the FDI chart is all of: primary, premolars') == 2, f'exit {t.returncode}')
        test_chat(raw, r.stdout)
        odd = os.path.join(tmp, 'odd.raw')
        np.zeros(1000, np.uint16).tofile(odd)
        check('non-square input without -W/-H -> exit 2', run([odd]).returncode == 2)
        check('explicit -W 40 -H 25 accepted', run(['-W', '40', '-H', '25', odd]).returncode in (0, 1))
        bad = os.path.join(tmp, 'tampered.dnet')
        shutil.copy(os.path.join(ROOT, 'dentnet_v1.dnet'), bad)
        with open(bad, 'r+b') as f:
            f.seek(5000)
            byte = f.read(1)[0]
            f.seek(5000)
            f.write(bytes([byte ^ 1]))
        t = run(['-m', bad, raw])
        check('tampered weights -> exit 0xE1', t.returncode == 0xE1, str(t.returncode))
        t = subprocess.run([EXE, raw], cwd=tmp, capture_output=True, timeout=120)  # no dentnet_v1.dnet in tmp
        check('default weights found from another working directory', t.stdout == r.stdout, str(t.returncode))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


DICT = re.findall(r'^\s*PATHO\s+"([^"]+)",\s*"([^"]+)"', dn._DICT, re.M)
KINDS = (('central incisor', 'lateral incisor', 'canine', 'first premolar', 'second premolar', 'first molar',
          'second molar', 'third molar'), ('central incisor', 'lateral incisor', 'canine', 'first molar', 'second molar'))


def tooth_name(n):
    """FDI ISO 3950 tooth name, derived here independently of the assembly tables."""
    q, p = divmod(n, 10)
    return ' '.join(('permanent' if q <= 4 else 'primary', 'maxillary' if q in (1, 2, 5, 6) else 'mandibular',
                     'right' if q in (1, 4, 5, 8) else 'left', KINDS[q > 4][p - 1]))


def ask(args, *questions, **kw):
    """dentasm ... -q q1 -q q2 -> (exit status, answer lines per question)"""
    r = run(args + [a for q in questions for a in ('-q', q)], **kw)
    answers = []
    for line in r.stdout.decode().splitlines():
        if line.startswith('# Q '):
            answers.append([])
        elif line.startswith('# A '):
            answers[-1].append(line[4:])
    return r.returncode, answers


def roi_blocks(lines):
    """{roi: (fdi, fdi_p, {code: (p, title)})} of an answer, numbers as printed; + whether every tooth name is right"""
    out, names, cur = {}, True, None
    for s in lines:
        m = re.match(r'ROI (\d+): FDI (\d+) (.+) \(p (\d\.\d{3})\)$', s)
        f = re.match(r'  (\S+) +(\d\.\d{3})  (.+)$', s)
        if m:
            names &= m.group(3) == tooth_name(int(m.group(2)))
            cur = out[int(m.group(1))] = (int(m.group(2)), m.group(4), {})
        elif f and cur:
            cur[2][f.group(1)] = (f.group(2), f.group(3))
    return out, names


def tsv_blocks(stdout):
    out = {}
    for line in stdout.decode().splitlines():
        f = line.split('\t')
        if f[0].isdigit():
            b = out.setdefault(int(f[0]), (int(f[6]), f[7], {}))
            if f[8] != '-':
                b[2][f[8]] = (f[10], f[9])
    return out


def test_chat(raw, tsv):
    """-q answers quote only the dictionary and the TSV's own numbers: grounded, complete, nothing invented."""
    want = tsv_blocks(tsv)
    if not want:
        return check('chat: needs ROI rows in the TSV', False)
    row = dict(DICT)

    def line(c):
        return f'{c:<10}{row[c]}'

    def terms(a):
        return [s for s in a if re.match(r'[A-Z]\d', s)]

    caries = [c for c, t in DICT if 'caries' in t]
    fdi = want[1][0]
    rc, a = ask([raw], 'summary', f'what is on tooth {fdi}?', 'any caries?', 'What is K04.7', 'chronic apical periodontitis',
                'lower left first molar', 'primary premolars', 'tooth 19', 'root canal', 'caries or abscess',
                'weather today', 'dead nerve')
    if len(a) != 12:
        return check('chat: 12 questions answered', False, f'exit {rc}, {len(a)} answers')
    got, names = roi_blocks(a[0])
    check('chat summary = every ROI with exactly its TSV findings and p values; FDI names right',
          got == want and names, f'{len(got)} / {len(want)} ROIs')
    got, names = roi_blocks(a[1])
    check(f'chat "tooth {fdi}": its name + exactly the TSV rows of that tooth',
          a[1][0] == f'FDI {fdi}  {tooth_name(fdi)}' and names and got == {k: v for k, v in want.items() if v[0] == fdi})
    exp = {k: (v[0], v[1], {c: x for c, x in v[2].items() if c in caries}) for k, v in want.items()
           if set(v[2]) & set(caries)}
    check('chat "any caries?": the 8 caries codes + exactly the TSV caries findings',
          terms(a[2]) == [line(c) for c in caries] and roi_blocks(a[2])[0] == exp
          and (exp or a[2][-1].startswith('Not reported (p >= 0.500) in any ROI')))
    check('chat "What is K04.7": the ICD-10-CM title', a[3][0] == line('K04.7'))
    check('chat "chronic apical periodontitis": K04.5 only', terms(a[4]) == [line('K04.5')])
    check('chat "lower left first molar": FDI 36 + 74', a[5][:2] == [f'FDI 36  {tooth_name(36)}', f'FDI 74  {tooth_name(74)}'])
    check('chat "primary premolars": no such tooth', a[6] == ['No tooth of the FDI chart is all of: primary, premolars'])
    check('chat "tooth 19": not an FDI tooth, nothing invented', a[7][0] == 'Not in the database, ignored: 19'
          and not any(s.startswith(('ROI', 'FDI 1')) for s in a[7]))
    check('chat "root canal": the endodontic codes', terms(a[8]) == [line('M27.52'), line('M27.53')])
    check('chat "caries or abscess": the union', terms(a[9]) == [line(c) for c, t in DICT if 'caries' in t or 'abscess' in t])
    check('chat "weather today": reported as not in the database', a[10][0] == 'Not in the database, ignored: weather, today'
          and len(a[10]) == 2)
    check('chat "dead nerve": lay terms -> K04.1 Necrosis of pulp', terms(a[11]) == [line('K04.1')])
    rc, a = ask([], 'K02', stdin=subprocess.DEVNULL)
    check('chat without an image: dictionary only (no stdin read, no GPU)', rc == 0 and a == [
        [line(c) for c, _ in DICT if c.startswith('K02')] + ['No analysed image, so no findings: only the dictionary was consulted.']])


def write_dicom(path, stored, ts='1.2.840.10008.1.2.1', ba=16, bs=16, pr=0, photo='MONOCHROME2', modality='PX',
                icon=False, voi_lut=False, **attrs):
    """Minimal DX For Presentation object written by pydicom (no patient attributes)."""
    from pydicom.dataset import Dataset, FileMetaDataset
    from pydicom.uid import generate_uid
    meta = FileMetaDataset()
    meta.MediaStorageSOPClassUID = '1.2.840.10008.5.1.4.1.1.1.1'
    meta.MediaStorageSOPInstanceUID = generate_uid()
    meta.TransferSyntaxUID = ts
    ds = Dataset()
    ds.file_meta = meta
    ds.SOPClassUID, ds.SOPInstanceUID, ds.Modality = meta.MediaStorageSOPClassUID, meta.MediaStorageSOPInstanceUID, modality
    ds.Rows, ds.Columns = int(stored.shape[0]), int(stored.shape[1])
    ds.SamplesPerPixel, ds.PhotometricInterpretation = 1, photo
    ds.BitsAllocated, ds.BitsStored, ds.HighBit, ds.PixelRepresentation = ba, bs, bs - 1, pr
    for k, v in attrs.items():
        setattr(ds, k, v)
    if voi_lut:
        item = Dataset()
        item.LUTDescriptor = [4096, 0, 16]
        item.LUTData = (65535 * (np.arange(4096) / 4095) ** 0.5).astype('<u2').tobytes()   # OW
        ds.VOILUTSequence = [item]
    if icon:                                        # nested image in undefined-length sequence + item
        ic = Dataset()
        ic.Rows = ic.Columns = 8
        ic.SamplesPerPixel, ic.PhotometricInterpretation = 1, 'MONOCHROME2'
        ic.BitsAllocated = ic.BitsStored = 8
        ic.HighBit, ic.PixelRepresentation = 7, 0
        ic.PixelData = bytes(range(64))
        ic.is_undefined_length_sequence_item = True
        ds.IconImageSequence = [ic]
        ds['IconImageSequence'].is_undefined_length = True
    ds.PixelData = stored.astype('<u2' if ba == 16 else np.uint8).tobytes()
    ds.save_as(path, enforce_file_format=True)


def test_dicom():
    tmp = tempfile.mkdtemp()
    try:
        out = os.path.join(tmp, 'out.raw')

        def export(path):
            r = run(['-x', out, path])
            if r.returncode:
                return r, None
            w, h = map(int, r.stderr.split())
            return r, np.fromfile(out, '<u2').reshape(h, w)

        img = synthetic_radiograph(512, 384)                            # non-square on purpose
        rng = np.random.default_rng(3)
        junk = rng.integers(0, 16, img.shape).astype(np.uint16) << 12   # bits above Bits Stored (old overlays)
        s13 = (((img.astype(np.int64) >> 3) - 4096) & 0x1FFF) | (rng.integers(0, 8, img.shape) << 13)
        cases = [
            ('explicit VR, 12 of 16 bits + junk high bits, MONOCHROME2, min..max', 0, dict(stored=(img >> 4) | junk, bs=12)),
            ('implicit VR, MONOCHROME1, window LINEAR', 0,
             dict(stored=img, ts='1.2.840.10008.1.2', photo='MONOCHROME1', WindowCenter='30000', WindowWidth='40000')),
            ('signed 13-bit, rescale, window LINEAR_EXACT', 0,
             dict(stored=s13.astype(np.uint16), bs=13, pr=1, RescaleSlope='0.5', RescaleIntercept='-1024',
                  WindowCenter='-1100', WindowWidth='1500', VOILUTFunction='LINEAR_EXACT')),
            ('window SIGMOID', 1, dict(stored=img, WindowCenter='20000', WindowWidth='30000', VOILUTFunction='SIGMOID')),
            ('VOI LUT Sequence', 0, dict(stored=img >> 4, bs=12, voi_lut=True)),
            ('8-bit, multi-valued window (first value applies)', 0,
             dict(stored=img >> 8, ba=8, bs=8, WindowCenter=['120', '60'], WindowWidth=['200', '100'])),
            ('icon image in undefined-length sequence (ignored)', 0, dict(stored=img, icon=True)),
        ]
        for name, tol, kw in cases:
            path = os.path.join(tmp, 'case.dcm')
            write_dicom(path, **kw)
            r, got = export(path)
            want = dn.dicom_to_u16(path)
            ok = got is not None and got.shape == want.shape and \
                int(np.abs(got.astype(np.int64) - want.astype(np.int64)).max()) <= tol
            check(f'dicom {name}', ok, r.stdout.decode(errors='replace').strip() if got is None else
                  f'{got.shape[1]}x{got.shape[0]}, max |diff| {np.abs(got.astype(np.int64) - want.astype(np.int64)).max()}')

        from pydicom.encaps import encapsulate
        refusals = [
            ('compressed transfer syntax', 'DICOM_TRANSFER_SYNTAX 1.2.840.10008.1.2.4.70', dict(stored=img)),
            ('RGB', 'DICOM_NOT_GRAYSCALE', dict(stored=img, photo='RGB')),
            ('multi-frame', 'DICOM_MULTIFRAME', dict(stored=img, NumberOfFrames=2)),
        ]
        for name, reason, kw in refusals:
            path = os.path.join(tmp, 'bad.dcm')
            write_dicom(path, **kw)
            if 'TRANSFER' in reason:                                    # JPEG Lossless SV1, encapsulated
                import pydicom
                ds = pydicom.dcmread(path)
                ds.file_meta.TransferSyntaxUID = '1.2.840.10008.1.2.4.70'
                ds.PixelData = encapsulate([b'\xff\xd8\xff\xc3' + bytes(60)])
                ds['PixelData'].VR = 'OB'
                ds['PixelData'].is_undefined_length = True
                ds.save_as(path, enforce_file_format=True)
            r = run(['-x', out, path])
            check(f'dicom refuses {name}', r.returncode == 2 and reason in r.stdout.decode(errors='replace'),
                  r.stdout.decode(errors='replace').strip())

        path = os.path.join(tmp, 'icon.dcm')
        write_dicom(path, stored=img, icon=True, ts='1.2.840.10008.1.2')
        blob = open(path, 'rb').read()
        with open(os.path.join(tmp, 'cut.dcm'), 'wb') as f:
            f.write(blob[:len(blob) * 3 // 5])
        r = run(['-x', out, os.path.join(tmp, 'cut.dcm')])
        check('dicom refuses a truncated file', r.returncode == 2, r.stdout.decode(errors='replace').strip())
        fuzz_rng, codes = np.random.default_rng(11), set()
        header_end = blob.find(b'\xe0\x7f\x10\x00')                     # (7FE0,0010) Pixel Data tag
        for _ in range(150):                                            # header bytes are untrusted input
            b = bytearray(blob)
            for pos in fuzz_rng.integers(132, header_end + 8, int(fuzz_rng.integers(1, 6))):
                b[pos] = int(fuzz_rng.integers(0, 256))
            with open(os.path.join(tmp, 'fuzz.dcm'), 'wb') as f:
                f.write(b)
            codes.add(run(['-x', out, os.path.join(tmp, 'fuzz.dcm')]).returncode)
        check('dicom parser survives 150 mutated headers (exit 0 or 2 only)', codes <= {0, 2}, f'exit codes {sorted(codes)}')

        e2e = os.path.join(tmp, 'io.dcm')                                # full pipeline from DICOM
        write_dicom(e2e, stored=synthetic_radiograph(), modality='IO', WindowCenter='32000', WindowWidth='65000')
        r = run([e2e])
        text = r.stdout.decode(errors='replace')
        compare(parse(r.stdout), reference(dn.dicom_to_u16(e2e), dn.read_dnet(os.path.join(ROOT, 'dentnet_v1.dnet'))))
        check('dicom e2e: provenance line + Modality IO vs classifier warning',
              '# dicom\tmodality=IO' in text and 'voi=window:32000/65000:LINEAR' in text
              and '# WARNING: DICOM Modality IO disagrees with the classifier (Panoramic_OPG)' in text)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def test_llm():
    """-L / /model against a mock server speaking both wire formats: request shapes, tool round trips, the five
    harness tools, model listing, the TUI settings flow and the masked /key."""
    if not os.path.exists(EXE):
        return print(f'  (skipping -L: {EXE} not built)')
    import http.server
    import json
    import threading
    seen = []
    turn1 = [{'type': 'thinking', 'thinking': '', 'signature': 'sig/+="x'},
             {'type': 'text', 'text': 'checking'},
             {'type': 'tool_use', 'id': 'toolu_1', 'name': 'dental_lookup', 'input': {'query': 'K04.7'}},
             {'type': 'tool_use', 'id': 'toolu_2', 'name': 'anesthetic_max_dose', 'input': {'weight_kg': 70, 'cardiac': True}}]
    tmp = tempfile.mkdtemp()
    raw = os.path.join(tmp, 'x.raw')
    synthetic_radiograph().tofile(raw)
    calls = [('call_1', 'endocarditis_prophylaxis', {'weight_kg': 20}),
             ('call_2', 'drug_interactions', {'drugs': 'Warfarin, ibuprofen; METRONIDAZOLE'}),
             ('call_3', 'analyze_image', {'path': raw}),
             ('call_4', 'dental_lookup', {'query': 'codes'}),
             ('call_5', 'endocarditis_prophylaxis', {'weight_kg': 45}),
             ('call_6', 'anesthetic_max_dose', {'weight_kg': 69, 'cardiac': False}),
             ('call_7', 'clinical_decision', {'framework': 'pulp', 'answers': 'history=none cold=none percussion=no '
                                              'radiolucency=yes swelling=no sinus=yes opacity=no'}),
             ('call_8', 'dentbank_search', {'query': 'avulsion replantation'})]

    def reply(body, path):
        msgs = body['messages']
        if path.endswith('/messages'):
            if msgs[0]['content'] == 'fail':
                return 400, {'type': 'error', 'error': {'type': 'invalid_request_error', 'message': 'bad "x"'}}
            if len(msgs) == 1:
                return 200, {'type': 'message', 'role': 'assistant', 'content': turn1, 'stop_reason': 'tool_use'}
            return 200, {'type': 'message', 'content': [{'type': 'text', 'text': 'Line one\nCafé \U0001F9B7 done'}],
                         'stop_reason': 'end_turn'}
        if msgs[1]['content'].startswith('can I give'):
            text = 'Give ibuprofen 400 mg. Extract tooth 19 (K08.9) or tooth 36; see K04.7.'
        elif any(m['role'] == 'tool' for m in msgs):
            text = 'tools done'
        elif msgs[1]['content'].startswith('tools'):
            return 200, {'choices': [{'index': 0, 'finish_reason': 'tool_calls', 'message': {
                'role': 'assistant', 'content': None, 'reasoning_content': 'hmm',
                'tool_calls': [{'id': i, 'type': 'function', 'function': {'name': n, 'arguments': json.dumps(a)}}
                               for i, n, a in calls]}}]}
        else:
            text = 'mock says hi'
        return 200, {'choices': [{'index': 0, 'finish_reason': 'stop', 'message': {'role': 'assistant', 'content': text}}]}

    def sse(out, path):
        """the reply as a server streams it (SSE): pieces split mid-token so dentasm has to rebuild them"""
        ev = []
        if path.endswith('/messages'):
            ev.append({'type': 'message_start', 'message': {'role': 'assistant', 'content': []}})
            for i, b in enumerate(out['content']):
                start = {'thinking': {'type': 'thinking', 'thinking': ''}, 'text': {'type': 'text', 'text': ''},
                         'tool_use': {'type': 'tool_use', 'id': b.get('id'), 'name': b.get('name'), 'input': {}}}[b['type']]
                ev.append({'type': 'content_block_start', 'index': i, 'content_block': start})
                if b['type'] == 'text':
                    t = b['text']
                    for k in range(0, len(t), 3):
                        ev.append({'type': 'content_block_delta', 'index': i, 'delta': {'type': 'text_delta', 'text': t[k:k + 3]}})
                elif b['type'] == 'tool_use':
                    j = json.dumps(b['input'])
                    for k in range(0, len(j), 5):
                        ev.append({'type': 'content_block_delta', 'index': i,
                                   'delta': {'type': 'input_json_delta', 'partial_json': j[k:k + 5]}})
                else:
                    if b['thinking']:
                        ev.append({'type': 'content_block_delta', 'index': i,
                                   'delta': {'type': 'thinking_delta', 'thinking': b['thinking']}})
                    ev.append({'type': 'content_block_delta', 'index': i,
                               'delta': {'type': 'signature_delta', 'signature': b['signature']}})
                ev.append({'type': 'content_block_stop', 'index': i})
            ev.append({'type': 'message_delta', 'delta': {'stop_reason': out['stop_reason']}})
            ev.append({'type': 'message_stop'})
            lines = [f'event: {e["type"]}\ndata: {json.dumps(e)}\n\n' for e in ev]
        else:
            ch = out['choices'][0]
            m = ch['message']
            ev.append({'choices': [{'index': 0, 'delta': {'role': 'assistant'}, 'finish_reason': None}]})
            if m.get('reasoning_content'):
                ev.append({'choices': [{'index': 0, 'delta': {'reasoning_content': m['reasoning_content']}}]})
            t = m.get('content') or ''
            for k in range(0, len(t), 4):
                ev.append({'choices': [{'index': 0, 'delta': {'content': t[k:k + 4]}}]})
            for i, c in enumerate(m.get('tool_calls') or []):
                ev.append({'choices': [{'index': 0, 'delta': {'tool_calls': [{'index': i, 'id': c['id'], 'type': 'function',
                          'function': {'name': c['function']['name'], 'arguments': ''}}]}}]})
                a = c['function']['arguments']
                for k in range(0, len(a), 6):
                    ev.append({'choices': [{'index': 0, 'delta': {'tool_calls': [{'index': i, 'function': {'arguments': a[k:k + 6]}}]}}]})
            ev.append({'choices': [{'index': 0, 'delta': {}, 'finish_reason': ch['finish_reason']}]})
            lines = [f'data: {json.dumps(e)}\r\n\r\n' for e in ev] + ['data: [DONE]\r\n\r\n']
        return [l.encode() for l in lines]

    lms = []                                                    # LM Studio listing to serve at /api/v0/models

    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def send(self, code, out, stream=False):
            parts = sse(out, self.path) if stream and code == 200 else [json.dumps(out).encode()]   # ensure_ascii
            self.send_response(code)
            self.send_header('content-length', str(sum(map(len, parts))))
            if stream and code == 200:
                self.send_header('content-type', 'text/event-stream')
            self.end_headers()
            for part in parts:
                self.wfile.write(part)
                self.wfile.flush()

        def do_GET(self):
            seen.append((self.path, self.headers, None))
            if self.path == '/api/v0/models' and lms:
                return self.send(200, {'object': 'list', 'data': lms[0]})
            self.send(200, {'object': 'list', 'data': [{'id': 'mock-a', 'object': 'model'}, {'id': 'mock-b'},
                                                       {'id': 'nomic-embed-text'}]})

        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers['content-length'])))
            seen.append((self.path, self.headers, body))
            self.send(*reply(body, self.path), stream=body.get('stream', False))

    srv = http.server.HTTPServer(('127.0.0.1', 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f'http://127.0.0.1:{srv.server_port}/v1'
    env = {k: v for k, v in os.environ.items() if not k.startswith(('DENT_LLM', 'ANTHROPIC_API', 'OPENAI_API'))}
    env['DENT_LLM_CONFIG'] = cfg = os.path.join(tmp, 'dentasm.llm')
    tools5 = ['dental_lookup', 'analyze_image', 'anesthetic_max_dose', 'endocarditis_prophylaxis', 'drug_interactions',
              'dentbank_search', 'clinical_decision']
    try:
        # ---- Anthropic Messages
        e = dict(env, DENT_LLM_URL=base + '/messages', DENT_LLM_MODEL='test-model', ANTHROPIC_API_KEY='k-123')
        r = run(['-L', '-q', 'dose for 70 kg\tcardiac\\ok?'], env=e)   # os_init splits without \" escapes
        out = r.stdout.decode('utf-8', errors='replace').splitlines()
        check('-L messages: final text decoded (newline, accent, surrogate pair) + tag line', r.returncode == 0 and out[1:] == [
            '# A Line one', '# A Café \U0001F9B7 done', '# A [LLM answer: test-model, 2 harness tool calls]'], out)
        (_, h1, b1), (_, h2, b2) = seen
        check('-L messages: headers, model, system carries the harness state, question escaped, 5 tools',
              h1.get('x-api-key') == 'k-123' and h1.get('anthropic-version') == '2026-10-21' and b1['model'] == 'test-model'
              and 'Harness state:\nNo analysed image' in b1['system'] and b1['messages'] == [
                  {'role': 'user', 'content': 'dose for 70 kg cardiac\\ok?'}]
              and [t['name'] for t in b1['tools']] == tools5 and all('input_schema' in t for t in b1['tools']))
        asst, res = b2['messages'][1:]
        tr = {t['tool_use_id']: t['content'] for t in res['content']}
        check('-L messages: assistant turn echoed verbatim, both tool_results in one user message',
              asst == {'role': 'assistant', 'content': turn1} and res['role'] == 'user' and set(tr) == {'toolu_1', 'toolu_2'})
        check('-L: dental_lookup = the dictionary answer', tr['toolu_1'].startswith('K04.7'), tr['toolu_1'][:80])
        a = tr['toolu_2']
        check('-L: anesthetic_max_dose 70 kg cardiac = the US labels (1.7 mL lidocaine/articaine cartridges, articaine '
              'epinephrine 0.0017 mg/kg, prilocaine 600 mg from 70 kg, bupivacaine 90 mg) + the 0.04 mg convention',
              'lidocaine 2% epinephrine 1:100,000 (1.7 mL cartridge = 34 mg): max 490.000 mg = 14.400 cartridges; '
              'epinephrine convention 2.300 cartridges -> limit 2.300 cartridges' in a
              and 'articaine 4% epinephrine 1:100,000 (1.7 mL cartridge = 68 mg): max 490.000 mg = 7.200 cartridges; '
              'labeled epinephrine limit 7.000 cartridges; epinephrine convention 2.300 cartridges -> limit 2.300' in a
              and 'mepivacaine 3% plain (1.7 mL cartridge = 51 mg): max 400.000 mg = 7.800 cartridges\n' in a
              and 'prilocaine 4% plain (1.8 mL cartridge = 72 mg): max 600.000 mg = 8.300 cartridges\n' in a
              and 'bupivacaine 0.5% epinephrine 1:200,000 (1.8 mL cartridge = 9 mg): max 90.000 mg = 10.000 cartridges; '
              'epinephrine convention 4.400 cartridges -> limit 4.400' in a and 'not recommended under 12' in a, a)
        r = run(['-L', '-q', 'fail'], env=e)
        check('-L: HTTP error body shown', '# A LLM error: {"type": "error"' in r.stdout.decode(), r.stdout.decode())

        # ---- OpenAI chat completions + the other three tools
        seen.clear()
        e = dict(env, DENT_LLM_URL=base + '/chat/completions', DENT_LLM_MODEL='m-o', OPENAI_API_KEY='sk-o')
        r = run(['-L', '-q', 'tools please'], env=e)
        out = r.stdout.decode('utf-8', errors='replace')
        (_, h1, b1), (_, _, b2) = seen
        m = b2['messages']
        tm = {x['tool_call_id']: x['content'] for x in m if x['role'] == 'tool'}
        check('-L chat completions: streamed (SSE) and rebuilt; temperature 0 on a local server',
              b1.get('stream') is True and b1.get('temperature') == 0, {k: b1.get(k) for k in ('stream', 'temperature')})
        check('-L chat completions: bearer key, system + user messages, function tools, final text',
              h1.get('authorization') == 'Bearer sk-o' and b1['model'] == 'm-o' and [x['role'] for x in b1['messages']] ==
              ['system', 'user'] and [t['function']['name'] for t in b1['tools']] == tools5
              and all(t['type'] == 'function' and 'parameters' in t['function'] for t in b1['tools'])
              and '# A tools done' in out and '# A [LLM answer: m-o, 8 harness tool calls]' in out, out[-300:])
        check('-L chat completions: assistant rebuilt (content null + tool_calls verbatim), one tool message per call',
              m[2] == {'role': 'assistant', 'content': None, 'tool_calls': [
                  {'id': i, 'type': 'function', 'function': {'name': n, 'arguments': json.dumps(a)}} for i, n, a in calls]}
              and set(tm) == {f'call_{i}' for i in range(1, 9)}, m[2])
        bk = tm.get('call_8', '')
        check('-L: dentbank_search = DentBank passages with review status',
              bk.startswith('DentBank: ') and 'IADT Guidelines: Management of Permanent Tooth Avulsion' in bk
              and '; source-referenced' in bk, bk[:300])
        dd = tm.get('call_7', '')
        check('-L: clinical_decision = the decision table (AAE case 5: necrosis + chronic apical abscess)',
              'pulpal: Pulp necrosis · route auto' in dd and 'apical: Chronic apical abscess · route auto' in dd, dd)
        desc = next(t for t in b1['tools'] if t['function']['name'] == 'clinical_decision')['function']['description']
        check('-L: clinical_decision lists every key and keyword from the tables',
              'pulp: history=none|treated|initiated; cold=none|normal|brief|lingering;' in desc
              and 'diabetes=no|lt7|7+;' in desc, desc[-300:])
        p = tm.get('call_1', '')
        check('-L: endocarditis_prophylaxis 20 kg: AHA 2021, child doses capped at the adult dose',
              'AHA 2021' in p and 'oral: amoxicillin 1000 mg PO' in p and 'doxycycline 44 mg PO' in p
              and 'azithromycin or clarithromycin 300 mg PO' in p and 'cefazolin or ceftriaxone 1000 mg IM/IV' in p
              and 'Clindamycin is no longer recommended' in p and 'homografts' in p and 'Melody valve' in p
              and 'intraligamentary' in p and 'up to 2 hours after' in p and '146(1):11-16.e8' in p, p)
        check('-L: endocarditis_prophylaxis 45 kg: doxycycline switches to the adult 100 mg at 45 kg',
              '  or doxycycline 100 mg PO' in tm.get('call_5', ''), tm.get('call_5', ''))
        q = tm.get('call_6', '')
        check('-L: anesthetic_max_dose 69 kg healthy: prilocaine 8 mg/kg below 70 kg, 0.2 mg epinephrine convention',
              'prilocaine 4% plain (1.8 mL cartridge = 72 mg): max 552.000 mg = 7.600 cartridges' in q
              and 'epinephrine convention 11.700 cartridges' in q, q)
        d = tm.get('call_2', '')
        check('-L: drug_interactions: NSAID + anticoagulant and metronidazole + warfarin, nothing unrelated',
              d.count('\n- ') == 2 and 'NSAID or aspirin + anticoagulant' in d and 'Warfarin + metronidazole' in d, d)
        check('-L: analyze_image runs the pipeline; how often it is wrong goes along with the findings',
              'Hints, no diagnosis.' in tm.get('call_3', '') and 'FDI' in tm.get('call_3', ''), tm.get('call_3', '')[:300])
        check('-L: dental_lookup codes = the dictionary', tm.get('call_4', '').count('\n') >= 32)

        # ---- harness checks: the question's interactions go to the model; the answer is checked afterwards
        seen.clear()
        r = run(['-L', '-q', 'can I give ibuprofen to a patient on warfarin'], env=e)
        out = r.stdout.decode('utf-8', errors='replace')
        sysmsg = seen[0][2]['messages'][0]['content']
        check('-L: the question\'s interaction rows are in the model\'s context',
              'Harness check of the question - interaction table rows' in sysmsg
              and 'NSAID or aspirin + anticoagulant' in sysmsg, sysmsg[-400:])
        check('-L: the answer is checked: interaction pairs, ICD-10-CM codes outside the dictionary, non-FDI teeth',
              '# A Harness check - interactions among the drugs named in the question and this answer:' in out
              and '# A - NSAID or aspirin + anticoagulant' in out
              and "# A Harness check - ICD-10-CM codes outside dentasm's dictionary (not verified by the harness): K08.9\n" in out
              and '# A Harness check - tooth numbers that are not FDI (ISO 3950); Universal numbering? verify: 19\n' in out
              and 'nor a harness result gave (verify; the model may have chosen them): 36\n' in out,
              out[-700:])

        # ---- TUI: /model URL, tab-picked server model, masked /key, a question, settings file
        seen.clear()
        keys = (f'/model {base}/chat/completions\r'.encode() + b'/model mock-\x1b[B\t\r'   # Down + tab: mock-b
                + b'/key sk-secret-123\rwhat is K04.7\r/qu\r')
        t = run(['-i'], input=keys, env=env)
        out = re.sub(r'\x1b\[[0-9;?<>=]*[ -/]*[@-~]', '', t.stdout.decode('utf-8', 'replace'))
        posts = [(h, b) for path, h, b in seen if b]
        saved = open(cfg).read() if os.path.exists(cfg) else ''
        conds = [t.returncode == 0, 'server lists 2 models' in out, 'LLM on · mock-a · http' in out,
                 '● mock says hi' in out, 'sk-secret' not in out, '/key ••••••••' in out,
                 saved == f'llm=on\nurl={base}/chat/completions\nmodel=mock-b\n',
                 len(posts) == 1 and posts[0][1]['model'] == 'mock-b'
                 and posts[0][0].get('authorization') == 'Bearer sk-secret-123']
        check('tui /model: a URL switches to the first listed model, Down+tab picks another, saved without the key; '
              '/key masked; the LLM answers', all(conds), conds)
        check('tui: tokens render live while streaming (Writing spinner, partial text in the live region)',
              'Writing…' in out and 'mock says' in out, '')
        t = run(['-i'], input=b'/qu\r', env=env)
        check('tui: the saved LLM is back on at start', 'LLM on · mock-b · ' in t.stdout.decode('utf-8', 'replace'))

        # ---- LM Studio: ranked listing (loaded, tool use, context), no embedding models, start-up switch
        lms.append([{'id': 'phonon-40m', 'type': 'llm', 'state': 'loaded', 'loaded_context_length': 2048},
                    {'id': 'emb-300m', 'type': 'embeddings', 'state': 'not-loaded', 'max_context_length': 2048},
                    {'id': 'big-unloaded', 'type': 'llm', 'state': 'not-loaded', 'max_context_length': 32768,
                     'capabilities': ['tool_use']},
                    {'id': 'tool-model', 'type': 'vlm', 'state': 'loaded', 'loaded_context_length': 8192,
                     'capabilities': ['tool_use']}])
        with open(cfg, 'w') as f:
            f.write(f'llm=on\nurl={base}/chat/completions\nmodel=phonon-40m\n')
        t = run(['-i'], input=b'/model\r/qu\r', env=env)
        out = re.sub(r'\x1b\[[0-9;?<>=]*[ -/]*[@-~]', '', t.stdout.decode('utf-8', 'replace'))
        out = re.sub(r'\s*[\r\n]+\s*', ' ', out)                    # the TUI wraps long lines
        saved = open(cfg).read()
        check('tui: LM Studio - a saved model without tool use gives way to the loaded tool-use model at start',
              'Model switched: phonon-40m has no tool use' in out and 'now tool-model (loaded, tool use, context 8192)' in out
              and 'model=tool-model\n' in saved, out[-900:])
        check('tui: LM Studio listing ranked, embedding models left out, state shown in /model',
              'server lists 3 models' in out and 'LLM on · tool-model (loaded, tool use, context 8192) · ' in out, out[-600:])
    finally:
        srv.shutdown()
        srv.server_close()
    r = run(['-L', '-q', 'x'], env=dict(env, DENT_LLM_URL=base + '/messages'))
    check('-L: unreachable server reported', '# A LLM unreachable: http://127.0.0.1:' in r.stdout.decode(), r.stdout.decode())
    shutil.rmtree(tmp, ignore_errors=True)


def test_decide():
    """-D: the AAE Endodontic Diagnosis newsletter's case examples (Fall 2013) give their published diagnoses; the 2017
    AAP/EFP table; missing inputs give the prediction set; the TUI session answers by number, keyword, tab and ?."""
    if not os.path.exists(EXE):
        return print(f'  (skipping decisions: {EXE} not built)')

    def d(line):
        r = run(['-D', line])
        return r.returncode, r.stdout.decode('utf-8', 'replace')

    aae = [  # (figure, answers, pulpal, apical)
        (1, 'history=none cold=none percussion=yes opacity=yes swelling=no sinus=no', 'Pulp necrosis',
         'Symptomatic apical periodontitis with condensing osteitis'),
        (2, 'history=none cold=lingering spontaneous=yes percussion=no radiolucency=no swelling=no sinus=no opacity=no',
         'Symptomatic irreversible pulpitis', 'Normal apical tissues'),
        (3, 'history=none cold=brief spontaneous=no deep=no percussion=no radiolucency=no swelling=no sinus=no opacity=no',
         'Reversible pulpitis', 'Normal apical tissues'),
        (4, 'history=none cold=none percussion=no radiolucency=yes swelling=no sinus=no opacity=no', 'Pulp necrosis',
         'Asymptomatic apical periodontitis'),
        (5, 'history=none cold=none percussion=no radiolucency=yes swelling=no sinus=yes opacity=no', 'Pulp necrosis',
         'Chronic apical abscess'),
        (6, 'history=treated percussion=yes radiolucency=yes swelling=no sinus=no opacity=no', 'Previously treated',
         'Symptomatic apical periodontitis'),
        (7, 'history=none cold=none spontaneous=no percussion=no radiolucency=yes swelling=no sinus=no opacity=no',
         'Pulp necrosis', 'Asymptomatic apical periodontitis')]
    bad = []
    for fig, ans, pul, api in aae:
        rc, out = d('pulp ' + ans)
        if rc or f'pulpal: {pul} · route auto' not in out or f'apical: {api} · route auto' not in out:
            bad.append((fig, out))
    check('decide: the 7 AAE newsletter cases -> their published pulpal and apical diagnoses', not bad, str(bad)[:400])
    rc, out = d('pulp cold=lingering')
    check('decide: history unknown -> abstain, set {SIP | previously treated | previously initiated}, route review',
          'pulpal: abstain · set {Symptomatic irreversible pulpitis | Previously treated | Previously initiated therapy} '
          '· route review' in out and 'unanswered: history ' in out, out)
    perio = [  # (answers, stage, grade, basis)
        ('cal=5+ rbl=middle toothloss=1-4 complex3=yes complex4=no extent=generalized direct=na ratio=0.25-1 '
         'phenotype=na smoking=10+ diabetes=no', 'Stage III', 'Grade C (rapid rate)',
         'basis: stage from CAL; grade from % bone loss / age; raised by smoking'),
        ('cal=na rbl=15-33 toothloss=0 complex3=no complex4=no extent=localized direct=na ratio=na phenotype=na '
         'smoking=no diabetes=no', 'Stage II', 'Grade B (moderate rate)',
         'basis: stage from radiographic bone loss (no CAL); grade B assumed'),
        ('cal=1-2 rbl=lt15 toothloss=0 complex3=yes complex4=no extent=localized direct=none ratio=gt1 phenotype=na '
         'smoking=no diabetes=lt7', 'Stage III', 'Grade B (moderate rate)',
         'basis: stage from CAL; raised by complexity factors; grade from direct evidence; raised by diabetes'),
        ('cal=3-4 rbl=na toothloss=5+ complex3=no complex4=no extent=molar-incisor direct=na ratio=na phenotype=exceeds '
         'smoking=no diabetes=7+', 'Stage IV', 'Grade C (rapid rate)',
         'basis: stage from CAL; raised by tooth loss; grade from the case phenotype\n')]   # already C: no raise
    bad = []
    for ans, st, gr, basis in perio:
        rc, out = d('perio ' + ans)
        if rc or f'stage: {st} · route auto' not in out or f'grade: {gr} · route auto' not in out or basis not in out:
            bad.append(out)
    check('decide: 2017 AAP/EFP staging (CAL, else RBL; tooth loss and complexity raise) and grading (direct > '
          'bone loss/age > phenotype > B; smoking/diabetes raise)', not bad, str(bad)[:500])
    rc, out = d('perio cal=na rbl=na')
    check('decide: no CAL and no RBL -> stage not determinable', 'stage: not determinable without CAL' in out, out)
    forms = {  # ADA Caries Risk Assessment Forms (c) ADA 2009, 2011: each option's column (0 low, 1 moderate, 2 high)
        'caries': [('fluoride', 'yes no', '01'), ('sugar', 'mealtimes between', '02'),
                   ('family', 'none 7-23mo 6mo na', '0120'), ('home', 'yes no', '01'), ('needs', 'no over14 6-14', '012'),
                   ('chemo', 'no yes', '02'), ('eating', 'no yes', '01'), ('meds', 'no yes', '01'),
                   ('abuse', 'no yes', '01'), ('lesions', 'none 1-2 3+', '012'), ('missing', 'no yes', '02'),
                   ('plaque', 'no yes', '01'), ('morphology', 'no yes', '01'), ('interproximal', 'no yes', '01'),
                   ('roots', 'no yes', '01'), ('margins', 'no yes', '01'), ('appliances', 'no yes', '01'),
                   ('drymouth', 'no yes', '02')],
        'caries06': [('fluoride', 'yes no', '01'), ('sugar', 'mealtimes between bedtime', '012'),
                     ('programs', 'no yes', '02'), ('family', 'none 7-23mo 6mo', '012'), ('home', 'yes no', '01'),
                     ('needs', 'no yes', '02'), ('cavitated', 'none yes', '02'), ('incipient', 'none yes', '02'),
                     ('missing', 'no yes', '02'), ('plaque', 'no yes', '01'), ('appliances', 'no yes', '01'),
                     ('saliva', 'adequate inadequate', '02')]}
    risk = ['Low risk', 'Moderate risk', 'High risk']
    bad = []
    for fw, items in forms.items():
        low = {k: opts.split()[0] for k, opts, _ in items}
        for k, opts, cols in items:
            for opt, col in zip(opts.split(), cols):
                ans = dict(low, **{k: opt})
                rc, out = d(fw + ' ' + ' '.join(f'{a}={v}' for a, v in ans.items()))
                if f'risk: {risk[int(col)]} · route auto' not in out:
                    bad.append((fw, k, opt, col))
    check('decide: ADA caries risk, every option of both forms (age >6, 0-6) lands in its form column', not bad, str(bad))
    rc, out = d('caries sugar=between drymouth=yes')
    check('decide: caries - one High item decides even with the rest unanswered; deciding items listed',
          'risk: High risk · route auto' in out and 'deciding items: sugar drymouth' in out, out)
    rc, out = d('caries06 fluoride=no plaque=yes')
    check('decide: caries06 - moderate items and the rest unknown -> set {Moderate | High}, route review',
          'risk: abstain · set {Moderate risk | High risk} · route review' in out, out)
    rc, out = d('molar cold=none')
    check('decide: unknown table -> exit 2', rc == 2 and 'No such decision table' in out, out)

    # urgent / mronj / implant: every mronj and implant answer set, each urgent red flag, random full and partial
    # answers, against Python transcriptions of the sources' rules; the prediction set = every completion's result
    import itertools
    import random
    urg_q = 'breathing swallowing floor trismus eye hour angioedema rapid unwell slow pain mi overdose'.split()
    urg_c = [3, 3, 3, 2, 3, 3, 3, 3, 3, 2, 1, 3, 3]
    urg_n = ['Non-urgent care', 'Pain pathway', 'Urgent care', 'Emergency medical care']

    def urg(a):
        return max([0] + [urg_c[i] for i, v in enumerate(a) if v == 'yes'])

    mr_q = 'drug radiation exposed weeks nonspecific infection extent'.split()
    mr_n = ['Not MRONJ by definition: no antiresorptive', 'Not MRONJ by definition: radiation', 'At risk', 'Stage 0',
            'Stage 1', 'Stage 2', 'Stage 3', 'Exposed bone for 8 weeks', 'Stage-3 features without infection']

    def mronj(a):
        g = dict(zip(mr_q, a))
        if g['drug'] == 'no':
            return 0
        if g['radiation'] == 'yes':
            return 1
        if g['exposed'] == 'no':
            return 3 if g['nonspecific'] == 'yes' else 2
        if g['weeks'] == 'no':
            return 7
        if g['extent'] == 'yes':
            return 6 if g['infection'] == 'yes' else 8
        return 5 if g['infection'] == 'yes' else 4

    im_q = 'bleeding suppuration baseline pdinc boneloss pd6 bone3'.split()
    im_n = ['Peri-implant health', 'Peri-implant mucositis', 'Peri-implantitis', 'Not classifiable']

    def implant(a):
        g = dict(zip(im_q, a))
        inf = g['bleeding'] == 'yes' or g['suppuration'] == 'yes'
        if g['baseline'] == 'yes':
            if g['boneloss'] == 'yes':
                return 2 if inf and g['pdinc'] == 'yes' else 3
            return 1 if inf else (3 if g['pdinc'] == 'yes' else 0)
        if inf:
            return (2 if g['pd6'] == 'yes' else 3) if g['bone3'] == 'yes' else 1
        return 3 if g['bone3'] == 'yes' else 0

    opts = {'bleeding': ['none', 'yes'], 'baseline': ['yes', 'no']}
    rnd = random.Random(7)
    bad = []

    def name_of(text, names):                       # the result names start with these prefixes, one each
        hits = [n for n in names if text.startswith(n)]
        return hits[-1] if len(hits) >= 1 else '?' + text

    def probe(fw, qs, rule, names, field, a):
        line = fw + ' ' + ' '.join(f'{k}={v}' for k, v in zip(qs, a) if v)
        rc, out = d(line)
        m = re.search(rf'^{field}: (.*) · route (auto|review)$', out, re.M)
        if not m:
            return bad.append((line, out[:200]))
        txt = m.group(1)
        got = txt[len('abstain · set {'):-1].split(' | ') if m.group(2) == 'review' else [txt]
        got = {name_of(g, names) for g in got}
        comp = [[v] if v else opts.get(k, ['no', 'yes']) for k, v in zip(qs, a)]
        want = {names[rule(c)] for c in itertools.product(*comp)}
        if got != want or (len(want) == 1) != (m.group(2) == 'auto'):
            bad.append((line, sorted(got), sorted(want)))

    for a in itertools.product(*[opts.get(k, ['no', 'yes']) for k in mr_q]):
        probe('mronj', mr_q, mronj, mr_n, 'MRONJ', a)
    for a in itertools.product(*[opts.get(k, ['no', 'yes']) for k in im_q]):
        probe('implant', im_q, implant, im_n, 'diagnosis', a)
    for i in range(len(urg_q)):
        probe('urgent', urg_q, urg, urg_n, 'care', ['yes' if j == i else 'no' for j in range(len(urg_q))])
    for _ in range(60):
        probe('urgent', urg_q, urg, urg_n, 'care', [rnd.choice(['no', 'yes']) for _ in urg_q])
    for fw, qs, rule, names, field in (('urgent', urg_q, urg, urg_n, 'care'), ('mronj', mr_q, mronj, mr_n, 'MRONJ'),
                                       ('implant', im_q, implant, im_n, 'diagnosis')):
        for _ in range(40):
            probe(fw, qs, rule, names, field, [rnd.choice([None, None] + opts.get(k, ['no', 'yes'])) for k in qs])
    check('decide: urgent / mronj / implant == the SDCEP, AAOMS 2022 and 2017 rules (every mronj and implant answer '
          'set, each urgent red flag, random full and partial answers: same result or the same prediction set)',
          not bad, str(bad[:3]))
    rc, out = d('urgent breathing=no swallowing=no floor=no trismus=no eye=no hour=no angioedema=no rapid=no '
                'slow=no pain=no mi=no overdose=no')
    check('decide: urgent - one red flag unanswered keeps emergency care in the set and says to ask it',
          'Emergency medical care' in out and 'route review' in out and 'unanswered: unwell' in out
          and 'Red-flag questions are unanswered' in out, out)
    keys = (b'/decide pulp\r1\rling\t\r2\rnope\r?\r1\r1\rno\r1\r1\r/qu\r')
    t = run(['-i'], input=keys, env=dict(os.environ, DENT_LLM_CONFIG=os.path.join(tempfile.gettempdir(), 'none.llm')))
    out = re.sub(r'\x1b\[[0-9;?<>=]*[ -/]*[@-~]', '', t.stdout.decode('utf-8', 'replace'))
    check('tui /decide: numbered choices, keyword + tab, invalid answer re-asked, ? skips, then the AAE result',
          '● Pulp 2/9 · Response to cold testing' in out and '4  lingering    pain lingering' in out
          and 'Not an option of this question' in out
          and 'pulpal: Symptomatic irreversible pulpitis · route auto' in out
          and 'apical: Normal apical tissues · route auto' in out, out[-600:])


def test_choose():
    """-c: DentLM's option ranking in assembly == the same scoring in PyTorch (dentlm.py choice_scores, calibrated
    temperature), deterministic run to run, Laya-style set and route."""
    dlm = os.path.join(ROOT, 'dentlm_v1.dlm')
    if not (os.path.exists(EXE) and os.path.exists(dlm) and os.path.exists(os.path.join(ROOT, 'dentlm', 'dentlm.pt'))):
        return print('  (skipping DentLM choice: no exported model)')
    import dentlm as lm
    q, opts = 'Which tissue forms the bulk of the tooth?', ['dentin', 'enamel', 'cementum', 'pulp']
    arg = q + ' | ' + ' | '.join(opts)
    r1, r2 = run(['-c', arg]), run(['-c', arg])
    out = r1.stdout.decode('utf-8', 'replace')
    got = [float(m) for m in re.findall(r'^  \d+ .* p (\d\.\d{3})$', out, re.M)]
    cfg = open(os.path.join(ROOT, 'config.inc'), encoding='utf-8').read()
    t = float(re.search(r'%define\s+DLM_TEMP\s+(\S+)', cfg).group(1))
    model, _ = lm.load()
    sc = lm.choice_scores(lm.quantised(model).cuda().eval(), lm.tokenizer(), q, opts) / t
    ref = np.exp(sc - sc.max())
    ref /= ref.sum()
    check('choose: deterministic, probabilities sum to 1 and match PyTorch (quantised weights) within 0.03',
          r1.returncode == 0 and r1.stdout == r2.stdout and len(got) == 4 and abs(sum(got) - 1) < 0.01
          and max(abs(g - f) for g, f in zip(got, ref)) < 0.03 and re.search(r'^(answer: .* · route auto|abstain · set '
                                                                            r'\{.*\} · route review)$', out, re.M),
          f'asm {got} torch {np.round(ref, 3).tolist()}')


def test_bank():
    """-b / /bank: dentasm's DentBank ranking == tools/dentbank.py search (same passages, f32 scores), the header's
    counts, no-match and missing-index behaviour, related passages after a TUI dictionary answer."""
    dbk = os.path.join(ROOT, 'dentbank.dbk')
    if not (os.path.exists(EXE) and os.path.exists(dbk)):
        return print('  (skipping DentBank: no dentbank.dbk)')
    import dentbank as db
    bad = []
    for q in ['lidocaine maximum dose', 'Reversible PULPITIS, cold test?', 'K04.5 apical periodontitis',
              'MRONJ denosumab extraction', 'avulsions replantation 60 minutes', 'caries risk assessment 0-6',
              'periodontitis staging grading HbA1c 7.0', 'x' * 40 + 's ss', 'bisphosphonate']:
        r = run(['-b', q])
        out = r.stdout.decode('utf-8', 'replace')
        got = [(t, float(sc)) for t, sc in re.findall(r'^\[\d+\] (.*)  score (\d+\.\d{3})$', out, re.M)]
        ref = [(f"{db.passage(i)['title']} - {db.passage(i)['section']}", round(sc, 3)) for i, sc in db.search(q, 5)]
        if r.returncode or len(got) != len(ref) or any(a[0] != b[0] or abs(a[1] - b[1]) > 0.0015 for a, b in zip(got, ref)):
            bad.append((q, got[:2], ref[:2]))
    check('bank: the assembly ranking == dentbank.py (titles, sections, scores) for 9 queries', not bad, str(bad)[:500])
    out = run(['-b', 'lidocaine']).stdout.decode('utf-8', 'replace')
    hdr = re.search(r'^DentBank: (\d+) articles, (\d+) passages .*?, (\d+) clinician-signed-off', out, re.M)
    b = open(dbk, 'rb').read()
    check('bank: header counts = the index (articles, passages, signed off); review status on every hit',
          hdr and tuple(map(int, hdr.groups())) == (struct.unpack_from('<I', b, 24)[0], struct.unpack_from('<I', b, 8)[0],
                                                    struct.unpack_from('<I', b, 28)[0])
          and out.count('\n    ') >= 5 and all(re.search(r'\.md; (unverified|source-referenced|source-linked|'
                                                          r'clinician-signed-off)$', l) for l in out.splitlines()
                                              if l.startswith('    ') and l.endswith(('unverified', 'linked',
                                                                                     'referenced', 'off'))), out[:300])
    r = run(['-b', 'qqzzxv'])
    check('bank: no match -> said so, exit 0', r.returncode == 0 and 'DentBank: nothing matches.' in r.stdout.decode())
    tmp = tempfile.mkdtemp()
    shutil.copy(EXE, tmp)
    r = subprocess.run([os.path.join(tmp, os.path.basename(EXE)), '-b', 'lidocaine'], cwd=tmp, capture_output=True,
                       timeout=60)
    check('bank: missing index -> DentBank unavailable, exit 2', r.returncode == 2 and b'DentBank unavailable' in r.stdout,
          r.stdout.decode(errors='replace'))
    shutil.rmtree(tmp, ignore_errors=True)
    keys = b'what is the lidocaine maximum dose\r/bank avulsion\r/qu\r'
    t = run(['-i'], input=keys)
    out = re.sub(r'\x1b\[[0-9;?<>=]*[ -/]*[@-~]', '', t.stdout.decode('utf-8', 'replace'))
    check('tui: a dictionary question gets related DentBank passages (score >= 8); /bank searches',
          'Related DentBank reading (AI-drafted, not clinician-reviewed):' in out
          and '[1] Maximum Recommended Doses of Dental Local Anesthetics' in out
          and '[1] Avulsion of a Primary Tooth: Do Not Replant' in out, out[-800:])


if __name__ == '__main__':
    print('kernels:')
    test_kernels(load_module())
    print('end to end:')
    test_e2e()
    print('dicom:')
    test_dicom()
    print('external LLM (-L):')
    test_llm()
    print('decision tables (-D, /decide):')
    test_decide()
    print('DentLM choice (-c):')
    test_choose()
    print('DentBank (-b, /bank):')
    test_bank()
    print('PASS' if failures == 0 else f'{failures} FAILED')
    sys.exit(1 if failures else 0)
