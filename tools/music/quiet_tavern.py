"""Renders "The Quiet Tavern": an original, calm fantasy loop for Dungeon Party's menus.

Everything is synthesised here (harp arpeggios, soft strings, bass, wooden flute, frame drum),
so the result has no third-party samples or melodies. Output: a seamless 32-bar loop.
Usage: python3 tools/music/quiet_tavern.py out.wav
then: ffmpeg -i out.wav -c:a flac -compression_level 8 assets/musics/quiet_tavern_loop.flac
(FLAC, not MP3: MP3 adds a short silence at the start, which would be heard at every loop.)
"""
import sys
import numpy as np

SR = 44100
BPM = 80.0
EIGHTH = 60.0 / BPM / 2          # 3/4 time: 6 eighths per bar
BAR = 6 * EIGHTH
BARS = 32
LOOP = BARS * BAR
TAIL = 4.0
N = int((LOOP + TAIL) * SR)
rng = np.random.default_rng(7)

def midi_hz(m):
    return 440.0 * 2 ** ((m - 69) / 12)

out = np.zeros((2, N))

def add(sig, start, gain, pan):
    """pan -1 (left) .. 1 (right), equal power."""
    if start < 0:
        start += LOOP          # wraps to the end of the loop, which leads into the start
    i = int(start * SR)
    if i >= N:
        return
    sig = sig[: N - i]
    a = (pan + 1) * np.pi / 4
    out[0, i:i + len(sig)] += sig * gain * np.cos(a)
    out[1, i:i + len(sig)] += sig * gain * np.sin(a)

_pluck_cache = {}
def pluck(m, length=2.4, bright=0.22, variant=0):
    """Harp/lute-like pluck: decaying harmonics, higher ones fading faster."""
    key = (m, length, bright, variant)
    if key in _pluck_cache:
        return _pluck_cache[key]
    f = midi_hz(m)
    t = np.arange(int(length * SR)) / SR
    sig = np.zeros_like(t)
    base_decay = 1.9 * (220.0 / f) ** 0.35
    r = np.random.default_rng(m * 10 + variant)
    for n in range(1, 13):
        fn = f * n * (1 + 0.0004 * n * n)            # slight string stiffness
        if fn > 9000:
            break
        amp = abs(np.sin(np.pi * n * bright)) / n ** 1.3
        tau = base_decay / (1 + 0.55 * (n - 1))
        sig += amp * np.exp(-t / tau) * np.sin(2 * np.pi * fn * t + r.uniform(0, 6.28))
    attack = np.minimum(1, t / 0.004)
    sig *= attack * np.minimum(1, (length - t) / 0.08)
    sig /= np.max(np.abs(sig)) + 1e-9
    _pluck_cache[key] = sig
    return sig

def flute(m, dur):
    f = midi_hz(m)
    t = np.arange(int((dur + 0.25) * SR)) / SR
    vib = 1 + 0.004 * np.sin(2 * np.pi * 5.2 * t) * np.minimum(1, np.maximum(0, (t - 0.25) / 0.4))
    phase = 2 * np.pi * f * np.cumsum(vib) / SR
    sig = np.sin(phase) + 0.30 * np.sin(2 * phase) + 0.10 * np.sin(3 * phase) + 0.04 * np.sin(4 * phase)
    noise = rng.standard_normal(len(t))
    for k in (30, 30, 30):
        noise = np.convolve(noise, np.ones(k) / k, mode="same")  # soft, dark breath
    noise *= 6
    sig += 0.9 * noise * np.sin(phase) ** 2
    env = np.minimum(1, t / 0.09) * np.clip((dur + 0.2 - t) / 0.2, 0, 1)
    env *= 0.85 + 0.15 * np.exp(-t / 0.15)            # little "chiff" at the start
    return sig * env / 1.4

def pad_tone(m, dur, detune_seed):
    f = midi_hz(m)
    t = np.arange(int((dur + 1.2) * SR)) / SR
    r = np.random.default_rng(detune_seed)
    sig = np.zeros_like(t)
    for cents in (-5, 0, 5):
        fd = f * 2 ** (cents / 1200)
        for n in range(1, 7):
            sig += np.sin(2 * np.pi * fd * n * t + r.uniform(0, 6.28)) / n ** 2.2
    env = np.minimum(1, t / 0.9) * np.clip((dur + 1.1 - t) / 1.1, 0, 1)
    swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.15 * t)
    return sig * env * swell / 6

def drum(soft=1.0):
    t = np.arange(int(0.6 * SR)) / SR
    f = 62 + 50 * np.exp(-t / 0.03)
    body = np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-t / 0.22)
    skin = rng.standard_normal(len(t)) * np.exp(-t / 0.012)
    skin = np.convolve(skin, np.ones(12) / 12, mode="same")
    return (body + 0.35 * skin) * soft

# ---- harmony: 16-bar progression, played twice
D, E, F, G, A, Bb, B, C, Cs = 62, 64, 65, 67, 69, 70, 71, 72, 73
chords = [
    (50, [D, F, A]),        # Dm
    (48, [C - 12, E, G]),   # C
    (46, [Bb - 12, D, F]),  # Bb
    (41, [F, A, C]),        # F
    (43, [G - 12, Bb - 12, D]),  # Gm
    (50, [D, F, A]),        # Dm
    (46, [Bb - 12, D, F]),  # Bb
    (45, [A - 12, Cs - 12, E]),  # A
    (50, [D, F, A]),
    (48, [C - 12, E, G]),
    (46, [Bb - 12, D, F]),
    (41, [F, A, C]),
    (43, [G - 12, Bb - 12, D]),
    (45, [A - 12, Cs - 12, E]),
    (50, [D, F, A]),
    (50, [D, F, A]),
]

# harp arpeggio pattern over the 3 chord tones (+ octave): 6 eighths per bar
pattern = [0, 1, 2, 3, 2, 1]

for bar in range(BARS):
    root, tones = chords[bar % 16]
    t0 = bar * BAR
    voicing = [tones[0], tones[1], tones[2], tones[0] + 12]
    second_half = bar >= 16
    for i, idx in enumerate(pattern):
        jitter = rng.normal(0, 0.006)
        vel = 0.55 + 0.12 * (i == 0) + rng.uniform(-0.06, 0.06)
        if second_half and i in (3, 4) and bar % 2 == 1:
            idx = 3  # small variation in the repeat
        add(pluck(voicing[idx], variant=bar % 3), t0 + i * EIGHTH + jitter, 0.20 * vel, -0.2)
    # bass on beat 1 (and beat 3 in the second half)
    add(pluck(root - 12, length=3.2, bright=0.45), t0, 0.10, 0.0)
    if second_half:
        add(pluck(root - 12 + 7, length=2.0, bright=0.45), t0 + 4 * EIGHTH, 0.055, 0.0)
    # soft strings holding the chord
    for k, m in enumerate(tones):
        p = pad_tone(m - 12 if m > 64 else m, BAR, bar * 7 + k)
        add(p, t0 - 0.3, 0.06, -0.5 + 0.5 * k)
    # frame drum, second half only
    if second_half:
        add(drum(), t0, 0.13, 0.1)
        if bar % 2 == 1:
            add(drum(0.5), t0 + 4 * EIGHTH, 0.13, 0.1)

# ---- wooden flute melody over the second 16 bars: (pitch or None, eighths)
melody = [
    [(A, 4), (D + 12, 2)],
    [(E + 12, 3), (D + 12, 1), (C, 2)],
    [(D + 12, 4), (Bb, 2)],
    [(C, 4), (A, 2)],
    [(Bb, 3), (A, 1), (G, 2)],
    [(A, 4), (F, 2)],
    [(F, 2), (G, 2), (Bb, 2)],
    [(A, 6)],
    [(D + 12, 4), (F + 12, 2)],
    [(E + 12, 3), (G + 12, 1), (E + 12, 2)],
    [(F + 12, 4), (D + 12, 2)],
    [(C, 3), (D + 12, 1), (C, 2)],
    [(Bb, 2), (D + 12, 2), (G + 12, 2)],
    [(E + 12, 3), (Cs, 1), (A, 2)],
    [(D + 12, 6)],
    [(None, 6)],
]
for i, bar_notes in enumerate(melody):
    t = (16 + i) * BAR
    for pitch, eighths in bar_notes:
        dur = eighths * EIGHTH
        if pitch is not None:
            add(flute(pitch, dur * 0.95), t + rng.normal(0, 0.008), 0.19, 0.25)
        t += dur

# ---- reverb (convolution with decaying noise), different per channel for width
ir_len = int(2.6 * SR)
ti = np.arange(ir_len) / SR
wet = np.zeros_like(out)
nfft = 1 << int(np.ceil(np.log2(N + ir_len)))
for ch in range(2):
    ir = np.random.default_rng(100 + ch).standard_normal(ir_len) * np.exp(-ti / 0.55)
    ir = np.convolve(ir, np.ones(6) / 6, mode="same")   # darker tail
    ir[: int(0.018 * SR)] = 0                           # pre-delay
    ir /= np.sqrt(np.sum(ir ** 2))
    wet[ch] = np.fft.irfft(np.fft.rfft(out[ch], nfft) * np.fft.rfft(ir, nfft), nfft)[:N]
mix = out * 0.78 + wet * 0.42

# ---- make it loop seamlessly: fold the tail back onto the start
L = int(LOOP * SR)
loop = mix[:, :L].copy()
tail = mix[:, L:]
loop[:, : tail.shape[1]] += tail

loop /= np.max(np.abs(loop))
loop = np.tanh(loop * 1.15) / np.tanh(1.15) * 0.89   # gentle limiting, about -1 dBFS peak

pcm = (loop.T * 32767).astype(np.int16)
import wave
with wave.open(sys.argv[1], "wb") as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(SR)
    w.writeframes(pcm.tobytes())
print(f"{LOOP:.1f} s loop written")
