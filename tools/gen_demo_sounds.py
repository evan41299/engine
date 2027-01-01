#!/usr/bin/env python3
"""Synthesizes the Demo's sound effects and writes them as QOA (no dependencies).

    python3 tools/gen_demo_sounds.py            -> projects/Demo/assets/audio/*.qoa
    python3 tools/gen_demo_sounds.py --wav      (also writes .wav, to listen in any player)

QOA ("Quite OK Audio", qoaformat.org): ~3.2 bits per sample, lossy, decodes with a few integer ops.
The encoder below is the reference algorithm (qoa.h) in Python: LMS prediction per channel, then each
slice of 20 samples picks the best of 16 scale factors for its 3-bit residuals.
"""
import argparse
import math
import random
import struct
from pathlib import Path

RATE = 22050  # effects: nothing above ~11 kHz worth keeping, half the bytes of 44.1 kHz

# ---- QOA encoder ----------------------------------------------------------------------------------
SLICE, SLICES_PER_FRAME = 20, 256
SCALEFACTORS = [1, 7, 21, 45, 84, 138, 211, 304, 421, 562, 731, 928, 1157, 1419, 1715, 2048]
RECIPROCAL = [((1 << 16) + s - 1) // s for s in SCALEFACTORS]
QUANT = [7, 7, 7, 5, 5, 3, 3, 1, 0, 0, 2, 2, 4, 4, 6, 6, 6]  # residual -8..8 -> 3 bits
def _round(x): return int(math.floor(abs(x) + 0.5)) * (1 if x >= 0 else -1)
DEQUANT = [[_round(s * m) for m in (0.75, -0.75, 2.5, -2.5, 4.5, -4.5, 7, -7)] for s in SCALEFACTORS]


def _clamp(v, lo, hi): return lo if v < lo else hi if v > hi else v
def _sign(v): return (v > 0) - (v < 0)


def _div(v, sf):  # rounds away from zero, as qoa.h does
    n = (v * RECIPROCAL[sf] + (1 << 15)) >> 16
    return n + _sign(v) - _sign(n)


class _Lms:
    def __init__(self):
        self.history, self.weights = [0, 0, 0, 0], [0, 0, -(1 << 13), 1 << 14]

    def predict(self): return sum(w * h for w, h in zip(self.weights, self.history)) >> 13

    def update(self, sample, residual):
        delta = residual >> 4
        self.weights = [w + (-delta if h < 0 else delta) for w, h in zip(self.weights, self.history)]
        self.history = self.history[1:] + [sample]

    def copy(self):
        c = _Lms()
        c.history, c.weights = self.history[:], self.weights[:]
        return c

    def packed(self):
        h = w = 0
        for i in range(4):
            h, w = (h << 16) | (self.history[i] & 0xFFFF), (w << 16) | (self.weights[i] & 0xFFFF)
        return struct.pack(">QQ", h, w)


def encode_qoa(samples, rate=RATE):
    """Mono int16 samples -> QOA bytes."""
    out = bytearray(b"qoaf" + struct.pack(">I", len(samples)))
    lms = _Lms()
    for start in range(0, len(samples), SLICE * SLICES_PER_FRAME):
        frame = samples[start:start + SLICE * SLICES_PER_FRAME]
        slices = (len(frame) + SLICE - 1) // SLICE
        out += struct.pack(">Q", (1 << 56) | (rate << 32) | (len(frame) << 16) | (8 + 16 + 8 * slices))
        out += lms.packed()
        for s0 in range(0, len(frame), SLICE):
            part = frame[s0:s0 + SLICE]
            best = None
            for sf in range(16):
                trial, err, bits = lms.copy(), 0, sf
                for x in part:
                    p = trial.predict()
                    q = QUANT[_clamp(_div(x - p, sf), -8, 8) + 8]
                    d = DEQUANT[sf][q]
                    r = _clamp(p + d, -32768, 32767)
                    err += (x - r) ** 2
                    if best and err >= best[0]:
                        break
                    trial.update(r, d)
                    bits = (bits << 3) | q
                else:
                    best = (err, bits << (3 * (SLICE - len(part))), trial)
            lms = best[2]
            out += struct.pack(">Q", best[1])
    return bytes(out)


def write_wav(path, samples, rate=RATE):
    data = struct.pack(f"<{len(samples)}h", *samples)
    path.write_bytes(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " +
                     struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16) + b"data" + struct.pack("<I", len(data)) + data)


# ---- synthesis ------------------------------------------------------------------------------------
def to_pcm(signal, gain=1.0):
    peak = max(1e-9, max(abs(x) for x in signal))
    return [int(_clamp(x / peak * gain, -1, 1) * 32767) for x in signal]


def boom(seconds=1.6, seed=3):
    """A crack, a falling thump and a long rumble: low-passed noise whose cutoff closes as it dies."""
    rng, out, lp1, lp2, phase = random.Random(seed), [], 0.0, 0.0, 0.0
    for i in range(int(seconds * RATE)):
        t = i / RATE
        noise = rng.uniform(-1, 1)
        cutoff = 60 + 3000 * math.exp(-t * 9)                 # bright at first, then only the low end
        a = 1 - math.exp(-2 * math.pi * cutoff / RATE)
        lp1 += a * (noise - lp1)
        lp2 += a * (lp1 - lp2)                                # two poles: a steeper roll-off
        phase += 2 * math.pi * (38 + 70 * math.exp(-t * 14)) / RATE
        thump = math.sin(phase) * math.exp(-t * 5)
        crack = noise * math.exp(-t * 90)
        rumble = lp2 * 3.5 * math.exp(-t * 2.2) * min(1, t * 200)
        out.append(0.9 * thump + 0.5 * crack + rumble)
    return to_pcm(out, 0.95)


def fuse(seconds=1.0, seed=7):
    """A sputtering hiss with pops, made to loop: the end crossfades into the start."""
    rng, raw, hp, prev, lp = random.Random(seed), [], 0.0, 0.0, 0.0
    n, fade = int(seconds * RATE), int(0.1 * RATE)
    for i in range(n + fade):
        x = rng.uniform(-1, 1)
        hp = 0.92 * (hp + x - prev)                           # high-pass: sizzle, no rumble
        prev = x
        lp += 0.5 * (hp - lp)                                 # and soften the top
        sputter = 0.55 + 0.45 * math.sin(2 * math.pi * 7.3 * i / RATE + 2 * math.sin(2 * math.pi * 1.1 * i / RATE))
        pop = rng.uniform(-1, 1) * 3 if rng.random() < 0.0009 else 0
        raw.append(lp * sputter + pop * 0.4)
    looped = [raw[i] * (i / fade) + raw[n + i] * (1 - i / fade) if i < fade else raw[i] for i in range(n)]
    return to_pcm(looped, 0.5)


SOUNDS = {"boom": boom, "fuse": fuse}

if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", type=Path, default=Path(__file__).resolve().parent.parent / "projects/Demo/assets/audio")
    ap.add_argument("--wav", action="store_true")
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    for name, make in SOUNDS.items():
        pcm = make()
        qoa = encode_qoa(pcm)
        (args.out / f"{name}.qoa").write_bytes(qoa)
        if args.wav:
            write_wav(args.out / f"{name}.wav", pcm)
        print(f"{name}.qoa: {len(pcm) / RATE:.2f} s, {len(qoa)} bytes ({len(qoa) * 8 / len(pcm):.2f} bits/sample; WAV: {len(pcm) * 2})")
