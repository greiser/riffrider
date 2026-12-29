"""Train the section-boundary network (dev-only). usage: python train.py --name v1 [--attn 2] ..."""
import argparse, json, math, os, sys, time
import numpy as np
import torch
import torch.nn.functional as F
import mir_eval
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sections_net_data as D
from sections_net_model import SecNet

STEP = 2 * D.HOP


def targets(song, n_out, scale=1.0, off=0.0, sigma=0.25):
    """Frame targets at the output rate for a song whose time axis is t' = (t - off) * scale."""
    t = np.arange(n_out) * STEP + STEP / 2
    def bumps(times, s):
        y = np.zeros(n_out, np.float32)
        for b in times:
            b = (b - off) * scale
            if -1 < b < t[-1] + 1:
                lo, hi = np.searchsorted(t, [b - 4 * s, b + 4 * s])
                y[lo:hi] = np.maximum(y[lo:hi], np.exp(-0.5 * ((t[lo:hi] - b) / s) ** 2))
        return y
    inner = [b for b in song["bounds"] if 1.0 < b < song["end"] - 1.0]
    yb = bumps(inner, sigma)
    has = song["beats"] is not None
    ybe = bumps(song["beats"], 0.05) if has else np.zeros(n_out, np.float32)
    yd = bumps(song["down"], 0.05) if has else np.zeros(n_out, np.float32)
    yc = np.full(n_out, -1, np.int64)
    if song["labels"]:
        tt = t / scale + off
        ts = np.array([x[0] for x in song["labels"]]); cs = np.array([x[1] for x in song["labels"]])
        idx = np.searchsorted(ts, tt, side="right") - 1
        ok = idx >= 0
        yc[ok] = cs[idx[ok]]
    return yb, ybe, yd, yc, has


def make_batch(songs, rng, crop, train=True):
    B = len(songs)
    X = np.zeros((B, crop, 80), np.float32)
    n_out = crop // 2
    Yb = np.zeros((B, n_out), np.float32); Ybe = np.zeros_like(Yb); Yd = np.zeros_like(Yb)
    Yc = np.full((B, n_out), -1, np.int64); M = np.zeros((B, n_out), np.float32); H = np.zeros(B, np.float32)
    for i, s in enumerate(songs):
        x = s["x"].astype(np.float32)
        scale = 1.0
        if train and rng.random() < 0.5:                 # tempo change: resample the time axis
            scale = rng.uniform(0.88, 1.14)              # new length = old * scale
            n2 = int(len(x) * scale)
            src = np.minimum((np.arange(n2) / scale), len(x) - 1.001)
            i0 = src.astype(np.int64); fr = (src - i0)[:, None]
            x = x[i0] * (1 - fr) + x[i0 + 1] * fr
        n = len(x)
        a = int(rng.integers(0, max(1, n - crop + 1))) if n > crop else 0
        a -= a % 2
        seg = x[a:a + crop]
        if train:
            seg = seg.copy()
            seg += rng.uniform(-0.06, 0.06)                              # level
            seg += np.linspace(0, rng.uniform(-0.1, 0.1), 80)[None]      # spectral tilt
            sh = int(rng.integers(-1, 2))                                # pitch / mel shift by a band
            if sh:
                seg = np.roll(seg, sh, axis=1)
            for _ in range(int(rng.integers(0, 3))):                     # band masks
                f0 = int(rng.integers(0, 72)); seg[:, f0:f0 + int(rng.integers(2, 9))] = 0
            seg = np.clip(seg, 0, 1)
        X[i, :len(seg)] = seg
        yb, ybe, yd, yc, has = targets(s, n_out, scale, a * D.HOP / scale)
        m = (len(seg) + 1) // 2
        Yb[i], Ybe[i], Yd[i], Yc[i] = yb, ybe, yd, yc
        Yb[i, m:] = 0; Yc[i, m:] = -1
        M[i, :m] = 1; H[i] = float(has)
    return [torch.from_numpy(v) for v in (X, Yb, Ybe, Yd, Yc, M, H)]


def loss_fn(out, Yb, Ybe, Yd, Yc, M, H, w_aux=0.5):
    def bce(logit, y, mask, pos):
        l = F.binary_cross_entropy_with_logits(logit, y, reduction="none", pos_weight=torch.tensor(pos))
        return (l * mask).sum() / mask.sum().clamp(min=1)
    lb = bce(out[..., 0], Yb, M, 3.0)
    mh = M * H[:, None]
    lbe = bce(out[..., 1], Ybe, mh, 1.0); ld = bce(out[..., 2], Yd, mh, 2.0)
    lc = F.cross_entropy(out[..., 3:].reshape(-1, out.shape[-1] - 3), Yc.reshape(-1), ignore_index=-1) if (Yc >= 0).any() else out.sum() * 0
    return lb + w_aux * (lbe + ld + lc), (lb.item(), lbe.item(), ld.item(), float(lc))


@torch.no_grad()
def predict(model, song):
    x = torch.from_numpy(song["x"].astype(np.float32))[None]
    if x.shape[1] % 2:
        x = F.pad(x, (0, 0, 0, 1))
    return torch.sigmoid(model(x)[0]).numpy()             # T/2 x heads


def pick(p, thr, win):
    """Peaks of the boundary curve: local maxima within +-win steps, above thr."""
    n = len(p); out = []
    for i in range(n):
        if p[i] >= thr:
            lo, hi = max(0, i - win), min(n, i + win + 1)
            if p[i] >= p[lo:hi].max() and (not out or i - out[-1] > win):
                out.append(i)
    return np.array(out, int)


def score(bounds_est, song):
    end = song["end"]
    ref = np.array(sorted(set([0.0] + [b for b in song["bounds"] if 0 < b < end] + [end])))
    est = np.array(sorted(set([0.0] + [b for b in bounds_est if 1.0 < b < end - 1.0] + [end])))
    ri = np.stack([ref[:-1], ref[1:]], 1); ei = np.stack([est[:-1], est[1:]], 1)
    f05 = mir_eval.segment.detection(ri, ei, window=0.5, trim=True)
    f3 = mir_eval.segment.detection(ri, ei, window=3.0, trim=True)
    return f05, f3, len(ei)


def evaluate(preds, songs, thr, win):
    r = []
    for s in songs:
        pk = pick(preds[s["id"]][:, 0], thr, win)
        f05, f3, n = score((pk + 0.5) * STEP, s)
        r.append((f05[2], f3[2], f3[0], f3[1], n))
    return np.mean(r, axis=0)


def best_params(preds, songs_by_set, sets):
    best = None
    for win in (32, 48, 64):                 # 3, 4.5, 6 s
        for thr in (0.1, 0.15, 0.2, 0.25, 0.3, 0.35, 0.4, 0.5):
            v = np.mean([evaluate(preds, songs_by_set[k], thr, win)[:2] for k in sets], axis=0)
            sc = v[0] + 0.5 * v[1]
            if best is None or sc > best[0]:
                best = (sc, thr, win)
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--name", required=True)
    ap.add_argument("--epochs", type=int, default=40)
    ap.add_argument("--crop", type=int, default=3072)
    ap.add_argument("--batch", type=int, default=12)
    ap.add_argument("--lr", type=float, default=2e-3)
    ap.add_argument("--c", type=int, default=96)
    ap.add_argument("--attn", type=int, default=0)
    ap.add_argument("--drop", type=float, default=0.1)
    ap.add_argument("--threads", type=int, default=8)
    ap.add_argument("--train-sets", default="hx_train,sal_train")
    ap.add_argument("--sal-repeat", type=int, default=1)
    ap.add_argument("--seed", type=int, default=0)
    a = ap.parse_args()
    torch.set_num_threads(a.threads); torch.manual_seed(a.seed)
    rng = np.random.default_rng(a.seed)
    songs = D.load_all()
    by = {}
    for s in songs:
        by.setdefault(s["set"], []).append(s)
    tr = [s for k in a.train_sets.split(",") for s in by[k] for _ in range(a.sal_repeat if s["src"] == "sal" else 1)]
    model = SecNet(c=a.c, attn=a.attn, drop=a.drop)
    print("params", sum(p.numel() for p in model.parameters()), "train songs", len(tr), flush=True)
    opt = torch.optim.AdamW(model.parameters(), lr=a.lr, weight_decay=1e-4)
    steps = a.epochs * (len(tr) // a.batch)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=a.lr, total_steps=steps, pct_start=0.1)
    os.makedirs("runs", exist_ok=True)
    log = open("runs/%s.log" % a.name, "a")
    best = -1
    for ep in range(a.epochs):
        model.train(); t0 = time.time(); order = rng.permutation(len(tr)); ls = []
        for bi in range(len(tr) // a.batch):
            batch = make_batch([tr[j] for j in order[bi * a.batch:(bi + 1) * a.batch]], rng, a.crop)
            out = model(batch[0], batch[5])
            loss, parts = loss_fn(out, *batch[1:])
            opt.zero_grad(); loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 2.0)
            opt.step(); sched.step(); ls.append(parts)
        model.eval()
        ev_sets = ["hx_val", "sal_val", "hx_test", "sal_eval", "sal_holdout"]
        preds = {s["id"]: predict(model, s) for k in ev_sets for s in by[k]}
        _, thr, win = best_params(preds, by, ["hx_val", "sal_val"])
        res = {k: evaluate(preds, by[k], thr, win).round(3).tolist() for k in ev_sets}
        sel = res["hx_val"][0] + res["sal_val"][0] + 0.5 * (res["hx_val"][1] + res["sal_val"][1])
        msg = {"ep": ep, "loss": np.mean(ls, axis=0).round(4).tolist(), "thr": thr, "win": win, "sel": round(sel, 4),
               "sec": round(time.time() - t0), **res}
        print(json.dumps(msg), flush=True); log.write(json.dumps(msg) + "\n"); log.flush()
        if sel > best:
            best = sel
            torch.save({"model": model.state_dict(), "args": vars(a), "thr": thr, "win": win, "ep": ep}, "runs/%s.pt" % a.name)
    print("best", best)


if __name__ == "__main__":
    main()
