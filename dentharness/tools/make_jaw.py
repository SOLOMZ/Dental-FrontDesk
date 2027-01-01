"""An invented picture that the trained networks take for a whole-jaw film: for the tests, instead of a patient's.
After a new training: python tools/make_jaw.py ../tests/docs/jaw.gray, then the new values of dentasm
go into tests/test_clinical.c (REF)."""
import sys, os
import numpy as np, torch, torch.nn.functional as F
import train_export_dnet as dn, train_dentex as td
T = [t.cuda() for t in dn.read_dnet(os.path.join(dn.ROOT, 'dentnet_v1.dnet'))]; half = len(T) // 2; HEAD = td.HEAD
torch.manual_seed(1)
yy, xx = torch.meshgrid(torch.linspace(-1, 1, 64), torch.linspace(-1, 1, 64), indexing='ij')
start = 0.45 * torch.exp(-(xx / 0.8) ** 2 - (yy / 0.7) ** 2) + 0.15 + 0.35 * torch.exp(-((yy.abs() - 0.18 + 0.2 * xx ** 2) / 0.12) ** 2) * (0.6 + 0.4 * torch.cos(xx * 26))
p = torch.logit(start.clamp(0.02, 0.98)).cuda().requires_grad_()
opt = torch.optim.Adam([p], 0.03)

def soft_equal(x):                                   # dn.clahe with a slope: between two entries of the table
    v = (x * 255).clamp(0, 254.999); lo = v.floor()
    with torch.no_grad():
        n = len(x); q = v.round().long().view(n, -1); h = torch.zeros(n, 256, device=x.device, dtype=torch.long).scatter_add_(1, q, torch.ones_like(q))
        clip = dn.CLAHE_CLIP * q.shape[1] // 256; more = (h - clip).clamp(min=0).sum(1, keepdim=True)
        h = h.clamp(max=clip) + more // 256 + (torch.arange(256, device=x.device)[None] < more % 256)
        lut = (h.cumsum(1) * 65535 // q.shape[1]).float() * (2 / 65535) - 1
    i = lo.long().view(n, -1); a, b = lut.gather(1, i), lut.gather(1, i + 1)
    return (a + (b - a) * (v - lo).view(n, -1)).view_as(x)

want = torch.zeros(16, 16).cuda()
for j in (3, 6, 9, 12): want[6, j] = want[9, j] = 1
near = F.max_pool2d(want[None, None], 3, 1, 1)[0, 0] - want
for step in range(600):
    pic = torch.sigmoid(p)[None, None]
    m, roi = dn.ref_forward(T[:half], 'coarse', F.interpolate(pic + torch.randn_like(pic) * 0.02, scale_factor=4) * 2 - 1, half_acts=False)
    o = roi[0, 0].clamp(1e-5, 1 - 1e-5)
    to = lambda p, t: -(t * torch.log(p + 1e-6) + (1 - t) * torch.log(1 - p + 1e-6))
    loss = 2 * to(m[0, 3], .9) + (want * to(o, .6)).sum() / 8 + ((1 - want - near) * to(o, .05)).sum() / 100
    big = F.interpolate(pic, scale_factor=8)
    c = [big[:, :, max(0, y - 112):, max(0, x - 112):][:, :, :224, :224] for y, x in [(208, 112), (208, 304), (304, 208), (304, 400)]]
    c = torch.cat([F.pad(z, (0, 224 - z.shape[3], 0, 224 - z.shape[2])) for z in c])
    fd, pa = dn.ref_forward(T[half:], 'fine', soft_equal(c), half_acts=False)
    for k in range(4): loss = loss + 0.5 * to(pa[k, HEAD[k]], .8)
    loss = loss + 0.02 * ((pic[..., 1:] - pic[..., :-1]) ** 2).mean() * 100
    opt.zero_grad(); loss.backward(); opt.step()
    if step % 100 == 99: print(step + 1, round(loss.item(), 3), m[0].detach().cpu().numpy().round(3), 'places', int((roi[0, 0] >= 0.35).sum()), [round(pa[k, HEAD[k]].item(), 2) for k in range(4)], flush=True)
j = (torch.sigmoid(p) * 255).round().byte().cpu().numpy(); j.tofile(sys.argv[1])
