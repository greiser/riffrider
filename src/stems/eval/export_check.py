"""Checks the files written by export-evidence.ps1 (dev-only, never shipped).

python export_check.py <evidence dir> <song file>

Header of every file (format tag / bit depth / rate / channels; FLAC STREAMINFO incl. MD5), lengths,
per-stem exports vs the cached stems, combined == sum of the per-stem files, flat sum of all stems vs
the original mix, sample-exact loop length, 75 % speed duration and level. Exit 1 on any failure.
"""
import glob
import hashlib
import json
import os
import struct
import subprocess
import sys

import numpy as np
import soundfile as sf

out_dir, song = sys.argv[1], sys.argv[2]
SR = 44100
fails = []
lines = []


def check(ok, what, detail=""):
    lines.append(f"{'PASS' if ok else 'FAIL'} {what}" + (f" - {detail}" if detail else ""))
    if not ok:
        fails.append(what)


def report(name):
    with open(os.path.join(out_dir, name + ".json"), encoding="utf-8") as f:
        r = json.load(f)
    if name == "via-dialog":   # exported into a neutral folder for the screenshot, then moved here
        r["files"] = [os.path.join(out_dir, name, os.path.basename(p)) for p in r["files"]]
    return r


def wav_header(path):
    with open(path, "rb") as f:
        d = f.read(64)
    assert d[:4] == b"RIFF" and d[8:12] == b"WAVE", "not RIFF/WAVE"
    tag, ch, sr, _, _, bits = struct.unpack("<HHIIHH", d[20:36])
    return {"tag": tag, "channels": ch, "rate": sr, "bits": bits}


def flac_header(path):
    with open(path, "rb") as f:
        d = f.read(42)
    assert d[:4] == b"fLaC", "not FLAC"
    si = d[8:42]
    v = int.from_bytes(si[10:18], "big")
    rate = v >> 44
    ch = ((v >> 41) & 7) + 1
    bits = ((v >> 36) & 31) + 1
    total = v & ((1 << 36) - 1)
    return {"rate": rate, "channels": ch, "bits": bits, "frames": total, "md5": si[18:34].hex()}


def read_int(path):
    d, sr = sf.read(path, dtype="int32", always_2d=True)
    return d, sr


def read_float(path):
    d, sr = sf.read(path, dtype="float64", always_2d=True)
    return d, sr


def stem_file(dirname, label):
    m = glob.glob(os.path.join(out_dir, dirname, f"* - {label}*"))
    return m[0] if m else None


def ffmpeg_clean(path):
    r = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-f", "null", "-"], capture_output=True, text=True)
    return r.returncode == 0 and not r.stderr.strip(), r.stderr.strip()[:200]


# --- the cached stems this song was exported from --------------------------------------------
h = hashlib.sha256(open(song, "rb").read()).hexdigest()
cache = os.environ.get("RIFFRIDER_CACHE") or next(
    (p for p in (os.path.join(os.environ["LOCALAPPDATA"], n) for n in ("RiffRider", "RiffMaster")) if os.path.isdir(p)),  # names-check: legacy (pre-rename folder)
    os.path.join(os.environ["LOCALAPPDATA"], "RiffRider"))
cands = sorted(glob.glob(os.path.join(cache, "stems", h, "*", "guitar.wav")))
check(bool(cands), "cached stems found", cands[0] if cands else cache)
cdir = os.path.dirname(cands[0])
LABEL = {"guitar": "Guitar", "vocals": "Vocals", "drums": "Drums", "bass": "Bass", "piano": "Keys", "other": "Other"}
names = list(LABEL)
cached = {n: read_float(os.path.join(cdir, n + ".wav"))[0] for n in names}
mix = read_float(os.path.join(cdir, "mix.wav"))[0]
song_frames = report("separate-wav32f")["frames"]

# --- headers of every exported file -----------------------------------------------------------
expect_bits = {"wav16": (1, 16), "wav24": (1, 24), "wav32f": (3, 32), "flac16": (None, 16), "flac24": (None, 24)}
nfiles = 0
for rep_path in sorted(glob.glob(os.path.join(out_dir, "*.json"))):
    rep = report(os.path.basename(rep_path)[:-5])
    fmt = rep["format"]
    for f in rep["files"]:
        nfiles += 1
        base = os.path.basename(f)
        if fmt.startswith("wav"):
            hd = wav_header(f)
            tag, bits = expect_bits[fmt]
            info = sf.info(f)
            ok = hd["tag"] == tag and hd["bits"] == bits and hd["rate"] == SR and hd["channels"] == 2 and info.frames == rep["frames"]
            check(ok, f"header {fmt}: {base}", f"tag {hd['tag']}, {hd['bits']}-bit, {hd['rate']} Hz, {hd['channels']} ch, {info.frames} frames")
        elif fmt.startswith("flac"):
            hd = flac_header(f)
            d, _ = read_int(f)
            bits = expect_bits[fmt][1]
            ints = (d >> (32 - bits)).astype("<i4")
            # MD5 of the samples as little-endian bits/8-byte ints, interleaved (STREAMINFO signature)
            b = ints.astype("<i4").view(np.uint8).reshape(-1, 4)[:, : bits // 8].tobytes()
            md5ok = hashlib.md5(b).hexdigest() == hd["md5"]
            clean, err = ffmpeg_clean(f)
            ok = hd["bits"] == bits and hd["rate"] == SR and hd["channels"] == 2 and hd["frames"] == rep["frames"] and md5ok and clean
            check(ok, f"header {fmt}: {base}", f"{hd['bits']}-bit, {hd['rate']} Hz, {hd['frames']} frames, MD5 {'ok' if md5ok else 'MISMATCH'}, ffmpeg decode {'clean' if clean else err}")
        elif fmt == "mp3":
            r = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "stream=codec_name,sample_rate,channels,bit_rate:format=duration",
                                "-of", "json", f], capture_output=True, text=True)
            p = json.loads(r.stdout)
            st = p["streams"][0]
            dur = float(p["format"]["duration"])
            ok = st["codec_name"] == "mp3" and int(st["sample_rate"]) == SR and st["channels"] == 2 and abs(dur - rep["frames"] / SR) < 0.1
            check(ok, f"header mp3: {base}", f"{st['codec_name']} {st['sample_rate']} Hz {st['channels']} ch {int(st.get('bit_rate', 0)) // 1000} kbps, {dur:.3f} s")

# --- each stem individually (float = bit-exact cached stems) ---------------------------------
for n in names:
    d, _ = read_float(stem_file("separate-wav32f", LABEL[n]))
    ref = cached[n][:song_frames]
    ok = d.shape[0] == song_frames and np.array_equal(d[: ref.shape[0]].astype(np.float32), ref.astype(np.float32))
    check(ok, f"separate wav32f {n} == cached stem bit-exact", f"{d.shape[0]} frames")
    for fmt, bits in (("wav24", 24), ("wav16", 16)):
        di, _ = read_int(stem_file(f"separate-{fmt}", LABEL[n]))
        q = di >> (32 - bits)
        expect = np.clip(np.rint(ref.astype(np.float32).astype(np.float64) * 2 ** (bits - 1)), -(2 ** (bits - 1)), 2 ** (bits - 1) - 1)
        err = int(np.max(np.abs(q[: expect.shape[0]] - expect)))
        check(err == 0, f"separate {fmt} {n} == round(stem x 2^{bits - 1})", f"max err {err} LSB")

# guitar only
g24 = read_int(stem_file("guitar-only-wav24", "Guitar"))[0]
check(len(os.listdir(os.path.join(out_dir, "guitar-only-wav24"))) == 1 and np.array_equal(g24, read_int(stem_file("separate-wav24", "Guitar"))[0]),
      "guitar only: one file, identical to the per-stem guitar export")


def int_sum(dirname, labels, bits):
    s = None
    for l in labels:
        d = read_int(stem_file(dirname, l))[0].astype(np.int64) >> (32 - bits)
        s = d if s is None else s + d
    return s


LABEL_INV = {v: k for k, v in LABEL.items()}


def stem_overs(n, bits):
    q = np.rint(cached[n][:song_frames].astype(np.float32).astype(np.float64) * 2 ** (bits - 1))
    return int(np.sum((q < -(2 ** (bits - 1))) | (q > 2 ** (bits - 1) - 1)))


for fmt, bits in (("wav24", 24), ("wav16", 16)):
    want = sum(stem_overs(n, bits) for n in names)
    got = report(f"separate-{fmt}")["clipped"]
    check(got == want, f"separate {fmt}: clipped samples reported = stem samples beyond full scale", f"{got} (expected {want})")


def clip_check(dirname, rep_name, labels, bits, what):
    c = read_int(glob.glob(os.path.join(out_dir, dirname, "*"))[0])[0].astype(np.int64) >> (32 - bits)
    exp = int_sum(f"separate-wav{bits}", labels, bits)
    lo, hi = -(2 ** (bits - 1)), 2 ** (bits - 1) - 1
    over = int(np.sum((exp < lo) | (exp > hi)))
    stem_over = sum(stem_overs(LABEL_INV[l], bits) for l in labels)
    err = int(np.max(np.abs(c - np.clip(exp, lo, hi))))
    inrange = (exp >= lo) & (exp <= hi)
    err_in = int(np.max(np.abs(c[inrange] - exp[inrange])))
    rep = report(rep_name)
    check(err <= 1 and err_in <= 1 and rep["clipped"] == over + stem_over, what,
          f"max diff {err_in} LSB on {int(np.sum(inrange))} in-range samples; {over} samples of the sum are beyond full scale "
          f"({over / exp.size * 100:.4f} %) and clipped; app reports clipped={rep['clipped']} (= {over} + {stem_over} stem samples over full scale)")


clip_check("no-guitar-combined", "no-guitar-combined", [LABEL[n] for n in names if n != "guitar"], 24,
           "everything but guitar (combined, 24-bit) == sum of the 5 per-stem files")
clip_check("all-combined-wav24", "all-combined-wav24", [LABEL[n] for n in names], 24, "all stems flat combined (wav24) == sum of the 6 per-stem files")
clip_check("all-combined-wav16", "all-combined-wav16", [LABEL[n] for n in names], 16, "all stems flat combined (wav16) == sum of the 6 per-stem files")
ac = report("avoid-clip-wav16")
d = read_int(ac["files"][0])[0] >> 16
check(ac["clipped"] == 0 and ac["gain_db"] < 0 and int(np.max(np.abs(d))) <= 32767, "avoid clipping: all stems combined 16-bit, lowered, nothing clipped",
      f"gain {ac['gain_db']:.2f} dB, peak {int(np.max(np.abs(d)))}")
c32 = read_float(glob.glob(os.path.join(out_dir, "all-combined-wav32f", "*"))[0])[0]
s32 = sum(read_float(stem_file("separate-wav32f", LABEL[n]))[0] for n in names)
err = float(np.max(np.abs(c32 - s32)))
check(err <= 2 ** -23, "all stems flat combined (32-bit float) == sum of the 6 per-stem files", f"max diff {err:.2e} (1 LSB@24-bit = {2**-23:.2e})")
m = mix[: c32.shape[0]]
res = c32[: m.shape[0]] - m
snr = 10 * np.log10(np.sum(m ** 2) / max(np.sum(res ** 2), 1e-30))
recon = json.load(open(os.path.join(cdir, "stems.json"), encoding="utf-8")).get("reconstruction_db")
check(snr > 60 or (recon is not None and abs(snr - recon) < 1.0), "all stems flat combined vs the original mix = the separation's known residual",
      f"SNR {snr:.2f} dB vs stems.json reconstruction_db {recon}; max |diff| {np.max(np.abs(res)):.2e}")

# loop range, sample-exact
rl = report("loop-separate-wav24")
a, b = rl["range_start"], rl["range_end"]
for n in names:
    d = read_int(stem_file("loop-separate-wav24", LABEL[n]))[0]
    full = read_int(stem_file("separate-wav24", LABEL[n]))[0]
    ok = d.shape[0] == b - a and np.array_equal(d, full[a:b])
    check(ok, f"loop {n}: {b - a} frames == B - A, samples == song[A:B]", f"A={a} B={b} got {d.shape[0]}")
lc = read_float(glob.glob(os.path.join(out_dir, "loop-combined-wav32f", "*"))[0])[0]
check(lc.shape[0] == b - a and np.max(np.abs(lc - c32[a:b])) <= 2 ** -23, "loop combined (float) == all-stems combined [A:B]", f"{lc.shape[0]} frames")

# speed 75 %: duration, level, not silent; the all-stems export vs the app's own --render-wav of the song at 75 %
ref75 = read_float(os.path.join(out_dir, "render-wav-75.wav"))[0]
for name, frames_src, ref in (("speed75-combined", song_frames, ref75), ("speed75-guitar", song_frames, cached["guitar"][:song_frames]),
                              ("speed75-loop-guitar", b - a, cached["guitar"][a:b])):
    rp = report(name)
    d = read_float(rp["files"][0])[0]
    want = int(round(frames_src / 0.75))
    rms = float(np.sqrt(np.mean(d ** 2)))
    rref = float(np.sqrt(np.mean(np.asarray(ref) ** 2)))
    tail = float(np.sqrt(np.mean(d[-d.shape[0] // 4:] ** 2)))
    ok = d.shape[0] == want and rp["speed_applied"] and abs(20 * np.log10(rms / rref)) < 1.5 and tail > 1e-4
    check(ok, f"{name}: {d.shape[0]} frames == round(len / 0.75) = {want}, not silent",
          f"{d.shape[0] / SR:.3f} s, RMS {20 * np.log10(rms):.1f} dBFS vs {'--render-wav of the song at 75 %' if name == 'speed75-combined' else 'source stem'} "
          f"{20 * np.log10(rref):.1f}, last quarter {20 * np.log10(tail):.1f} dBFS")

# FLAC decodes to exactly the WAV integers
for n in names:
    f = read_int(stem_file("flac24-separate", LABEL[n]))[0]
    w = read_int(stem_file("separate-wav24", LABEL[n]))[0]
    check(np.array_equal(f, w), f"flac24 {n} decodes to the wav24 samples exactly",
          f"{os.path.getsize(stem_file('flac24-separate', LABEL[n])) / os.path.getsize(stem_file('separate-wav24', LABEL[n])) * 100:.0f} % of WAV size")
f16 = read_int(glob.glob(os.path.join(out_dir, "flac16-combined", "*"))[0])[0]
w16 = read_int(glob.glob(os.path.join(out_dir, "all-combined-wav16", "*"))[0])[0]
check(np.array_equal(f16, w16), "flac16 combined decodes to the wav16 combined samples exactly")

# mixer settings: guitar-up preset (band 25 %), guitar panned -0.5
mc = read_float(glob.glob(os.path.join(out_dir, "mixer-combined", "*"))[0])[0]
exp = np.zeros_like(mc)
for n in names:
    s = cached[n][:song_frames].astype(np.float32).astype(np.float64)
    if n == "guitar":
        gl, gr = 1.0, 0.5
    else:
        gl = gr = 0.25
    exp[:, 0] += np.float32(gl) * s[:, 0]
    exp[:, 1] += np.float32(gr) * s[:, 1]
err = float(np.max(np.abs(mc - exp)))
check(err < 1e-6, "mixer combined (guitar-up, guitar pan -0.5) == expected gains x stems", f"max diff {err:.2e}")

# via the dialog
vd = report("via-dialog")
ok = len(vd["files"]) == 2 and all(os.path.exists(f) for f in vd["files"])
if ok:
    for f in vd["files"]:
        lab = "Guitar" if f.endswith("Guitar.flac") else "Bass"
        ok &= np.array_equal(read_int(f)[0], read_int(stem_file("separate-wav24", lab))[0])
check(ok, "export through the dialog (guitar + bass, FLAC 24) == per-stem wav24", ", ".join(os.path.basename(f) for f in vd["files"]))

lines.append(f"{len(lines) - len(fails)}/{len(lines)} checks passed, {nfiles} exported files inspected")
text = "\n".join(lines)
print(text)
open(os.path.join(out_dir, "export_check.txt"), "w", encoding="utf-8").write(text + "\n")
sys.exit(1 if fails else 0)
