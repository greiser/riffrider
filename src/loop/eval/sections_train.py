"""Fit the song-section trees (dev-only, never shipped; writes src/loop/SongSectionsTrees.inc).

The app's section detector (loop/SongSections.cpp) runs four small tables of boosted decision trees on
numbers it computes per beat:
  near   49 boundary numbers -> "an annotated section change is within 3 beats"
  exact  49 boundary numbers -> "the change is exactly at this beat"
  noise  312 beat numbers    -> "not music here" (crowd, talk, tuning, silence: SALAMI "Silence" / "Z")
  voice  312 beat numbers    -> "a voice leads here" (the first annotator's lead-instrument tags: voice)
  solo   312 beat numbers + place in the song -> "this is a solo" (the first annotator's functional "solo")
  cut    31 numbers per candidate boundary (the boundary in the context of the sections on either side of it:
         its "near" peak, how alike the sections before / after are in harmony, timbre and pitch, and how
         much each resembles another section of the song, lengths, loudness step, noise; iteration 4: whether
         either side repeats the other or another section, DiagSim) -> "an annotated change is within 3 s"
         (round 7 iteration 3; the second look that drops weak boundaries)
The numbers are taken from the app itself (--sections-batch --sections-batch-features dumps them as
boundaryFeatures / beatFeatures), so training and the app see exactly the same inputs.

Training songs: SALAMI Internet Archive tracks in neither eval set (media/sections/train, fetched by
sections_fetch.py --exclude; 71 songs) for the per-beat trees; the cut trees on those and 151 further such
songs (media/sections/train2, where the per-beat trees' probabilities are out of sample as in the app). The eval set (media/sections) and the verifier's held-out set
(media/sections/holdout) are only scored here, never fitted.

usage: python -I sections_train.py --media <deps>/media/sections --feats <dir of batch JSONs>
                                   [--out src/loop/SongSectionsTrees.inc]
"""
import argparse
import csv
import json
import os
import sys

import numpy as np
from sklearn.ensemble import HistGradientBoostingClassifier
from sklearn.metrics import average_precision_score, roc_auc_score

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sections_eval as SE  # noqa: E402

MODELS = {  # name: (feature block, trees, depth)
    "near": ("boundaryFeatures", 100, 3),
    "exact": ("boundaryFeatures", 100, 3),
    "noise": ("beatFeatures", 150, 3),
    "voice": ("beatFeatures", 150, 3),
    "solo": ("soloFeatures", 150, 3),
    "cut": ("cutFeatures", 150, 3),
}
TRAIN_SET = {"cut": "train+train2"}   # every other model: "train"
CUT_FEATURES = 31
NEAR_BEATS = 3


def lead_spans(sal, sid):
    """(a, b, instrument) of the first annotator's lead-instrument tags: '(voice' ... 'voice)' or '(voice)'."""
    rows = []
    for line in open(os.path.join(sal, "annotations", sid, "textfile1.txt"), encoding="utf-8", errors="replace"):
        q = line.rstrip("\n").split("\t")
        if len(q) >= 2:
            try:
                rows.append((float(q[0]), [x.strip() for x in q[1].split(",")]))
            except ValueError:
                pass
    out, open_ = [], {}
    for i, (t, toks) in enumerate(rows):
        t1 = rows[i + 1][0] if i + 1 < len(rows) else t
        for x in toks:
            if x.startswith("(") and x.endswith(")"):
                out.append((t, t1, x[1:-1].lower()))
            elif x.startswith("("):
                open_[x[1:].lower()] = t
            elif x.endswith(")") and len(x) > 1 and x[:-1].lower() in open_:
                out.append((open_.pop(x[:-1].lower()), t1, x[:-1].lower()))
    return out


def targets(sal, sid, bt):
    iv, lab, end = SE.gt_upper(sal, sid)
    exact = np.zeros(len(bt))
    for x in iv[1:, 0]:
        i = int(np.argmin(np.abs(bt - x)))
        if abs(bt[i] - x) <= 0.5:
            exact[i] = 1
    near = np.convolve(exact, np.ones(2 * NEAR_BEATS + 1), mode="same").clip(0, 1)
    noise = np.zeros(len(bt))
    for (a, b), l in zip(iv, lab):
        if l.lower() in ("silence", "z"):
            noise[(bt >= a) & (bt < b)] = 1
    voice = np.zeros(len(bt))
    for a, b, k in lead_spans(sal, sid):
        if k.startswith("voice") or k.startswith("vocal") or k == "rap":
            voice[(bt >= a) & (bt < b)] = 1
    solo = np.zeros(len(bt))
    for a, b in SE.gt_solo(sal, sid):
        solo[(bt >= a) & (bt < b)] = 1
    return {"near": near, "exact": exact, "noise": noise, "voice": voice, "solo": solo}


def load_set(media, feats, csvname, sal):
    out = {}
    for t in csv.DictReader(open(os.path.join(media, csvname), encoding="utf-8")):
        sid = t["song_id"]
        f = os.path.join(feats, sid + ".json")
        if not os.path.exists(f):
            print("missing features", sid, file=sys.stderr)
            continue
        j = json.load(open(f))
        bt = np.array(j["beats"]) / j["sampleRate"]
        bf = np.array(j["beatFeatures"], float)
        y = targets(sal, sid, bt)
        cf = np.array(j.get("cutFeatures", []), float).reshape(-1, CUT_FEATURES)
        gb = SE.gt_upper(sal, sid)[0][1:, 0]
        y["cut"] = np.array([float(len(gb) > 0 and np.min(np.abs(gb - bt[int(c)])) <= 3.0) for c in j.get("cutBeats", [])])
        out[sid] = {"cutFeatures": cf,
                    "boundaryFeatures": np.array(j["boundaryFeatures"], float), "beatFeatures": bf,
                    "soloFeatures": np.hstack([bf, (bt / bt[-1])[:, None]]),
                    "y": y, "app": {k: np.array(j[k]) for k in ("pNear", "pExact", "pNoise", "pVoice", "pSolo") if k in j}}
    return out


def fit(rows, name):
    block, it, depth = MODELS[name]
    X = np.vstack([r[block] for r in rows]); y = np.concatenate([r["y"][name] for r in rows])
    return HistGradientBoostingClassifier(max_iter=it, max_depth=depth, learning_rate=0.05, early_stopping=False,
                                          random_state=0).fit(X, y)


def export(models, refs, path):
    L = ["// Generated by src/loop/eval/sections_train.py (do not edit): boosted trees of the song-section detector.",
         "// Each model: P = sigmoid(base + sum of tree values); a node goes left when x[f] <= t."]
    for name, m in models.items():
        nodes, roots = [], []
        for stage in m._predictors:
            tree = stage[0].nodes
            roots.append(len(nodes))
            off = len(nodes)
            for nd in tree:
                if nd["is_leaf"]:
                    nodes.append((-1, 0.0, 0, 0, float(nd["value"])))
                else:
                    nodes.append((int(nd["feature_idx"]), float(nd["num_threshold"]), off + int(nd["left"]), off + int(nd["right"]), 0.0))
        cap = name.capitalize()
        L.append("static const TreeNode kNodes%s[] = {" % cap)
        for f, t, l, r, v in nodes:
            L.append("    {%d, %r, %d, %d, %r}," % (f, t, l, r, v))
        L.append("};")
        L.append("static const int kRoots%s[] = {%s};" % (cap, ", ".join(map(str, roots))))
        X, P = refs[name]
        L.append("static const double kRefX%s[] = {%s};" % (cap, ", ".join(repr(float(v)) for v in X.ravel())))
        L.append("static const double kRefP%s[] = {%s};" % (cap, ", ".join(repr(float(v)) for v in P)))
        L.append('static const TreeModel kTrees%s = {"%s", %d, %r, %d, kRoots%s, kNodes%s, %d, kRefX%s, kRefP%s};' % (
            cap, name, m.n_features_in_, float(m._baseline_prediction.ravel()[0]), len(roots), cap, cap, len(P), cap, cap))
    open(path, "w", encoding="utf-8", newline="\n").write("\n".join(L) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--media", required=True)
    ap.add_argument("--feats", required=True)
    ap.add_argument("--probs", default="", help="also write <dir>/<id>.npz: out-of-fold probabilities on the training songs, "
                    "the shipped trees' on the eval songs (for tuning the rules on top of the trees)")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "SongSectionsTrees.inc"))
    a = ap.parse_args()
    sal = os.path.join(a.media, "salami-data", "salami-data-public-master")
    sets = {"train": load_set(a.media, a.feats, "train/tracks.csv", sal), "eval": load_set(a.media, a.feats, "tracks.csv", sal),
            "holdout": load_set(a.media, a.feats, "holdout/tracks.csv", sal),
            "train2": load_set(a.media, a.feats, "train2/tracks.csv", sal)}
    print({k: len(v) for k, v in sets.items()})
    models, refs = {}, {}
    rng = np.random.default_rng(0)
    for name in MODELS:
        tset = TRAIN_SET.get(name, "train")
        if "+" in tset:   # several sets: one pool of songs
            sets[tset] = {sid: r for sn in tset.split("+") for sid, r in sets[sn].items()}
        tr = list(sets[tset].values())
        m = fit(tr, name)
        models[name] = m
        block = MODELS[name][0]
        X = np.vstack([r[block] for r in tr])
        pick = rng.choice(len(X), 6, replace=False)
        refs[name] = (X[pick], m.predict_proba(X[pick])[:, 1])
        # 3-fold CV on the training songs, then the two eval sets
        ids = sorted(sets[tset])
        cvp, cvy = [], []
        for f in range(3):
            te = ids[f::3]
            mm = fit([sets[tset][s] for s in ids if s not in te], name)
            for s in te:
                if len(sets[tset][s][block]) == 0:
                    continue
                cvp.append(mm.predict_proba(sets[tset][s][block])[:, 1]); cvy.append(sets[tset][s]["y"][name])
                sets[tset][s].setdefault("oof", {})[name] = cvp[-1]
        for sn in [x for x in ("train", "eval", "holdout", "train2") if x not in tset.split("+")]:
            for r in sets[sn].values():
                if len(r[block]):
                    r.setdefault("oof", {})[name] = m.predict_proba(r[block])[:, 1]
        msg = ["%s cv AUC %.3f AP %.3f" % (name, roc_auc_score(np.concatenate(cvy), np.concatenate(cvp)),
                                           average_precision_score(np.concatenate(cvy), np.concatenate(cvp)))]
        for sn in ("eval", "holdout"):
            rows = [r for r in sets[sn].values() if len(r[block])]
            y = np.concatenate([r["y"][name] for r in rows]); p = m.predict_proba(np.vstack([r[block] for r in rows]))[:, 1]
            msg.append("%s AUC %.3f AP %.3f" % (sn, roc_auc_score(y, p), average_precision_score(y, p)))
        print(" | ".join(msg))
    export(models, refs, a.out)
    if a.probs:
        os.makedirs(a.probs, exist_ok=True)
        for sn in [x for x in sets if "+" not in x]:
            for sid, r in sets[sn].items():
                np.savez(os.path.join(a.probs, sid + ".npz"), **r["oof"])
    print("wrote", os.path.abspath(a.out))


if __name__ == "__main__":
    main()
