# Fits a tone shaping (8 octave bands, dB) of stand-in wave <wave> to how patch <patch> sounds with the ROMs.
# usage: wavefit.py patch wave seed generations   (dev only, needs the ROMs; JONES_FIT_LOG / JONES_FIT_SECS: song passages)
# Writes wfit-<patch>-<wave>-<seed>.json here; the shaping, if it helps the songs, goes into src/mt32_waveeq.inc.
# JONES_FIT_INIT="db0 .. db7": start from that tone shaping.
import json, os, subprocess, sys, numpy as np
B = os.getcwd(); J = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../.."))
patch, wave, seed, gens = map(int, sys.argv[1:5])
rng = np.random.default_rng(seed)
D = 12   # 8 tone bands (-15..15 dB), 4 gain-curve points (-20..20 dB)
def line(x):
    x = np.clip(x, 0, 1)
    return " ".join(["%.2f" % (-15 + 30 * v) for v in x[:8]] + ["%.2f" % (-20 + 40 * v) for v in x[8:]])
init = np.full(D, 0.5)
if os.environ.get("JONES_FIT_INIT"):
    v = [float(t) for t in os.environ["JONES_FIT_INIT"].split()]
    init[:8] = [(a + 15) / 30 for a in v[:8]]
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
raw = os.path.join(B, "w%d-%d-%d.raw" % (patch, wave, seed))
env = dict(os.environ, JONES_FIT_WAVE=str(wave), SDL_AUDIODRIVER="dummy", JONES_SF2="/usr/share/sounds/sf2/FluidR3_GM.sf2", JONES_MT32_ROMS=J + "/re/mt32-roms")
def render(xs):
    p = subprocess.run([J + "/engine/build/timbrefit", J + "/jonescd", str(patch), "100", "60", "0", raw],
                       input="\n".join(line(x) for x in xs) + "\n", env=env, capture_output=True, text=True)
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
lam = 12; mu = lam // 2
w = np.log(mu + 0.5) - np.log(np.arange(1, mu + 1)); w /= w.sum(); mueff = 1 / (w ** 2).sum()
cc = (4 + mueff / D) / (D + 4 + 2 * mueff / D); cs = (mueff + 2) / (D + mueff + 5)
c1 = 2 / ((D + 1.3) ** 2 + mueff); cmu = min(1 - c1, 2 * (mueff - 2 + 1 / mueff) / ((D + 2) ** 2 + mueff))
damps = 1 + 2 * max(0, np.sqrt((mueff - 1) / (D + 1)) - 1) + cs; chiN = np.sqrt(D) * (1 - 1 / (4 * D) + 1 / (21 * D * D))
m = init.copy(); sigma = 0.12; C = np.eye(D); pc = np.zeros(D); ps = np.zeros(D)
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
json.dump({"patch": patch, "wave": wave, "score": float(best[0]), "base": float(scores([init])[0]), "eq": line(best[1])}, open(os.path.join(B, "wfit-%d-%d-%d.json" % (patch, wave, seed)), "w"))
os.remove(raw)
