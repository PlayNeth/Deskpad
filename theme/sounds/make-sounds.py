#!/usr/bin/env python3
"""Deskpad's sound theme, drawn from scratch: synthesized here (numpy and scipy), encoded by ffmpeg to Ogg
Vorbis. The results are shipped in theme/sounds/deskpad/stereo; this script makes them again.

Starting Deskpad, logging off and shutting down, each with a sound for the morning (dawn: A-flat major 7 to
E-flat), the afternoon (horizon: F major 7 to C) and the night (twilight: E minor 9 to G). The startup: a pad
swelling out of silence, bells rising over it, then opening onto the second chord with a harp arpeggio up and
down and a chime tune coming to rest; shutting down turns it around; logging off is a short goodbye.
And the rest, short and nearly dry, with voices of their own (an electric piano, water drops, glides, beeps, paper):
the message boxes (soft "background" sounds, a firmer "foreground" one for errors), a notification, the battery
alarms, emptying the Trash, windows opening, closing and moving, and a device plugged in and out."""
import os, subprocess, sys
import numpy as np
from scipy.signal import fftconvolve, butter, sosfilt

SR = 48000
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "deskpad", "stereo")
rng = np.random.default_rng(2000)   # (the same sounds every time)


def hz(note):
    """'Eb4' -> Hz"""
    names = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
    n = names[note[0]]
    i = 1
    while note[i] in "#b":
        n += 1 if note[i] == "#" else -1
        i += 1
    return 440.0 * 2 ** ((n + 12 * (int(note[i:]) + 1) - 69) / 12)


def env(n, attack, release, start_release=None):
    """attack then hold then release (seconds); n samples"""
    t = np.arange(n) / SR
    e = np.clip(t / max(attack, 1e-4), 0, 1) ** 2   # (a soft start)
    if start_release is not None:
        r = np.clip(1 - (t - start_release) / release, 0, 1)
        e *= r * r
    return e


def pad_voice(f, dur, attack, rel_at, release, bright=1.5, detune=0.07):
    """three slightly detuned additive saws, harmonics rolled off (warm), a slow chorus"""
    n = int(dur * SR)
    t = np.arange(n) / SR
    out = np.zeros(n)
    for d in (-detune, 0.0, detune):
        fd = f * 2 ** (d / 12)
        phase0 = rng.uniform(0, 2 * np.pi)
        wob = 1 + 0.0012 * np.sin(2 * np.pi * rng.uniform(0.15, 0.35) * t + rng.uniform(0, 6))
        ph = 2 * np.pi * np.cumsum(fd * wob) / SR + phase0
        for h in range(1, 24):
            if fd * h > 9000:
                break
            out += np.sin(h * ph) / h ** bright
    return out * env(n, attack, release, rel_at) / 3


def bell(f, dur=3.5, index=2.2, ratio=3.5, tau=1.1):
    """FM bell: the brightness fades faster than the note"""
    n = int(dur * SR)
    t = np.arange(n) / SR
    mod = index * np.exp(-t / (tau * 0.35)) * np.sin(2 * np.pi * f * ratio * t)
    s = np.sin(2 * np.pi * f * t + mod) + 0.25 * np.sin(2 * np.pi * f * 2.756 * t) * np.exp(-t / (tau * 0.3))
    a = np.minimum(t / 0.004, 1) * np.exp(-t / tau)
    return s * a


def chime(f, dur=4.0, tau=1.9):
    """a celesta-like bar: its own inharmonic partials, the high ones gone first; a soft octave under it"""
    n = int(dur * SR)
    t = np.arange(n) / SR
    s = np.zeros(n)
    for ratio, amp, decay in ((1.0, 1.0, 1.0), (2.0, 0.35, 0.6), (2.76, 0.30, 0.35), (5.4, 0.12, 0.18),
                              (8.93, 0.05, 0.09)):
        s += amp * np.sin(2 * np.pi * f * ratio * t + rng.uniform(0, 6)) * np.exp(-t / (tau * decay))
    a = np.minimum(t / 0.003, 1)
    return s * a / 1.6


def pluck(f, dur=2.0, tau=0.7):
    """a harp-like pluck for the arpeggio: bright at first, mellowing as it rings"""
    n = int(dur * SR)
    t = np.arange(n) / SR
    s = np.zeros(n)
    for h in range(1, 14):
        if f * h > 12000:
            break
        s += np.sin(2 * np.pi * f * h * t) / h ** 1.6 * np.exp(-t * h / (tau * 2.2)) * (1 + 0.6 * (h == 2))
    return s * np.minimum(t / 0.002, 1) * np.exp(-t / tau)


def place(buf, sig, at, gain, pan):
    """sig into the stereo buffer at `at` seconds, panned -1 (left) .. 1 (right), equal power"""
    i = int(at * SR)
    j = min(len(buf), i + len(sig))
    l, r = np.cos((pan + 1) * np.pi / 4), np.sin((pan + 1) * np.pi / 4)
    buf[i:j, 0] += sig[: j - i] * gain * l
    buf[i:j, 1] += sig[: j - i] * gain * r


def reverb(dry, seconds=3.2, wet=0.38):
    """a hall: decaying noise, a little different on each side, darker as it fades"""
    n = int(seconds * SR)
    t = np.arange(n) / SR
    out = np.zeros_like(dry)
    lp = butter(2, 6000, "low", fs=SR, output="sos")
    for ch in range(2):
        ir = rng.standard_normal(n) * np.exp(-t * 6.9 / seconds)
        ir = sosfilt(lp, ir)
        dark = sosfilt(butter(2, 1500, "low", fs=SR, output="sos"), ir)
        mix = np.clip(t / seconds * 1.6, 0, 1)   # (high end dies first)
        ir = ir * (1 - mix) + dark * mix
        ir[: int(0.012 * SR)] = 0   # (pre-delay)
        ir /= np.sqrt(np.sum(ir ** 2))
        out[:, ch] = fftconvolve(dry[:, ch], ir)[: len(dry)]
    return dry * (1 - wet) + out * wet * 2.2


def finish(buf, name, out=None, peak_db=-1.0):
    # (small speakers can't play the deep end: it would only muddy the rest) a high-pass, and the low mids eased
    buf = sosfilt(butter(2, 70, "high", fs=SR, output="sos"), buf, axis=0)
    low = sosfilt(butter(2, 250, "low", fs=SR, output="sos"), buf, axis=0)
    buf = buf - 0.4 * low
    buf /= np.max(np.abs(buf)) / 10 ** (peak_db / 20)   # (the big ones at -1 dBFS; the small ones quieter)
    fade = int(min(0.4, len(buf) / SR * 0.25) * SR)
    buf[-fade:] *= np.linspace(1, 0, fade)[:, None] ** 2
    out = out or OUT
    os.makedirs(out, exist_ok=True)
    wav = os.path.join(out, name + ".wav")
    pcm = (np.clip(buf, -1, 1) * 32767).astype("<i2")
    import wave
    with wave.open(wav, "wb") as w:
        w.setnchannels(2), w.setsampwidth(2), w.setframerate(SR)
        w.writeframes(pcm.tobytes())
    oga = os.path.join(out, name + ".oga")
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", wav, "-c:a", "libvorbis", "-q:a", "6", "-f", "ogg", oga],
                   check=True)
    if "--keep-wav" not in sys.argv:
        os.remove(wav)
    print(oga)


# the startup's notes: two chords (the first swelling in, the second opening up), the bells rising over the first
# (the last two struck together as it opens), the arpeggio, and the chimes' tune, its last note the long one
STARTUPS = {
    "dawn": dict(   # A-flat major 7 to E-flat: the one Deskpad uses
        a=("Ab2", "Eb3", "G3", "C4", "Eb4"), a_bass="Ab1", b=("Eb2", "Bb2", "G3", "F4", "Bb4", "D5"), b_bass="Eb2",
        bells=("Eb5", "G5", "Bb5", "C6", "Bb5", "Eb6"),
        arp=("Eb4", "Bb4", "F5", "G5", "Bb5", "D6", "F6", "G6", "F6", "D6", "Bb5", "G5", "F5", "Bb4", "G4", "Eb4"),
        tune=("Bb5", "Eb6", "D6", "Bb5", "C6", "G5", "Eb6"),
        down=("Eb6", "D6", "Bb5", "G5", "F5", "Eb5"), bye=("Bb5", "G5", "Eb5")),
    "horizon": dict(   # F major 7 to C: plain and open
        a=("F2", "C3", "E3", "A3", "C4"), a_bass="F1", b=("C2", "G2", "E3", "D4", "G4", "C5"), b_bass="C2",
        bells=("C5", "E5", "G5", "A5", "G5", "C6"),
        arp=("C4", "G4", "D5", "E5", "G5", "C6", "D6", "E6", "D6", "C6", "G5", "E5", "D5", "G4", "E4", "C4"),
        tune=("E6", "D6", "G5", "A5", "C6", "D6", "C6"),
        down=("E6", "D6", "C6", "A5", "G5", "C5"), bye=("G5", "E5", "C5")),
    "lift": dict(   # C to D: the step up, brighter, a little triumphant
        a=("C3", "G3", "D4", "E4", "G4"), a_bass="C2", b=("D2", "A2", "F#3", "E4", "A4", "D5"), b_bass="D2",
        bells=("G5", "A5", "C6", "D6", "A5", "D6"),
        arp=("D4", "A4", "E5", "F#5", "A5", "D6", "E6", "F#6", "E6", "D6", "A5", "F#5", "E5", "A4", "F#4", "D4"),
        tune=("F#6", "E6", "A5", "D6", "E6", "A5", "D6")),
    "twilight": dict(   # E minor 9 to G: dusky, then warm
        a=("E2", "B2", "D3", "G3", "F#4"), a_bass="E1", b=("G2", "D3", "B3", "A4", "D5", "G5"), b_bass="G2",
        bells=("B4", "D5", "F#5", "G5", "D5", "G5"),
        arp=("G3", "D4", "A4", "B4", "D5", "G5", "A5", "B5", "A5", "G5", "D5", "B4", "A4", "D4", "B3", "G3"),
        tune=("B5", "A5", "D5", "G5", "A5", "F#5", "G5"),
        down=("B5", "A5", "G5", "E5", "D5", "G4"), bye=("D5", "B4", "G4")),
    "glass": dict(   # G minor 7 to B-flat: cool and airy
        a=("G2", "D3", "F3", "Bb3", "D4"), a_bass="G1", b=("Bb1", "F2", "D3", "C4", "F4", "Bb4"), b_bass="Bb1",
        bells=("D5", "F5", "G5", "Bb5", "F5", "Bb5"),
        arp=("Bb3", "F4", "C5", "D5", "F5", "Bb5", "C6", "D6", "C6", "Bb5", "F5", "D5", "C5", "F4", "D4", "Bb3"),
        tune=("D6", "C6", "F5", "G5", "Bb5", "A5", "Bb5")),
    "harbor": dict(   # D-flat major 7 to A-flat: deep and calm
        a=("Db3", "Ab3", "C4", "F4", "Ab4"), a_bass="Db2", b=("Ab1", "Eb2", "C3", "Bb3", "Eb4", "Ab4"), b_bass="Ab1",
        bells=("Ab4", "C5", "Eb5", "F5", "Eb5", "Ab5"),
        arp=("Ab3", "Eb4", "Bb4", "C5", "Eb5", "Ab5", "Bb5", "C6", "Bb5", "Ab5", "Eb5", "C5", "Bb4", "Eb4", "C4", "Ab3"),
        tune=("C6", "Bb5", "Eb5", "F5", "Ab5", "G5", "Ab5")),
    "meadow": dict(   # B-flat major 7 to F: sunny, folk-like
        a=("Bb2", "F3", "A3", "D4", "F4"), a_bass="Bb1", b=("F2", "C3", "A3", "G4", "C5", "F5"), b_bass="F2",
        bells=("F5", "A5", "C6", "D6", "C6", "F6"),
        arp=("F3", "C4", "G4", "A4", "C5", "F5", "G5", "A5", "G5", "F5", "C5", "A4", "G4", "C4", "A3", "F3"),
        tune=("A5", "G5", "C5", "F5", "G5", "E5", "F5")),
    "aurora": dict(   # A suspended to E: open fifths, then shining
        a=("A2", "E3", "B3", "E4", "A4"), a_bass="A1", b=("E2", "B2", "G#3", "F#4", "B4", "E5"), b_bass="E2",
        bells=("E5", "F#5", "A5", "B5", "G#5", "E6"),
        arp=("E4", "B4", "F#5", "G#5", "B5", "E6", "F#6", "G#6", "F#6", "E6", "B5", "G#5", "F#5", "B4", "G#4", "E4"),
        tune=("G#5", "B5", "F#6", "E6", "B5", "C#6", "E6")),
    "summit": dict(   # A-flat add 9 to B-flat: the step up from below, grand
        a=("Ab2", "Eb3", "C4", "Eb4", "Bb4"), a_bass="Ab1", b=("Bb1", "F2", "D3", "C4", "F4", "Bb4"), b_bass="Bb1",
        bells=("Eb5", "F5", "Ab5", "C6", "F5", "Bb5"),
        arp=("Bb3", "D4", "F4", "C5", "D5", "F5", "Bb5", "D6", "C6", "Bb5", "F5", "D5", "C5", "F4", "D4", "Bb3"),
        tune=("F5", "Bb5", "C6", "D6", "C6", "Eb6", "D6")),
    "lagoon": dict(   # C minor 9 to A-flat major 9: soft and dreamy
        a=("C3", "G3", "Bb3", "Eb4", "D4"), a_bass="C2", b=("Ab1", "Eb2", "C3", "Bb3", "Eb4", "G4"), b_bass="Ab1",
        bells=("G4", "Bb4", "C5", "D5", "C5", "Eb5"),
        arp=("Ab3", "Eb4", "Bb4", "C5", "Eb5", "G5", "Bb5", "C6", "Bb5", "G5", "Eb5", "C5", "Bb4", "Eb4", "C4", "Ab3"),
        tune=("C6", "Bb5", "Eb5", "G5", "Bb5", "G5", "C6")),
    "sunrise": dict(   # A-flat major 7 to C: the borrowed chord lifting into the light
        a=("Ab2", "Eb3", "G3", "C4", "Eb4"), a_bass="Ab1", b=("C2", "G2", "E3", "D4", "G4", "C5"), b_bass="C2",
        bells=("Eb5", "G5", "Ab5", "C6", "G5", "C6"),
        arp=("C4", "G4", "D5", "E5", "G5", "C6", "D6", "E6", "D6", "C6", "G5", "E5", "D5", "G4", "E4", "C4"),
        tune=("E6", "D6", "C6", "G5", "A5", "D6", "C6")),
    "ascent": dict(   # F minor 9 to E-flat: the tune climbing all the way
        a=("F2", "C3", "Eb3", "Ab3", "G4"), a_bass="F1", b=("Eb2", "Bb2", "G3", "F4", "Bb4", "D5"), b_bass="Eb2",
        bells=("C5", "Eb5", "F5", "Ab5", "G5", "Bb5"),
        arp=("Eb4", "Bb4", "F5", "G5", "Bb5", "D6", "F6", "G6", "F6", "D6", "Bb5", "G5", "F5", "Bb4", "G4", "Eb4"),
        tune=("G5", "Bb5", "Eb6", "F6", "D6", "Bb5", "Eb6")),
    "bloom": dict(   # G major 7 to D: soft, then wide open
        a=("G2", "D3", "F#3", "B3", "D4"), a_bass="G1", b=("D2", "A2", "F#3", "E4", "A4", "D5"), b_bass="D2",
        bells=("B4", "D5", "F#5", "G5", "F#5", "A5"),
        arp=("D4", "A4", "E5", "F#5", "A5", "D6", "E6", "F#6", "E6", "D6", "A5", "F#5", "E5", "A4", "F#4", "D4"),
        tune=("A5", "B5", "D6", "F#6", "E6", "B5", "D6")),
    "prism": dict(   # C major 7 with its raised fourth (the dreamy one) to G
        a=("C3", "G3", "B3", "E4", "F#4"), a_bass="C2", b=("G2", "D3", "B3", "A4", "D5", "G5"), b_bass="G2",
        bells=("E5", "F#5", "B5", "C6", "B5", "D6"),
        arp=("G3", "D4", "A4", "B4", "D5", "G5", "A5", "B5", "A5", "G5", "D5", "B4", "A4", "D4", "B3", "G3"),
        tune=("D6", "B5", "G5", "A5", "B5", "F#5", "G5")),
    "harbor": dict(   # B-flat major 7 to F: the tune landing an octave up
        a=("Bb2", "F3", "A3", "D4", "F4"), a_bass="Bb1", b=("F2", "C3", "A3", "G4", "C5", "F5"), b_bass="F2",
        bells=("D5", "F5", "A5", "Bb5", "A5", "C6"),
        arp=("F3", "C4", "G4", "A4", "C5", "F5", "G5", "A5", "G5", "F5", "C5", "A4", "G4", "C4", "A3", "F3"),
        tune=("C6", "A5", "G5", "Bb5", "A5", "C6", "F6")),
    # (the ones below move differently too: their own bell figures, arpeggio patterns and tune rhythms)
    "cascade": dict(   # B minor 11 to D: everything falling, like water
        a=("B1", "F#2", "A2", "D3", "E4"), a_bass="B0", b=("D2", "A2", "F#3", "B3", "E4", "A4"), b_bass="D2",
        bells=(("B5", 0.3), ("A5", 0.5), ("F#5", 0.7), ("E5", 0.9), ("D6", 1.2), ("A5", 1.2)),
        arp=("A6", "F#6", "E6", "D6", "B5", "A5", "F#5", "E5", "D5", "B4", "A4", "F#4", "D4"), arp_step=0.055,
        tune=(("F#5", 1.55), ("A5", 1.85), ("E6", 2.05), ("D6", 2.6))),
    "tide": dict(   # G-flat major 9 to D-flat: rocking back and forth
        a=("Gb2", "Db3", "F3", "Ab3", "Bb4"), a_bass="Gb1", b=("Db2", "Ab2", "Eb3", "F4", "Ab4", "Db5"), b_bass="Db2",
        bells=(("Ab5", 0.35), ("Db6", 0.35), ("Bb5", 0.8), ("Eb6", 0.8), ("F5", 1.2), ("Ab5", 1.2)),
        arp=("Db4", "Ab4", "Eb5", "Ab4", "F5", "Ab5", "Db6", "Ab5", "Eb6", "Db6"), arp_step=0.085,
        tune=(("Eb6", 1.6), ("Db6", 1.75), ("Ab5", 2.1), ("Bb5", 2.5), ("F5", 2.65), ("Ab5", 3.0))),
    "beacon": dict(   # C to E: a bold jump up, a fanfare in the bells
        a=("C3", "G3", "D4", "E4", "G4"), a_bass="C2", b=("E2", "B2", "G#3", "F#4", "B4", "E5"), b_bass="E2",
        bells=(("G5", 0.3), ("G5", 0.5), ("C6", 0.7), ("D6", 0.95), ("G#5", 1.2), ("B5", 1.2)),
        arp=("E3", "B3", "E4", "G#4", "B4", "E5", "G#5", "B5", "E6"), arp_step=0.07,
        tune=(("B5", 1.6), ("E6", 1.8), ("F#6", 2.0), ("G#6", 2.25), ("F#6", 2.45), ("E6", 2.75))),
    "lantern": dict(   # A minor to A major: the same root, the light coming on
        a=("A2", "E3", "B3", "C4", "E4"), a_bass="A1", b=("A2", "E3", "C#4", "B4", "E5", "A5"), b_bass="A1",
        bells=(("A5", 0.3), ("C6", 0.5), ("E6", 0.7), ("B5", 0.95), ("C#6", 1.2), ("E6", 1.2)),
        arp=("A3", "E4", "A4", "C#5", "E5", "A5", "B5", "C#6", "E6"), arp_step=0.09,
        tune=(("E6", 1.7), ("C#6", 1.95), ("B5", 2.1), ("A5", 2.35), ("B5", 2.6), ("C#6", 2.9))),
    "signal": dict(   # a stack of fourths to B-flat: spacey, sparse, modern
        a=("C3", "F3", "Bb3", "Eb4", "Ab4"), a_bass="C2", b=("Bb1", "F2", "C4", "D4", "F4", "C5"), b_bass="Bb1",
        bells=(("F5", 0.3), ("Bb5", 0.5), ("Eb6", 0.7), ("Ab6", 0.9), ("D6", 1.2), ("F6", 1.2)),
        arp=("Bb4", "C5", "D5", "F5", "G5", "Bb5", "C6", "D6", "F6", "G6", "Bb6"), arp_step=0.05,
        tune=(("F6", 1.7), ("C6", 2.2), ("D6", 2.7))),
}


def startup(notes, name="desktop-login", out=None):
    length = 5.2
    buf = np.zeros((int(length * SR), 2))
    # the first chord, swelling out of nothing
    for note, pan, g in zip(notes["a"], (0, -0.5, 0.5, -0.3, 0.3), (0.5, 0.8, 1, 1, 1)):
        place(buf, pad_voice(hz(note), 2.2, 0.75, 1.25, 0.8, bright=1.3), 0.0, 0.16 * g, pan)
    # opening onto the second: wider, brighter, held
    for note, pan, g in zip(notes["b"], (0, -0.4, 0.4, -0.6, 0.6, 0), (0.45, 0.75, 1, 1, 1, 0.8)):
        place(buf, pad_voice(hz(note), 4.0, 0.45, 2.6, 1.3, bright=1.2), 1.2, 0.13 * g, pan)
    # the low end under both
    n1, n2 = int(2.1 * SR), int(4.0 * SR)
    t1, t2 = np.arange(n1) / SR, np.arange(n2) / SR
    place(buf, np.sin(2 * np.pi * hz(notes["a_bass"]) * t1) * env(n1, 0.8, 0.8, 1.25), 0.0, 0.07, 0)
    place(buf, np.sin(2 * np.pi * hz(notes["b_bass"]) * t2) * env(n2, 0.4, 1.3, 2.6), 1.2, 0.06, 0)
    # the bells: rising over the first chord, and struck together as it opens
    bells = [b if isinstance(b, tuple) else (b, at) for b, at in zip(notes["bells"], (0.3, 0.5, 0.7, 0.92, 1.2, 1.2))]
    for (note, at), g, pan in zip(bells, (0.20, 0.18, 0.18, 0.15, 0.20, 0.16), (-0.5, 0.4, -0.2, 0.5, -0.3, 0.3)):
        place(buf, bell(hz(note), dur=3.0, tau=0.9), at, g * 1.7, pan)
    # the arpeggio: up through the second chord and back down, from one side to the other, fading as it goes
    arp = notes["arp"]
    for i, note in enumerate(arp):
        place(buf, pluck(hz(note), dur=1.6, tau=0.55), 1.22 + i * notes.get("arp_step", 0.065), 0.13 * (1 - 0.45 * i / len(arp)),
              -0.7 + 1.4 * (i % 2))
    # the chimes: a tune of their own over it, coming to rest on its last note
    tune = [t if isinstance(t, tuple) else (t, at) for t, at in zip(notes["tune"], (1.5, 1.72, 1.94, 2.16, 2.38, 2.6, 2.9))]
    for i, (note, at) in enumerate(tune):
        last = i == len(tune) - 1
        g = 1.0 if last else 0.9 - 0.2 * i / len(tune)
        place(buf, chime(hz(note), dur=2.3 if last else 2.0, tau=1.5 if last else 1.0), at, 0.2 * g,
              (-0.25, 0.25)[i % 2])
    # air: a breath of filtered noise rising into the opening
    n = int(1.9 * SR)
    t = np.arange(n) / SR
    air = sosfilt(butter(2, [3000, 9000], "band", fs=SR, output="sos"), rng.standard_normal((n, 2)), axis=0)
    shape = np.where(t < 0.8, (t / 0.8) ** 3, np.exp(-(t - 0.8) / 0.4))
    buf[int(0.4 * SR): int(0.4 * SR) + n] += air * shape[:, None] * 0.05
    finish(reverb(buf, seconds=2.4), name, out)


def shutdown(notes, name, out=None):
    """the startup turned around: a moment of the first chord, then down onto the second, the arpeggio falling,
    the chimes stepping down to its root"""
    length = 3.8
    buf = np.zeros((int(length * SR), 2))
    for note, pan, g in zip(notes["a"], (0, -0.5, 0.5, -0.3, 0.3), (0.5, 0.8, 1, 1, 1)):
        place(buf, pad_voice(hz(note), 1.6, 0.2, 0.75, 0.6, bright=1.3), 0.0, 0.15 * g, pan)
    for note, at, pan in ((notes["bells"][2], 0.03, -0.3), (notes["bells"][3], 0.03, 0.3)):
        place(buf, bell(hz(note), dur=2.5, tau=0.8), at, 0.26, pan)
    for note, pan, g in zip(notes["b"], (0, -0.4, 0.4, -0.6, 0.6, 0), (0.45, 0.75, 1, 1, 1, 0.8)):
        place(buf, pad_voice(hz(note), 3.0, 0.35, 1.8, 1.1, bright=1.25), 0.75, 0.13 * g, pan)
    n1, n2 = int(1.4 * SR), int(3.0 * SR)
    place(buf, np.sin(2 * np.pi * hz(notes["a_bass"]) * np.arange(n1) / SR) * env(n1, 0.2, 0.6, 0.75), 0.0, 0.07, 0)
    place(buf, np.sin(2 * np.pi * hz(notes["b_bass"]) * np.arange(n2) / SR) * env(n2, 0.35, 1.1, 1.8), 0.75, 0.06, 0)
    fall = notes["arp"][len(notes["arp"]) // 2 - 1:]
    for i, note in enumerate(fall):
        place(buf, pluck(hz(note), dur=1.4, tau=0.5), 0.78 + i * 0.06, 0.12 * (1 - 0.4 * i / len(fall)),
              0.7 - 1.4 * (i % 2))
    down = notes["down"]
    for i, (note, at) in enumerate(zip(down, (0.95, 1.15, 1.35, 1.55, 1.75, 2.05))):
        last = i == len(down) - 1
        place(buf, chime(hz(note), dur=1.8 if last else 1.4, tau=1.3 if last else 0.8), at, 0.2 if last else 0.17,
              (0.25, -0.25)[i % 2])
    finish(reverb(buf, seconds=2.0), name, out)


def logoff(notes, name, out=None):
    """a short goodbye: the second chord held softly, one bell, three chimes stepping down to its root"""
    length = 2.6
    buf = np.zeros((int(length * SR), 2))
    for note, pan, g in zip(notes["b"], (0, -0.4, 0.4, -0.6, 0.6, 0), (0.45, 0.75, 1, 1, 1, 0.8)):
        place(buf, pad_voice(hz(note), 2.6, 0.15, 0.9, 1.2, bright=1.3), 0.0, 0.10 * g, pan)
    place(buf, bell(hz(notes["bells"][-1]), dur=2.0, tau=0.7), 0.0, 0.22, 0.3)
    bye = notes["bye"]
    for i, (note, at) in enumerate(zip(bye, (0.2, 0.45, 0.8))):
        last = i == len(bye) - 1
        place(buf, chime(hz(note), dur=1.7 if last else 1.2, tau=1.1 if last else 0.7), at, 0.22 if last else 0.18,
              (-0.25, 0.25, 0)[i])
    finish(reverb(buf, seconds=1.8), name, out)


# ---- the other sounds: short, clean and nearly dry, with voices of their own ----

def epiano(f, dur=0.8, tau=0.35, hard=1.0):
    """a soft electric piano (a tine): its bark at the start, then round"""
    n = int(dur * SR)
    t = np.arange(n) / SR
    idx = 1.6 * hard * np.exp(-t / 0.05) + 0.25
    s = np.sin(2 * np.pi * f * t + idx * np.sin(2 * np.pi * f * t)) \
        + 0.12 * hard * np.sin(2 * np.pi * f * 7.0 * t) * np.exp(-t / 0.012)   # (the tine's tick)
    return s * np.minimum(t / 0.0015, 1) * np.exp(-t / tau)


def drop(f, dur=0.35, tau=0.09, glide=1.5, up=False):
    """a water drop: a pure tone sliding into its note in a few milliseconds (or out of it, up=True)"""
    n = int(dur * SR)
    t = np.arange(n) / SR
    slide = np.exp(-t / 0.018)
    fr = f * (1 / glide + (1 - 1 / glide) * (1 - slide)) if up else f * (1 + (glide - 1) * slide)
    s = np.sin(2 * np.pi * np.cumsum(fr) / SR)
    return s * np.minimum(t / 0.001, 1) * np.exp(-t / tau)


def glide(f0, f1, dur, tau=None):
    """a soft tone sweeping from f0 to f1 (a "fwip")"""
    n = int(dur * SR)
    t = np.arange(n) / SR
    fr = f0 * (f1 / f0) ** (t / dur)
    s = np.sin(2 * np.pi * np.cumsum(fr) / SR) + 0.15 * np.sin(4 * np.pi * np.cumsum(fr) / SR)
    shape = np.sin(np.pi * np.minimum(t / dur, 1)) ** 2 if tau is None else np.minimum(t / 0.004, 1) * np.exp(-t / tau)
    return s * shape


def beep(f, dur=0.12):
    """a rounded alarm beep: a triangle, softened at both ends"""
    n = int(dur * SR)
    t = np.arange(n) / SR
    tri = 2 / np.pi * np.arcsin(np.sin(2 * np.pi * f * t))
    edge = np.minimum(np.minimum(t / 0.006, 1), np.minimum((dur - t) / 0.025, 1))
    return sosfilt(butter(2, 3500, "low", fs=SR, output="sos"), tri * edge)


def crumple(dur=0.45):
    """paper being crushed: a cluster of tiny crackles, thinning out"""
    n = int(dur * SR)
    out = np.zeros(n)
    hp = butter(2, [1200, 7000], "band", fs=SR, output="sos")
    for k in range(70):
        at = int(rng.uniform(0, 1) ** 1.6 * n * 0.85)
        ln = int(rng.uniform(0.002, 0.012) * SR)
        burst = rng.standard_normal(ln) * np.exp(-np.arange(ln) / (ln / 4)) * rng.uniform(0.3, 1)
        out[at: at + ln] += burst[: n - at]
    return sosfilt(hp, out)


def effect(name, length, build, out, peak_db, room=0.25, wet=0.1):
    """a short sound, with only a small room around it"""
    buf = np.zeros((int(length * SR), 2))
    build(buf)
    finish(reverb(buf, seconds=room, wet=wet), name, out, peak_db)


def effects(out):
    # message boxes, as modern Windows has them: the "background" sound (soft, round, over in a breath) for the
    # everyday ones (Asterisk, Exclamation and the Default Beep, a program's bell), the "foreground" one (two
    # firm notes) for an error (Critical Stop); a question has its own
    effect("dialog-information", 0.6, lambda b: (
        place(b, epiano(hz("G5"), tau=0.16), 0.0, 0.6, 0), place(b, drop(hz("G4"), tau=0.08, glide=1.2), 0.0, 0.25, 0)),
        out, -1)
    effect("dialog-question", 0.6, lambda b: (
        place(b, drop(hz("C5")), 0.0, 0.55, -0.1), place(b, drop(hz("G5")), 0.11, 0.5, 0.1)), out, -4)
    effect("dialog-error", 0.7, lambda b: (
        place(b, epiano(hz("E4"), tau=0.12, hard=1.6), 0.0, 0.6, -0.1),
        place(b, epiano(hz("B4"), tau=0.22, hard=1.6), 0.12, 0.6, 0.1)), out, -4)
    # a notification: three bubbles, up
    effect("message-new-instant", 0.7, lambda b: [place(b, drop(hz(n), tau=0.1), at, 0.5, pan)
                                                  for n, at, pan in (("E6", 0.0, -0.3), ("G6", 0.07, 0), ("C7", 0.14, 0.3))],
           out, -4)
    # the battery: low (two soft notes down), critical (an alarm: three beeps, then lower)
    effect("battery-low", 0.9, lambda b: (
        place(b, epiano(hz("A5"), tau=0.2), 0.0, 0.5, -0.1), place(b, epiano(hz("E5"), tau=0.3), 0.16, 0.5, 0.1)), out, -7)
    effect("battery-caution", 1.0, lambda b: [place(b, beep(hz(n), 0.11), at, 0.5, 0)
                                              for n, at in (("B5", 0.0), ("B5", 0.16), ("F#5", 0.32), ("B4", 0.5))],
           out, -8)
    # the Trash emptied: paper crushed, then a soft drop into the bin
    effect("trash-empty", 0.7, lambda b: (
        place(b, crumple(), 0.0, 1.0, -0.15), place(b, drop(hz("A2"), dur=0.3, tau=0.07, glide=2.0), 0.42, 0.7, 0.1)),
        out, -1)
    # windows (off unless chosen, as Windows had them): quick, quiet, up for coming, down for going
    effect("window-new", 0.3, lambda b: place(b, glide(hz("G4"), hz("D6"), 0.12), 0.0, 0.6, 0), out, -9)
    effect("window-close", 0.3, lambda b: place(b, glide(hz("D6"), hz("G4"), 0.12), 0.0, 0.6, 0), out, -9)
    effect("window-minimized", 0.3, lambda b: place(b, glide(hz("A5"), hz("A4"), 0.09), 0.0, 0.6, 0), out, -10)
    effect("window-maximized", 0.3, lambda b: place(b, glide(hz("A4"), hz("A5"), 0.09), 0.0, 0.6, 0), out, -10)
    effect("window-unminimized", 0.3, lambda b: place(b, drop(hz("E5"), tau=0.05, up=True), 0.0, 0.6, 0), out, -10)
    devices(out)
    alarm(out)


def alarm(out):
    # an alarm or a timer gone off (the Clock plays it again until it's dismissed): chimes, up a major arpeggio and
    # back to the fifth, as a clock radio's soft ones
    effect("alarm-clock-elapsed", 2.6, lambda b: [place(b, chime(hz(n), dur=2.2, tau=0.9), at, 0.45, pan)
                                                  for n, at, pan in (("C6", 0.0, -0.3), ("E6", 0.18, -0.1), ("G6", 0.36, 0.1),
                                                                     ("C7", 0.54, 0.3), ("G6", 0.9, 0.0))],
           out, -3, room=0.6, wet=0.18)


def devices(out):
    # a device plugged in (two notes up, a fourth then a fifth: "da-ding") and taken out (the same, down)
    effect("device-added", 0.7, lambda b: (
        place(b, epiano(hz("D5"), tau=0.14), 0.0, 0.55, -0.15), place(b, drop(hz("D4"), tau=0.06, glide=1.2), 0.0, 0.2, -0.15),
        place(b, epiano(hz("A5"), tau=0.26), 0.11, 0.55, 0.15)), out, -5)
    effect("device-removed", 0.7, lambda b: (
        place(b, epiano(hz("A5"), tau=0.14), 0.0, 0.55, 0.15), place(b, drop(hz("A4"), tau=0.06, glide=1.2), 0.0, 0.2, 0.15),
        place(b, epiano(hz("D5"), tau=0.26), 0.11, 0.55, -0.15)), out, -5)


# the times of day, each with its own (evsound.c plays NAME-morning, -afternoon or -night, from 5:00, 12:00, 18:00)
PERIODS = {"morning": "dawn", "afternoon": "horizon", "night": "twilight"}


def theme(out):
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(os.path.join(os.path.dirname(out), "index.theme"), "w") as f:
        f.write("[Sound Theme]\nName=Deskpad\nComment=Deskpad's own sounds\nInherits=freedesktop\nDirectories=stereo\n\n"
                "[stereo]\nOutputProfile=stereo\n")
    for period, k in PERIODS.items():
        startup(STARTUPS[k], "desktop-login-" + period, out)
        logoff(STARTUPS[k], "desktop-logout-" + period, out)
        shutdown(STARTUPS[k], "system-shutdown-" + period, out)
    effects(out)


if __name__ == "__main__":
    if "--devices" in sys.argv:   # (only the device sounds)
        devices(OUT)
    elif "--alarm" in sys.argv:   # (only the Clock's)
        alarm(OUT)
    elif "--startups" in sys.argv:   # (the startups, to compare: --startups DIR [NAME...]; all without names)
        at = sys.argv.index("--startups")
        d, names = sys.argv[at + 1], [a for a in sys.argv[at + 2:] if not a.startswith("--")]
        for k, v in STARTUPS.items():
            if not names or k in names:
                startup(v, "startup-" + k, d)
    else:
        theme(OUT)
