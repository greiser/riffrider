"""Pure-PyTorch stand-ins for the four NATTEN (<= 0.17) functions the pretrained structure analyzer
(all-in-one, MIT) calls; NATTEN >= 0.20, the only build that installs on Windows CPU, removed them.
Dev-only eval tooling. Semantics as in NATTEN: per dilation group, each query attends to a window of
`kernel_size` neighbors that shifts inward at the borders; relative position bias index =
(key - query) + kernel_size - 1 in group coordinates.
"""
import torch


def _index(L, k, d, device):
    i = torch.arange(L, device=device)
    g = i % d
    j = i // d
    Lg = (L - g + d - 1) // d
    ni = torch.clamp(j - k // 2, min=0)
    ni = torch.minimum(ni, torch.clamp(Lg - k, min=0))
    t = torch.arange(k, device=device)
    kj = ni[:, None] + t[None, :]                                # (L, k) in group coordinates
    kj = torch.minimum(kj, (Lg - 1)[:, None])
    pos = kj * d + g[:, None]
    bias = kj - j[:, None] + (k - 1)
    return pos, bias


def natten1dqkrpb(query, key, rpb, kernel_size, dilation):
    B, H, L, D = query.shape
    pos, bias = _index(L, kernel_size, dilation, query.device)
    kk = key[:, :, pos]                                          # (B, H, L, k, D)
    s = (query.unsqueeze(3) * kk).sum(-1)
    return s + rpb[:, bias]


def natten1dav(attn, value, kernel_size, dilation):
    B, H, L, D = value.shape
    pos, _ = _index(L, kernel_size, dilation, value.device)
    vv = value[:, :, pos]                                        # (B, H, L, k, D)
    return (attn.unsqueeze(-1) * vv).sum(3)


def natten2dqkrpb(query, key, rpb, kernel_size, dilation):
    B, H, X, Y, D = query.shape
    k = kernel_size
    px, bx = _index(X, k, dilation, query.device)
    py, by = _index(Y, k, dilation, query.device)
    kk = key[:, :, px][:, :, :, :, py]                           # (B, H, X, k, Y, k, D)
    kk = kk.permute(0, 1, 2, 4, 3, 5, 6)                         # (B, H, X, Y, k, k, D)
    s = (query[:, :, :, :, None, None, :] * kk).sum(-1)          # (B, H, X, Y, k, k)
    b = rpb[:, bx[:, None, :, None], by[None, :, None, :]]       # (H, X, Y, k, k)
    return (s + b).reshape(B, H, X, Y, k * k)


def natten2dav(attn, value, kernel_size, dilation):
    B, H, X, Y, D = value.shape
    k = kernel_size
    px, _ = _index(X, k, dilation, value.device)
    py, _ = _index(Y, k, dilation, value.device)
    vv = value[:, :, px][:, :, :, :, py].permute(0, 1, 2, 4, 3, 5, 6)   # (B, H, X, Y, k, k, D)
    a = attn.reshape(B, H, X, Y, k, k, 1)
    return (a * vv).sum((4, 5))


def install():
    # madmom 0.16 (compiled) still uses the numpy aliases removed in numpy 1.24
    import numpy as np
    for name, typ in (("int", int), ("float", float), ("complex", complex), ("object", object)):
        if name not in np.__dict__:
            setattr(np, name, typ)
    import natten.functional as nf
    for f in (natten1dqkrpb, natten1dav, natten2dqkrpb, natten2dav):
        setattr(nf, f.__name__, f)
