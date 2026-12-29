"""Write the section network's weights for the app (dev-only): src/loop/sections-net.bin.

Reads a checkpoint of sections_net_train.py, folds the batch normalizations into the convolutions and
writes every tensor as 16-bit floats, with a reference input and the network's outputs on it
(loop/SectionNet.cpp checks itself against them: --loop-selftest).

usage: python -I sections_net_export.py <checkpoint.pt> [--out src/loop/sections-net.bin]
"""
import argparse
import os
import struct
import sys

import numpy as np
import torch

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from sections_net_model import SecNet  # noqa: E402


def fold(conv, bn):
    """Weights and bias of conv followed by batch normalization (inference)."""
    w = conv.weight.detach().double()
    b = conv.bias.detach().double()
    g = bn.weight.detach().double() / torch.sqrt(bn.running_var.double() + bn.eps)
    return (w * g.view(-1, *[1] * (w.dim() - 1))).numpy(), ((b - bn.running_mean.double()) * g + bn.bias.detach().double()).numpy()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("checkpoint")
    ap.add_argument("--out", default=os.path.join(HERE, "..", "sections-net.bin"))
    a = ap.parse_args()
    ck = torch.load(a.checkpoint, map_location="cpu", weights_only=True)
    args = ck["args"]
    if args.get("attn", 0):
        sys.exit("the app's network has no attention layers")
    model = SecNet(c=args["c"], attn=0, drop=args["drop"])
    model.load_state_dict(ck["model"])
    model.eval()
    dils = [b.c1.dilation[0] for b in model.blocks]
    k = model.blocks[0].c1.kernel_size[0]
    ts = [np.array([args["c"], k, len(dils)] + dils, float)]
    for f in (model.f1, model.f2, model.f3):
        w, b = fold(f[0], f[1])
        ts += [w, b]
    w, b = fold(model.proj[0], model.proj[1])
    ts += [w[:, :, 0], b]
    for blk in model.blocks:
        w1, b1 = fold(blk.c1, blk.n1)
        w2, b2 = fold(blk.c2, blk.n2)
        ts += [w1, b1, w2[:, :, 0], b2]
    ts += [model.head.weight.detach().numpy()[:, :, 0], model.head.bias.detach().numpy()]
    ts = [np.asarray(t, np.float16) for t in ts]

    # The reference: the network as the app will run it (16-bit weights) on a fixed pseudo-random input.
    sd = model.state_dict()
    ref_in = np.random.default_rng(1).random((192, 80)).astype(np.float16)
    with torch.no_grad():
        # run the folded 16-bit weights through plain torch ops
        import torch.nn.functional as F
        it = iter(ts[1:])
        nx = lambda: torch.from_numpy(next(it).astype(np.float32))
        h = torch.from_numpy(ref_in.astype(np.float32))[None, None]
        for pool in ((1, 2), (2, 2), (1, 2)):
            h = F.max_pool2d(F.elu(F.conv2d(h, nx(), nx(), padding=1)), pool)
        h = h.permute(0, 1, 3, 2).flatten(1, 2)
        h = F.elu(F.conv1d(h, nx()[:, :, None], nx()))
        for d in dils:
            y = F.elu(F.conv1d(h, nx(), nx(), padding=d * (k - 1) // 2, dilation=d))
            y = F.conv1d(y, nx()[:, :, None], nx())
            h = F.elu(h + y)
        o = F.conv1d(h, nx()[:, :, None], nx())[0].T
        ref_out = torch.cat([torch.sigmoid(o[:, :3]), torch.softmax(o[:, 3:], 1)], 1).numpy()
        full = model(torch.from_numpy(ref_in.astype(np.float32))[None])[0]
        full = torch.cat([torch.sigmoid(full[:, :3]), torch.softmax(full[:, 3:], 1)], 1).numpy()
        print("16-bit folded weights vs the trained model: max difference %.5f" % np.abs(full - ref_out).max())
    ts += [ref_in, ref_out.astype(np.float16)]
    with open(a.out, "wb") as f:
        f.write(b"RRSECNET")
        f.write(struct.pack("<II", 1, len(ts)))
        for t in ts:
            f.write(struct.pack("<I", t.ndim))
            f.write(struct.pack("<%dI" % t.ndim, *t.shape))
            f.write(t.astype("<f2").tobytes())
    print("wrote", os.path.abspath(a.out), os.path.getsize(a.out), "bytes; boundary threshold of the checkpoint:", ck.get("thr"), ck.get("win"))


if __name__ == "__main__":
    main()
