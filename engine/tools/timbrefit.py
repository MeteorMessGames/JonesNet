# Fits a timbre of our own (synth partials only) to sound like built-in timbre <index> as patch <patch> plays it.
# usage: timbrefit.py patch index npartials seed generations   (dev only: needs the MT-32 ROMs for the reference)
# JONES_USAGE=usage.json: per patch {"keys": [...], "vel": n} (from JONES_MIDILOG logs); writes fit-<patch>-<index>-<seed>.json
# in the current folder. The best per index, if it helps the songs, goes into src/mt32_fitted.inc. JONES_FIT_ON=<ms> note length.
# JONES_FIT_INIT=<timbre hex>: start from that timbre (JONES_FIT_SIGMA, default 0.12). JONES_FIT_PCM=<wave>: one PCM
# partial on that wave (our drum timbres; with tools/timbrefit JONES_FIT_KEYS for rhythm keys).
import json, os, subprocess, sys, numpy as np
B = os.getcwd(); J = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../.."))
patch, index, npart, seed, gens = map(int, sys.argv[1:6])
use = json.load(open(os.environ["JONES_USAGE"]))[str(patch)]
keys = ",".join(map(str, use["keys"])); vels = str(use["vel"])
rng = np.random.default_rng(seed)
# variable parameters of one partial: (name, lo, hi)
P = [("coarse", 12, 60), ("fine", 0, 100), ("wave", 0, 1), ("pw", 0, 100), ("lforate", 0, 100), ("lfodepth", 0, 30),
     ("cutoff", 0, 100), ("res", 0, 30), ("tvfkf", 0, 14), ("envdepth", 0, 100), ("envvelo", 0, 100)] + \
    [("ft%d" % i, 0, 100) for i in range(5)] + [("fl%d" % i, 0, 100) for i in range(4)] + \
    [("level", 0, 100), ("velo", 0, 100)] + [("at%d" % i, 0, 100) for i in range(5)] + [("al%d" % i, 0, 100) for i in range(4)]
D = len(P) * npart
PCM = int(os.environ.get("JONES_FIT_PCM", "-1"))   # one PCM partial playing that wave (our drum timbres)
def timbre(x):
    t = bytearray(246); t[0:10] = b"JonesFit  "
    t[10] = 2 if PCM >= 0 else 0; t[11] = 0; t[12] = (1 << npart) - 1; t[13] = 0
    for k in range(4):
        o = 14 + 58 * k
        v = {}
        if k < npart:
            for j, (n, lo, hi) in enumerate(P):
                v[n] = int(round(lo + np.clip(x[k * len(P) + j], 0, 1) * (hi - lo)))
        else:
            v = {n: lo for n, lo, hi in P}; v["coarse"] = 36
        if PCM >= 0 and k == 0: t[o:o + 8] = bytes([v["coarse"], v["fine"], 3, 0, 0, PCM, 0, 7])   # fixed pitch, no bender
        else: t[o:o + 8] = bytes([v["coarse"], v["fine"], 11, 1, v["wave"], 0, v["pw"], 7])
        t[o + 8:o + 20] = bytes([0, 0, 0, 0, 0, 0, 0, 50, 50, 50, 50, 50])          # pitch envelope: flat
        t[o + 20:o + 23] = bytes([v["lforate"], v["lfodepth"], 0])
        t[o + 23:o + 41] = bytes([v["cutoff"], v["res"], v["tvfkf"], 64, 7, v["envdepth"], v["envvelo"], 0, 0] +
                                 [v["ft%d" % i] for i in range(5)] + [v["fl%d" % i] for i in range(4)])
        t[o + 41:o + 58] = bytes([v["level"], v["velo"], 64, 12, 64, 12, 0, 0] + [v["at%d" % i] for i in range(5)] + [v["al%d" % i] for i in range(4)])
    return bytes(t)
def melfb(n=2048, bands=40, sr=44100):
    hz = lambda m: 700 * (10 ** (m / 2595) - 1); mm = lambda f: 2595 * np.log10(1 + f / 700)
    pts = hz(np.linspace(mm(40), mm(16000), bands + 2)); fr = np.fft.rfftfreq(n, 1 / sr); M = np.zeros((bands, len(fr)))
    for i in range(bands):
        a, c, b = pts[i:i + 3]; M[i] = np.clip(np.minimum((fr - a) / (c - a), (b - fr) / (b - c)), 0, None)
    return M
FB = melfb()
def spec(x):
    fr = np.lib.stride_tricks.sliding_window_view(x, 2048)[::512] * np.hanning(2048)
    return FB @ (np.abs(np.fft.rfft(fr, axis=1)) ** 2).T
raw = os.path.join(B, "r%d-%d-%d.raw" % (patch, index, seed))
env = dict(os.environ, SDL_AUDIODRIVER="dummy", JONES_SF2="/usr/share/sounds/sf2/FluidR3_GM.sf2", JONES_MT32_ROMS=J + "/re/mt32-roms")
def render(xs):
    p = subprocess.run([J + "/engine/build/timbrefit", J + "/jonescd", str(patch), vels, keys, str(index), raw],
                       input="\n".join(timbre(x).hex() for x in xs) + "\n", env=env, capture_output=True, text=True)
    seg = int(p.stdout.split()[-1]); a = np.fromfile(raw, np.int16).astype(np.float32)
    return seg, a
seg, a = render([])
R = spec(a[:seg]); floor = R.max() * 1e-6; rd = 10 * np.log10(R + floor)
def scores(xs):
    _, a = render(xs); out = []
    for i in range(len(xs)):
        S = spec(a[seg * (i + 1): seg * (i + 2)])
        out.append(np.abs(rd - 10 * np.log10(S + floor)).mean())
    return np.array(out)
# CMA-ES
lam = 24; mu = lam // 2
w = np.log(mu + 0.5) - np.log(np.arange(1, mu + 1)); w /= w.sum(); mueff = 1 / (w ** 2).sum()
cc = (4 + mueff / D) / (D + 4 + 2 * mueff / D); cs = (mueff + 2) / (D + mueff + 5)
c1 = 2 / ((D + 1.3) ** 2 + mueff); cmu = min(1 - c1, 2 * (mueff - 2 + 1 / mueff) / ((D + 2) ** 2 + mueff))
damps = 1 + 2 * max(0, np.sqrt((mueff - 1) / (D + 1)) - 1) + cs; chiN = np.sqrt(D) * (1 - 1 / (4 * D) + 1 / (21 * D * D))
m = rng.uniform(0.3, 0.7, D); sigma = 0.25;
if os.environ.get("JONES_FIT_INIT"):   # warm start: a fitted timbre's hex; partials beyond its own start quiet
    t0 = bytes.fromhex(os.environ["JONES_FIT_INIT"]); n0 = bin(t0[12]).count("1")
    def get(o, n):
        k = {"coarse": 0, "fine": 1, "wave": 4, "pw": 6, "lforate": 20, "lfodepth": 21, "cutoff": 23, "res": 24, "tvfkf": 25,
             "envdepth": 28, "envvelo": 29, "level": 41, "velo": 42}
        if n in k: return t0[o + k[n]]
        if n.startswith("ft"): return t0[o + 32 + int(n[2])]
        if n.startswith("fl"): return t0[o + 37 + int(n[2])]
        if n.startswith("at"): return t0[o + 49 + int(n[2])]
        if n.startswith("al"): return t0[o + 54 + int(n[2])]
    for k in range(npart):
        for j, (n, lo, hi) in enumerate(P):
            if k < n0: m[k * len(P) + j] = (get(14 + 58 * k, n) - lo) / (hi - lo)
            elif n == "level": m[k * len(P) + j] = 0.3
    m = np.clip(m, 0, 1); sigma = float(os.environ.get("JONES_FIT_SIGMA", "0.12"))
C = np.eye(D); pc = np.zeros(D); ps = np.zeros(D)
best = (1e9, None)
for g in range(gens):
    evals, Bm = np.linalg.eigh(C); evals = np.maximum(evals, 1e-12); Dm = np.sqrt(evals)
    z = rng.standard_normal((lam, D)); y = z @ np.diag(Dm) @ Bm.T; xs = m + sigma * y
    f = scores([np.clip(x, 0, 1) for x in xs])
    idx = np.argsort(f)
    if f[idx[0]] < best[0]: best = (f[idx[0]], np.clip(xs[idx[0]], 0, 1))
    yw = (w[:, None] * y[idx[:mu]]).sum(0); m = m + sigma * yw
    Cinvsqrt = Bm @ np.diag(1 / Dm) @ Bm.T
    ps = (1 - cs) * ps + np.sqrt(cs * (2 - cs) * mueff) * (Cinvsqrt @ yw)
    hs = np.linalg.norm(ps) / np.sqrt(1 - (1 - cs) ** (2 * (g + 1))) / chiN < 1.4 + 2 / (D + 1)
    pc = (1 - cc) * pc + hs * np.sqrt(cc * (2 - cc) * mueff) * yw
    C = (1 - c1 - cmu) * C + c1 * (np.outer(pc, pc) + (1 - hs) * cc * (2 - cc) * C) + cmu * (w[:, None, None] * np.einsum("ki,kj->kij", y[idx[:mu]], y[idx[:mu]])).sum(0)
    sigma *= np.exp((cs / damps) * (np.linalg.norm(ps) / chiN - 1)); sigma = min(sigma, 0.5)
    if g % 10 == 0 or g == gens - 1: print("gen %d best %.2f sigma %.3f" % (g, best[0], sigma), flush=True)
json.dump({"patch": patch, "index": index, "score": float(best[0]), "timbre": timbre(best[1]).hex()}, open(os.path.join(B, "fit-%d-%d-%d.json" % (patch, index, seed)), "w"))
os.remove(raw)
