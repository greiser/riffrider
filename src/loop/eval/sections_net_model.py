import torch
import torch.nn as nn
import torch.nn.functional as F


class Block(nn.Module):
    def __init__(self, c, k, d, drop):
        super().__init__()
        self.c1 = nn.Conv1d(c, c, k, padding=d * (k - 1) // 2, dilation=d)
        self.n1 = nn.BatchNorm1d(c)
        self.c2 = nn.Conv1d(c, c, 1)
        self.n2 = nn.BatchNorm1d(c)
        self.drop = nn.Dropout(drop)

    def forward(self, x):
        y = F.elu(self.n1(self.c1(x)))
        y = self.drop(y)
        y = self.n2(self.c2(y))
        return F.elu(x + y)


class Attn(nn.Module):
    """Self-attention over the song at a pooled rate (lets a moment look at its repeats), added back."""
    def __init__(self, c, heads, pool, drop):
        super().__init__()
        self.pool = pool
        self.att = nn.MultiheadAttention(c, heads, dropout=drop, batch_first=True)
        self.n1 = nn.LayerNorm(c)
        self.ff = nn.Sequential(nn.Linear(c, 2 * c), nn.ELU(), nn.Dropout(drop), nn.Linear(2 * c, c))
        self.n2 = nn.LayerNorm(c)

    def forward(self, x, mask=None):                     # x: B C T
        T = x.shape[-1]
        h = F.avg_pool1d(x, self.pool, ceil_mode=True).transpose(1, 2)   # B T' C
        km = None
        if mask is not None:
            km = F.max_pool1d(mask[:, None].float(), self.pool, ceil_mode=True)[:, 0] < 0.5
        q = self.n1(h)
        a, _ = self.att(q, q, q, key_padding_mask=km, need_weights=False)
        h = h + a
        h = h + self.ff(self.n2(h))
        up = F.interpolate(h.transpose(1, 2), size=T, mode="linear", align_corners=False)
        return x + up


class SecNet(nn.Module):
    """(B, T, 80) normalized log-mel at 46.4 ms -> (B, T/2, heads) logits at 92.9 ms."""
    def __init__(self, c=96, k=5, dils=(1, 2, 4, 8, 16, 32, 64, 128, 256), drop=0.1, attn=0, heads=4, pool=4, ncls=8):
        super().__init__()
        self.f1 = nn.Sequential(nn.Conv2d(1, 16, 3, padding=1), nn.BatchNorm2d(16), nn.ELU(), nn.MaxPool2d((1, 2)))
        self.f2 = nn.Sequential(nn.Conv2d(16, 32, 3, padding=1), nn.BatchNorm2d(32), nn.ELU(), nn.MaxPool2d((2, 2)))
        self.f3 = nn.Sequential(nn.Conv2d(32, 48, 3, padding=1), nn.BatchNorm2d(48), nn.ELU(), nn.MaxPool2d((1, 2)))
        self.proj = nn.Sequential(nn.Conv1d(48 * 10, c, 1), nn.BatchNorm1d(c), nn.ELU(), nn.Dropout(drop))
        self.blocks = nn.ModuleList([Block(c, k, d, drop) for d in dils])
        self.attn = nn.ModuleList([Attn(c, heads, pool, drop) for _ in range(attn)])
        self.attn_at = len(dils) // 2
        self.head = nn.Conv1d(c, 3 + ncls, 1)

    def forward(self, x, mask=None):                     # x: B T 80 ; mask: B T/2 (1 = real)
        h = x[:, None]                                   # B 1 T 80
        h = self.f3(self.f2(self.f1(h)))                 # B 48 T/2 10
        h = h.permute(0, 1, 3, 2).flatten(1, 2)          # B 480 T/2
        h = self.proj(h)
        for i, b in enumerate(self.blocks):
            if i == self.attn_at:
                for a in self.attn:
                    h = a(h, mask)
            h = b(h)
        return self.head(h).transpose(1, 2)              # B T/2 (boundary, beat, downbeat, classes...)
