#!/usr/bin/env python3
"""
Compose 3 original 4-channel PAL ProTracker (.mod) tracks for StarCraft II PS4
EutherPort Installer (EPRT00007) — 100% original, zero-copyright.

Tracks generated:
  1. sc2-mar-sara.mod   — Space-western Terran groove (D minor, ~100 BPM)
  2. sc2-hyperion.mod   — Heroic Hyperion orbital march (E minor, ~122 BPM)
  3. sc2-zero-hour.mod  — High-energy Zerg defense chiptune (E minor, ~142 BPM)
"""
from pathlib import Path
import math
import random
import struct

OUT_DIR = Path(__file__).resolve().parent


def tone(cycles, wave, decay):
    return [
        wave(2.0 * math.pi * i / 32.0) * math.exp(-decay * i / (32.0 * cycles))
        for i in range(32 * cycles)
    ]


def make_sample(name, values, volume, loop_start=0, loop_len=1):
    pcm = bytes(round(max(-1.0, min(1.0, x)) * 126) % 256 for x in values)
    if len(pcm) % 2:
        pcm += b"\0"
    hdr = name.encode("ascii", "ignore")[:22].ljust(22, b"\0") + struct.pack(
        ">HBBHH", len(pcm) // 2, 0, volume, loop_start, loop_len
    )
    return hdr, pcm


def make_instruments(seed):
    rng = random.Random(seed)
    # 1: Twangy space-western guitar/synth lead
    lead = lambda t: math.tanh(
        1.25 * (0.60 * math.sin(t) + 0.35 * math.sin(2 * t) + 0.25 * math.sin(3 * t) + 0.12 * math.sin(5 * t))
    )
    # 2: Deep Terran sub/saw bass
    bass = lambda t: math.tanh(
        1.5 * (0.75 * math.sin(t) + 0.40 * math.sin(2 * t) + 0.18 * math.sin(3 * t))
    )
    # 3: Glassy sci-fi arpeggio / pad
    pad = lambda t: 0.65 * math.sin(t) + 0.25 * math.sin(2 * t) + 0.12 * math.sin(4 * t)
    # 4: Punchy kick
    kick = [
        math.tanh(1.9 * math.exp(-i / 380.0) * math.sin(0.052 * i + 11.0 * (1.0 - math.exp(-i / 60.0))))
        for i in range(2000)
    ]
    # 5: Crisp snare
    snare = [
        math.tanh(1.5 * ((0.72 * rng.uniform(-1, 1) + 0.35 * math.sin(0.21 * i)) * math.exp(-i / 230.0)))
        for i in range(1600)
    ]
    # 6: Hi-hat
    hihat = [rng.uniform(-1, 1) * math.exp(-i / 60.0) for i in range(520)]

    return [
        make_sample("Terran Lead", tone(96, lead, 3.2), 56),
        make_sample("Sub Bass", tone(72, bass, 2.5), 64),
        make_sample("Orbital Pad", tone(84, pad, 2.9), 42),
        make_sample("Kick", kick, 64),
        make_sample("Snare", snare, 54),
        make_sample("HiHat", hihat, 36),
    ]


def emit_note(pat, row, ch, inst, pitch, fx=0, param=0):
    period = round(3546895 / (32 * 440 * (2 ** ((pitch - 69) / 12.0))))
    period = max(113, min(856, period))
    pat[row * 16 + ch * 4 : row * 16 + ch * 4 + 4] = bytes(
        [period >> 8, period & 0xFF, (inst << 4) | (fx & 0xF), param & 0xFF]
    )


def write_mod(path: Path, title: str, samples, patterns):
    header = bytearray(title.encode("ascii", "ignore")[:20].ljust(20, b"\0"))
    for hdr, _ in samples:
        header += hdr
    for _ in range(31 - len(samples)):
        header += b"\0" * 30
    order = bytes(range(len(patterns))).ljust(128, b"\0")
    header += bytes([len(patterns), 127]) + order + b"M.K."
    body = b"".join(patterns) + b"".join(pcm for _, pcm in samples)
    path.write_bytes(header + body)
    print(f"[mod] Wrote {path.name} ({len(header) + len(body)} bytes, {len(patterns)} patterns)")


def build_track(filename, title, seed, speed, chords, melody_bars, drum_mode):
    samples = make_instruments(seed)
    patterns = []
    for p_idx in range(len(chords) // 2):
        pat = bytearray(1024)
        for half in range(2):
            bar = p_idx * 2 + half
            root, c1, c2, c3 = chords[bar % len(chords)]
            mel = melody_bars[bar % len(melody_bars)]
            base_row = half * 32
            for step in range(32):
                r = base_row + step
                if bar == 0 and step == 0:
                    pat[r * 16 + 3 * 4 + 2] = 0x0F
                    pat[r * 16 + 3 * 4 + 3] = speed
                # Ch 0: Lead melody
                m_note = mel[step % len(mel)]
                if m_note:
                    emit_note(pat, r, 0, 1, m_note, 0x4 if step % 4 == 0 else 0, 0x32 if step % 4 == 0 else 0)
                # Ch 1: Bass
                if step % 4 == 0:
                    emit_note(pat, r, 1, 2, root + (12 if step % 8 == 4 else 0))
                # Ch 2: Arpeggio / orbital pad
                if step % 2 == 0:
                    arp_notes = (c1, c2, c3, c2)
                    emit_note(pat, r, 2, 3, arp_notes[(step // 2) % 4])
                # Ch 3: Drums
                if drum_mode == "blues":
                    if step % 8 in (0, 6):
                        emit_note(pat, r, 3, 4, 48)
                    elif step % 8 == 4:
                        emit_note(pat, r, 3, 5, 52)
                    elif step % 2 == 0:
                        emit_note(pat, r, 3, 6, 60)
                elif drum_mode == "march":
                    if step % 8 in (0, 3, 6):
                        emit_note(pat, r, 3, 4, 48)
                    elif step % 8 == 4:
                        emit_note(pat, r, 3, 5, 54)
                    elif step % 2 == 1:
                        emit_note(pat, r, 3, 6, 62)
                else:  # fast defense
                    if step % 4 == 0:
                        emit_note(pat, r, 3, 4, 48)
                    elif step % 4 == 2:
                        emit_note(pat, r, 3, 5, 55)
                    else:
                        emit_note(pat, r, 3, 6, 64)
        patterns.append(pat)
    write_mod(OUT_DIR / filename, title, samples, patterns)


def main():
    # 1. Mar Sara Blues (D minor, 100 BPM -> speed 7)
    build_track(
        "sc2-mar-sara.mod", "SC2 Mar Sara Blues", 2010, 7,
        chords=[(38, 50, 53, 57), (34, 46, 50, 53), (36, 48, 52, 55), (33, 45, 49, 55),
                (38, 50, 53, 57), (43, 55, 58, 62), (34, 46, 50, 53), (33, 45, 49, 52)],
        melody_bars=[
            [62,0,0,0, 65,0,67,0, 68,0,67,0, 65,0,62,0, 62,0,0,0, 57,0,60,0, 62,0,0,0, 0,0,0,0],
            [69,0,0,0, 67,0,65,0, 62,0,65,0, 67,0,0,0, 65,0,62,0, 60,0,57,0, 62,0,0,0, 0,0,0,0],
        ],
        drum_mode="blues",
    )
    # 2. Hyperion Orbit (E minor, ~125 BPM -> speed 6)
    build_track(
        "sc2-hyperion.mod", "SC2 Hyperion Orbit", 2011, 6,
        chords=[(40, 52, 55, 59), (43, 55, 59, 62), (45, 57, 60, 64), (47, 59, 62, 66),
                (40, 52, 55, 59), (48, 60, 64, 67), (45, 57, 60, 64), (47, 59, 63, 66)],
        melody_bars=[
            [64,0,67,0, 71,0,0,0, 74,0,71,0, 69,0,67,0, 64,0,67,0, 71,0,74,0, 76,0,0,0, 71,0,0,0],
            [76,0,74,0, 71,0,69,0, 67,0,69,0, 71,0,67,0, 64,0,67,0, 69,0,67,0, 64,0,0,0, 0,0,0,0],
        ],
        drum_mode="march",
    )
    # 3. Zero Hour Defense (E minor, ~142 BPM -> speed 5)
    build_track(
        "sc2-zero-hour.mod", "SC2 Zero Hour Def", 2012, 5,
        chords=[(40, 52, 55, 59), (43, 55, 59, 62), (45, 57, 60, 64), (47, 59, 62, 66),
                (40, 52, 55, 59), (48, 60, 64, 67), (45, 57, 60, 64), (47, 59, 63, 66)],
        melody_bars=[
            [64,64,67,64, 71,0,69,67, 64,64,67,71, 74,0,71,0, 76,74,71,69, 67,69,71,67, 64,67,69,67, 64,0,0,0],
            [71,71,74,71, 76,0,74,71, 69,69,71,69, 67,0,64,0, 67,69,71,74, 76,0,74,71, 69,67,64,62, 64,0,0,0],
        ],
        drum_mode="fast",
    )


if __name__ == "__main__":
    main()
