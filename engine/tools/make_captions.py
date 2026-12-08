#!/usr/bin/env python3
"""Builds captions.txt for the CD version's spoken lines.

    make_captions.py <transcripts.tsv> <floppy texts.tsv> [fixes.tsv] > captions.txt

transcripts.tsv: "<clip number><TAB><text>" per clip, from any speech-to-text run over audio001.002 (one WAV per entry
of audio001.map, 8-bit unsigned mono at 11025 Hz).
floppy texts.tsv: "<resource><TAB><entry><TAB><text>" for every text resource of the floppy release (which printed
most of these lines; the CD data dropped those texts).

A clip whose transcript is close to a floppy text gets that text (the game's own wording and punctuation); the others
keep the transcript. A third column says how the floppy showed the line: "bubble" for the shop clerks' lines
(text resources 201 and 203-212, printed in a speech bubble with a tail pointing at the clerk), "box" for the rest
(the same bubble window, centred, no tail); a line kept from its transcript takes the style of the nearest clip. fixes.tsv ("<clip number><TAB><text>") overrides any line by hand, for words the transcriber
misheard. A fourth column, when the floppy wording was used, holds the words as spoken on the CD (the transcript), for
the "as spoken" captions setting. The output is game text: keep it beside the game, not in the source tree.
"""
import difflib
import re
import sys

BUBBLE_TEXTS = {201, 203, 204, 205, 206, 207, 208, 209, 210, 211, 212}
MATCH = 0.75   # similarity (0..1) of the word sequences needed to use the floppy wording

# What the transcriber was primed with; a "transcript" that is mostly these names is the prompt echoed back over a
# clip with no speech in it.
PROMPT_NAMES = ["monolith burgers", "z-mart", "qt clothing", "hi-tech u", "black's market", "piggy bank",
                "rent office", "employment office", "socket city", "pawn shop", "security apartments",
                "low-cost housing", "jones in the fast lane"]


def words(s):
    return re.findall(r"[a-z0-9']+", s.lower().replace("-", " ").replace(".", ""))


def echoed_prompt(t):
    low = t.lower()
    return sum(n in low for n in PROMPT_NAMES) >= 3


def clean(t):
    t = re.sub(r"\s+", " ", t).strip()
    return t[0].upper() + t[1:] if t else t


def main():
    clips = {}
    for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
        n, _, t = line.rstrip("\n").partition("\t")
        if n.strip().isdigit():
            clips[int(n)] = t
    texts = {}
    for line in open(sys.argv[2], encoding="latin-1"):
        parts = line.rstrip("\n").split("\t", 2)
        if len(parts) == 3 and parts[2].strip() and "%" not in parts[2]:
            texts[(int(parts[0]), int(parts[1]))] = parts[2].strip()
    cand = [(k, v, " ".join(words(v))) for k, v in texts.items()]

    used_text = used_transcript = dropped = 0
    out = ["# Captions for the CD speech clips: <clip number><TAB><text><TAB>bubble|box[<TAB>as spoken]. Made by tools/make_captions.py."]
    style = {}
    spoken = {}   # clip -> its transcript, where the line took the floppy wording instead
    for n in sorted(clips):
        t = clean(clips[n])
        if not t or echoed_prompt(t) or not words(t):
            dropped += 1
            continue
        w = " ".join(words(t))
        best, best_r, best_k = None, 0.0, None
        for k, v, vw in cand:
            r = difflib.SequenceMatcher(None, w, vw).ratio()
            if r > best_r:
                best, best_r, best_k = v, r, k
        if best is not None and best_r >= MATCH:
            style[n] = "bubble" if best_k[0] in BUBBLE_TEXTS else "box"
            out.append("%d\t%s" % (n, re.sub(r"\s+", " ", best)))
            spoken[n] = t
            used_text += 1
        else:
            out.append("%d\t%s" % (n, t))
            used_transcript += 1
    for i, line in enumerate(out):
        n = line.partition("\t")[0]
        if not n.isdigit():
            continue
        n = int(n)
        if n not in style:
            near = min(style, key=lambda m: abs(m - n)) if style else None
            style[n] = style[near] if near is not None else "box"
    if len(sys.argv) > 3:
        fixes = {}
        for line in open(sys.argv[3], encoding="utf-8"):
            n, _, t = line.rstrip("\n").partition("\t")
            if n.strip().isdigit() and t.strip():
                fixes[int(n)] = t.strip()
        for i, line in enumerate(out):
            n = line.partition("\t")[0]
            if n.isdigit() and int(n) in fixes:
                out[i] = "%s\t%s" % (n, fixes[int(n)])
                spoken.pop(int(n), None)   # a hand-fixed line is what is said
        print("captions: %d lines fixed by hand" % len(fixes), file=sys.stderr)
    for i, line in enumerate(out):
        n = line.partition("\t")[0]
        if n.isdigit():
            sp = spoken.get(int(n), "")
            if sp and words(sp) == words(line.partition("\t")[2]):
                sp = ""
            out[i] = "%s\t%s" % (line, style[int(n)]) + ("\t" + sp if sp else "")
    sys.stdout.write("\n".join(out) + "\n")
    print("captions: %d from the floppy texts, %d from the transcripts, %d clips without speech"
          % (used_text, used_transcript, dropped), file=sys.stderr)


if __name__ == "__main__":
    main()
