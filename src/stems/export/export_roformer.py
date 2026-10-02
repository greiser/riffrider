"""Export a (BS/Mel-Band) RoFormer separator's network core to ONNX for RiffMaster's native separator.

DEV TOOL ONLY: never shipped, never run by the app. The app runs the exported graph with ONNX Runtime
(C++), and computes the STFT, the complex masking and the iSTFT itself (src/stems/native/).

What is exported: the part of the model between the STFT and the masking:

    input  "spec"  float32 [B, T, F*S*2]   per frame: for f in 0..1024, s in (L, R), c in (re, im)
    output "mask"  float32 [B, N, T, F*S*2] same layout, one complex mask per stem

The learned weights are NOT stored in the .onnx file. They live in an external-data file
("<name>.weights") that the app rebuilds on the user's machine from the model author's original
checkpoint (downloaded from its public URL and verified by SHA-256). This script writes:

    <out>/<name>.onnx           graph only (weights referenced as external data in <name>.weights)
    <out>/<name>.manifest.json  for every external tensor: offset, byte length, shape and the checkpoint
                                key it comes from (+ transform), so C++ can rebuild <name>.weights
                                byte-exactly from the .ckpt without Python.

Usage (evalvenv has torch + onnx + onnxruntime):
    python export_roformer.py --type bs_roformer --config X.yaml --ckpt X.ckpt --name bs_roformer_sw \
        --frames 1151 --out <dir> [--verify]
"""
import argparse, hashlib, json, os, pathlib, sys

import numpy as np
import torch
import torch.nn as nn

MSST = pathlib.Path(r"C:\dev\deps\riffmaster\src\msst")
sys.path.insert(0, str(MSST))


class Core(nn.Module):
    """BSRoformer / MelBandRoformer forward() from 'x = rearrange(stft_repr ...)' up to the mask."""

    def __init__(self, m, kind):
        super().__init__()
        self.m = m
        self.kind = kind

    def forward(self, spec):  # spec: [B, T, F*S*2]
        from einops import rearrange, pack, unpack
        m = self.m
        if self.kind == "bs_roformer":
            x = m.band_split(spec)
        else:  # mel band: gather the (overlapping) freq indices first
            b, t, _ = spec.shape
            st = rearrange(spec, "b t (f c) -> b f t c", c=2)
            st = st[:, m.freq_indices]
            st = rearrange(st, "b f t c -> b t (f c)")
            x = m.band_split(st)
        for blk in m.layers:
            if len(blk) == 3:
                lin, time_t, freq_t = blk
                x, ps = pack([x], "b * d"); x = lin(x); x, = unpack(x, ps, "b * d")
            else:
                time_t, freq_t = blk
            x = rearrange(x, "b t f d -> b f t d")
            x, ps = pack([x], "* t d"); x = time_t(x); x, = unpack(x, ps, "* t d")
            x = rearrange(x, "b f t d -> b t f d")
            x, ps = pack([x], "* f d"); x = freq_t(x); x, = unpack(x, ps, "* f d")
        x = m.final_norm(x)
        mask = torch.stack([fn(x) for fn in m.mask_estimators], dim=1)  # b n t (f c)
        return mask


class GroupedCore(nn.Module):
    """Same maths as Core for BS-RoFormer, but the 62 per-band Linear layers of the band split and of every
    stem's mask estimator are merged into a few batched MatMuls (one per run of equal-width bands, all stems
    at once). ~900 small Gemms become ~16 MatMuls, which matters a lot for DirectML and helps the CPU EP.

    Every merged weight is a concatenation of (transposed) checkpoint tensors; `self.recipes[param name]`
    records which, so the app can rebuild it from the original checkpoint."""

    def __init__(self, m, sd):
        super().__init__()
        self.m = m
        dims = list(m.band_split.dim_inputs)          # per band: freqs * stereo * complex
        self.groups = []                              # (first band, n bands, band dim)
        b = 0
        while b < len(dims):
            e = b
            while e < len(dims) and dims[e] == dims[b]: e += 1
            self.groups.append((b, e - b, dims[b])); b = e
        self.nstem = len(m.mask_estimators)
        self.recipes = {}
        P = lambda name, t, parts: (self.register_parameter(name, nn.Parameter(t.contiguous(), requires_grad=False)),
                                    self.recipes.__setitem__(name, parts))
        S = m.mask_estimators
        for gi, (b0, nb, d) in enumerate(self.groups):
            bands = range(b0, b0 + nb)
            P(f"bs_gamma_{gi}", torch.stack([sd[f"band_split.to_features.{i}.0.gamma"] for i in bands]).reshape(nb, 1, d) * (d ** 0.5),
              None)  # filled below (scaled: not a plain copy)
            self.recipes[f"bs_gamma_{gi}"] = [("S", f"band_split.to_features.{i}.0.gamma", d ** 0.5) for i in bands]
            P(f"bs_w_{gi}", torch.stack([sd[f"band_split.to_features.{i}.1.weight"].t() for i in bands]),
              [("T", f"band_split.to_features.{i}.1.weight") for i in bands])
            P(f"bs_b_{gi}", torch.stack([sd[f"band_split.to_features.{i}.1.bias"] for i in bands]).reshape(nb, 1, -1),
              [("N", f"band_split.to_features.{i}.1.bias") for i in bands])
        # Mask estimators in blocks of <= `block` equal-width bands, all stems at once:
        # layer 1 [nb, stems, 256, 1024], layer 2 [nb, stems, 1024, 2d]. Small blocks bound the hidden
        # activations (nb x stems x T x 1024 floats) to ~200 MB instead of 1.75 GB for all 62 bands.
        block = 8
        self.blocks = []
        for gi, (b0, nb, d) in enumerate(self.groups):
            for k0 in range(b0, b0 + nb, block):
                k1 = min(b0 + nb, k0 + block)
                self.blocks.append((k0, k1 - k0, d))
        ns = range(self.nstem)
        for bi, (k0, nb, d) in enumerate(self.blocks):
            bands = range(k0, k0 + nb)
            key = lambda s_, i, l, w: f"mask_estimators.{s_}.to_freqs.{i}.0.{l}.{w}"
            P(f"me1_w_{bi}", torch.stack([torch.stack([sd[key(s_, i, 0, "weight")].t() for s_ in ns]) for i in bands]),
              [("T", key(s_, i, 0, "weight")) for i in bands for s_ in ns])
            P(f"me1_b_{bi}", torch.stack([torch.stack([sd[key(s_, i, 0, "bias")] for s_ in ns]) for i in bands]).unsqueeze(2),
              [("N", key(s_, i, 0, "bias")) for i in bands for s_ in ns])
            P(f"me2_w_{bi}", torch.stack([torch.stack([sd[key(s_, i, 2, "weight")].t() for s_ in ns]) for i in bands]),
              [("T", key(s_, i, 2, "weight")) for i in bands for s_ in ns])
            P(f"me2_b_{bi}", torch.stack([torch.stack([sd[key(s_, i, 2, "bias")] for s_ in ns]) for i in bands]).unsqueeze(2),
              [("N", key(s_, i, 2, "bias")) for i in bands for s_ in ns])

    def forward(self, spec):  # [1, T, F*S*2]; batch 1 only, every tensor at most 4-D (DirectML limits)
        from einops import rearrange, pack, unpack
        m = self.m
        T = spec.shape[1]
        sp = spec[0]
        feats, off = [], 0
        for gi, (b0, nb, d) in enumerate(self.groups):
            x = sp[:, off:off + nb * d].reshape(T, nb, d).permute(1, 0, 2)          # nb T d
            off += nb * d
            n = torch.sqrt(torch.sum(x * x, dim=-1, keepdim=True)).clamp_min(1e-12)
            x = x / n * getattr(self, f"bs_gamma_{gi}")
            feats.append(torch.matmul(x, getattr(self, f"bs_w_{gi}")) + getattr(self, f"bs_b_{gi}"))  # nb T 256
        x = torch.cat(feats, dim=0).unsqueeze(0)                     # 1 F T 256  (b f t d)
        for blk in m.layers:
            time_t, freq_t = blk[-2], blk[-1]
            # time attention over 62 band sequences of T frames, 16 sequences at a time: same maths, but the
            # attention working set is 4x smaller
            x = torch.cat([time_t(x[0, j:j + 16]) for j in range(0, x.shape[1], 16)], dim=0).unsqueeze(0)
            x = rearrange(x, "b f t d -> b t f d")
            # frequency attention over T frame sequences of 62 bands, 300 frames at a time (same maths, ~4x
            # smaller working set: this is the memory peak of the whole network otherwise)
            x = torch.cat([freq_t(x[0, j:j + 300]) for j in range(0, x.shape[1], 300)], dim=0).unsqueeze(0)
            x = rearrange(x, "b t f d -> b f t d")
        x = m.final_norm(x)[0]                                       # F T 256
        outs = []
        for bi, (k0, nb, d) in enumerate(self.blocks):
            h = torch.tanh(torch.matmul(x[k0:k0 + nb].unsqueeze(1), getattr(self, f"me1_w_{bi}"))
                           + getattr(self, f"me1_b_{bi}"))                                       # nb S T 1024
            y = torch.matmul(h, getattr(self, f"me2_w_{bi}")) + getattr(self, f"me2_b_{bi}")    # nb S T 2d
            y = y[..., :d] * torch.sigmoid(y[..., d:])
            outs.append(y.permute(1, 2, 0, 3).reshape(self.nstem, T, nb * d))
        return torch.cat(outs, dim=-1).unsqueeze(0)                  # 1 S T (F*S*2)


class OrtRotary(torch.autograd.Function):
    """com.microsoft.RotaryEmbedding (interleaved) on [N, S, H*64]; forward = rotary_embedding_torch maths."""

    @staticmethod
    def forward(ctx, x, pos, cos, sin):
        N, S, HD = x.shape
        t = x.reshape(N, S, HD // 64, 64)
        c = cos[:S].repeat_interleave(2, dim=-1)[None, :, None, :]
        sn = sin[:S].repeat_interleave(2, dim=-1)[None, :, None, :]
        t2 = t.reshape(N, S, HD // 64, 32, 2)
        rot = torch.stack((-t2[..., 1], t2[..., 0]), dim=-1).reshape(N, S, HD // 64, 64)
        return (t * c + rot * sn).reshape(N, S, HD)

    @staticmethod
    def symbolic(g, x, pos, cos, sin):
        out = g.op("com.microsoft::RotaryEmbedding", x, pos, cos, sin, interleaved_i=1)
        out.setType(x.type())
        return out


class OrtMHA(torch.autograd.Function):
    """com.microsoft.MultiHeadAttention on [N, S, H*64] q/k/v (scale 1/8, no mask)."""

    @staticmethod
    def forward(ctx, q, k, v):
        N, S, HD = q.shape
        h = HD // 64
        f = lambda t: t.reshape(N, S, h, 64).transpose(1, 2)
        o = torch.nn.functional.scaled_dot_product_attention(f(q), f(k), f(v))
        return o.transpose(1, 2).reshape(N, S, HD)

    @staticmethod
    def symbolic(g, q, k, v):
        out = g.op("com.microsoft::MultiHeadAttention", q, k, v, num_heads_i=8)
        out.setType(q.type())
        return out


def fuse_attention(model):
    """Replace every rotary Attention.forward with RotaryEmbedding + MultiHeadAttention contrib ops (ONNX Runtime
    CPU kernels: fused, tiled attention instead of a 2.6 GB score matrix per layer)."""
    from models.bs_roformer.bs_roformer import Attention

    def forward(self, x):
        x = self.norm(x)
        N, S, _ = x.shape
        qkv = self.to_qkv(x)
        inner = qkv.shape[-1] // 3
        q, k, v = qkv[..., :inner], qkv[..., inner:2 * inner], qkv[..., 2 * inner:]
        rp = self.rotary_embed
        pos = torch.arange(S, dtype=torch.float32)
        ang = pos[:, None] * rp.freqs.detach()[None, :]          # S x 32
        cos, sin = ang.cos(), ang.sin()
        zero = torch.zeros(1, dtype=torch.int64)
        q = OrtRotary.apply(q, zero, cos, sin)
        k = OrtRotary.apply(k, zero, cos, sin)
        out = OrtMHA.apply(q, k, v)
        gates = self.to_gates(x).sigmoid()                        # N S h
        out = (out.reshape(N, S, self.heads, -1) * gates.unsqueeze(-1)).reshape(N, S, -1)
        return self.to_out(out)

    n = 0
    for mod in model.modules():
        if isinstance(mod, Attention) and mod.rotary_embed is not None:
            mod.forward = forward.__get__(mod)
            n += 1
    return n


def load(kind, cfg_path, ckpt):
    from utils.settings import get_model_from_config
    model, cfg = get_model_from_config(kind, str(cfg_path))
    sd = torch.load(str(ckpt), map_location="cpu", weights_only=True)
    if isinstance(sd, dict) and "state_dict" in sd: sd = sd["state_dict"]
    if isinstance(sd, dict) and "state" in sd: sd = sd["state"]
    model.load_state_dict(sd)
    model.eval()
    return model, cfg, sd


def build_part(sd_np, part):
    kind, key = part[0], part[1]
    a = sd_np[key]
    if kind == "T": a = a.T
    elif kind == "S": a = (a.astype(np.float32) * np.float32(part[2])).astype(np.float32)
    return np.ascontiguousarray(a, dtype=np.float32)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--type", required=True, choices=["bs_roformer", "mel_band_roformer"])
    ap.add_argument("--config", required=True)
    ap.add_argument("--ckpt", required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--frames", type=int, required=True, help="STFT frames per chunk (chunk/hop + 1)")
    ap.add_argument("--batch", type=int, default=1)
    ap.add_argument("--out", required=True)
    ap.add_argument("--opset", type=int, default=17)
    ap.add_argument("--plain", action="store_true", help="export the model's own per-band layers (slower graph)")
    ap.add_argument("--fused", action="store_true", help="ONNX Runtime contrib ops for attention (CPU graph)")
    ap.add_argument("--weights-like", help="tensors.tsv of a sibling graph: reuse its weights file (same offsets)")
    ap.add_argument("--verify", action="store_true")
    a = ap.parse_args()

    out = pathlib.Path(a.out); out.mkdir(parents=True, exist_ok=True)
    model, cfg, sd = load(a.type, a.config, a.ckpt)
    sd = {k: v.detach().float() for k, v in sd.items()}
    grouped = a.type == "bs_roformer" and not a.plain
    core = (GroupedCore(model, sd) if grouped else Core(model, a.type)).eval()
    if a.fused:
        import copy
        ref_model = copy.deepcopy(model)
        print("fused attention modules:", fuse_attention(model))
    else:
        ref_model = model
    recipes = getattr(core, "recipes", {})
    feat = 1025 * 2 * 2
    torch.manual_seed(0)
    x = torch.randn(a.batch, a.frames, feat) * 0.1

    tmp = out / f"{a.name}.full.onnx"
    with torch.inference_mode():
        torch.onnx.export(core, (x,), str(tmp), input_names=["spec"], output_names=["mask"],
                          opset_version=a.opset, do_constant_folding=True, dynamo=False,
                          external_data=True, custom_opsets={"com.microsoft": 1} if a.fused else None)

    import onnx
    from onnx import numpy_helper
    g = onnx.load(str(tmp), load_external_data=True)

    # Map every initializer to checkpoint tensors (a recipe: concatenation of plain / transposed / scaled
    # checkpoint tensors). Initializers with no checkpoint origin (rotary tables, shape constants) stay inline.
    sd_np = {k: v.numpy() for k, v in sd.items()}
    by_bytes = {}
    for k, v in sd_np.items():
        by_bytes.setdefault((v.shape, hashlib.sha1(np.ascontiguousarray(v).tobytes()).hexdigest()), k)
    entries, keep_inline = [], []
    weights_name = f"{a.name}.weights"
    blob = bytearray()
    like = {}
    if a.weights_like:   # recipe -> (offset, length) of the sibling graph's weights file
        for line in open(a.weights_like, encoding="utf-8"):
            t = line.rstrip(chr(10)).split(chr(9))
            if len(t) == 4 and not line.startswith("#"):
                like[t[3]] = (int(t[0]), int(t[1]))
        weights_name = pathlib.Path(a.weights_like).name.replace(".tensors.tsv", ".weights")
    for init in g.graph.initializer:
        arr = numpy_helper.to_array(init)
        parts = None
        if init.name in recipes:
            parts = recipes[init.name]
        elif arr.dtype == np.float32:
            key = (arr.shape, hashlib.sha1(np.ascontiguousarray(arr).tobytes()).hexdigest())
            if key in by_bytes:
                parts = [("N", by_bytes[key])]
            elif arr.ndim == 2:
                keyT = (arr.T.shape, hashlib.sha1(np.ascontiguousarray(arr.T).tobytes()).hexdigest())
                if keyT in by_bytes:
                    parts = [("T", by_bytes[keyT])]
        if parts is None or arr.dtype != np.float32:
            keep_inline.append(init.name)
            continue
        rebuilt = np.concatenate([build_part(sd_np, p).reshape(-1) for p in parts])
        data = np.ascontiguousarray(arr, dtype=np.float32).reshape(-1)
        if rebuilt.size != data.size or rebuilt.tobytes() != data.tobytes():
            raise SystemExit(f"recipe for {init.name} does not reproduce the exported tensor")
        rec = "|".join((f"S{p[2]!r}:{p[1]}" if p[0] == "S" else f"{p[0]}:{p[1]}") for p in parts)
        if like:
            if rec not in like or like[rec][1] != data.size * 4:
                raise SystemExit(f"{init.name}: no identical tensor in --weights-like")
            off = like[rec][0]
        else:
            off = len(blob)
            blob += data.tobytes()
            while len(blob) % 64: blob += b"\0"
        entries.append({"name": init.name, "parts": parts, "shape": list(arr.shape), "offset": off,
                        "length": int(data.size * 4)})
        init.ClearField("raw_data"); init.ClearField("float_data")
        del init.external_data[:]
        init.data_location = onnx.TensorProto.EXTERNAL
        for k, v in (("location", weights_name), ("offset", str(off)), ("length", str(data.size * 4))):
            e = init.external_data.add(); e.key = k; e.value = v
    # Large Constant nodes (rotary cos/sin tables) -> initializers, so the de-duplication below sees them.
    nodes = list(g.graph.node)
    del g.graph.node[:]
    for node in nodes:
        if node.op_type == "Constant" and len(node.attribute) == 1 and node.attribute[0].name == "value"                 and int(np.prod(node.attribute[0].t.dims or [1])) >= 256:
            t = onnx.TensorProto(); t.CopyFrom(node.attribute[0].t); t.name = node.output[0]
            g.graph.initializer.append(t)
        else:
            g.graph.node.append(node)
    # De-duplicate identical inline constants (e.g. the rotary cos/sin tables every attention layer gets).
    seen, rename, keep = {}, {}, []
    for init in g.graph.initializer:
        if init.data_location == onnx.TensorProto.EXTERNAL:
            keep.append(init); continue
        k = (init.data_type, tuple(init.dims), numpy_helper.to_array(init).tobytes())
        if k in seen: rename[init.name] = seen[k]
        else: seen[k] = init.name; keep.append(init)
    for node in g.graph.node:
        for i, n in enumerate(node.input):
            if n in rename: node.input[i] = rename[n]
    del g.graph.initializer[:]
    g.graph.initializer.extend(keep)
    onnx.save(g, str(out / f"{a.name}.onnx"))
    if not like:
        (out / weights_name).write_bytes(bytes(blob))
    for p in out.glob(f"{a.name}.full.onnx*"):
        p.unlink()
    for p in out.glob("onnx__*"):
        p.unlink()

    if like:   # same weights file as the sibling graph: no recipe of our own
        print(f"exported {a.name}: {len(entries)} external tensors shared with {weights_name}; graph "
              f"{os.path.getsize(out / f'{a.name}.onnx')/1e6:.2f} MB")
        if a.verify:
            verify(out / f"{a.name}.onnx", ref_model, a.type, x)
        return
    sh = hashlib.sha256(bytes(blob)).hexdigest()
    nl, tab = chr(10), chr(9)
    with open(out / f"{a.name}.tensors.tsv", "w", newline=nl) as f:
        f.write("# riffmaster external weights v1. Lines: offset, bytes, shape, recipe. A recipe is '|'-joined parts" + nl)
        f.write("# N:key (checkpoint tensor as is), T:key (2-D transpose), S<factor>:key (times factor), concatenated." + nl)
        f.write(f"weights_bytes{tab}{len(blob)}{nl}weights_sha256{tab}{sh}{nl}")
        f.write(f"frames{tab}{a.frames}{nl}stems{tab}{len(model.mask_estimators)}{nl}")
        for e in entries:
            rec = "|".join((f"S{p[2]!r}:{p[1]}" if p[0] == "S" else f"{p[0]}:{p[1]}") for p in e["parts"])
            f.write(tab.join([str(e["offset"]), str(e["length"]), ",".join(map(str, e["shape"])), rec]) + nl)
    print(f"exported {a.name}: {len(entries)} external tensors ({len(blob)/1e6:.1f} MB), {len(keep_inline)} inline"
          f" ({len(rename)} deduplicated); graph {os.path.getsize(out / f'{a.name}.onnx')/1e6:.2f} MB; weights sha256 {sh}")

    if a.verify:
        verify(out / f"{a.name}.onnx", ref_model, a.type, x)


def verify(path, model, kind, x):
    import onnxruntime as ort
    s = ort.InferenceSession(str(path), ort.SessionOptions(), providers=["CPUExecutionProvider"])
    with torch.inference_mode():
        ref = Core(model, kind).eval()(x).numpy()
    got = s.run(None, {"spec": x.numpy()})[0]
    err = np.abs(ref - got).max() / (np.abs(ref).max() + 1e-12)
    print(f"verify vs original model: max rel err {err:.3e}, shape {got.shape}")


if __name__ == "__main__":
    main()
