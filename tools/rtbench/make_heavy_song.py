#!/usr/bin/env python3
"""Writes a song that keeps the audio callback busy: many tracks of dense,
overlapping chords through oscillator arrays, a filter and PadSynth voices,
with both sends on. Used to measure the callback (docs/low-latency.md); the
musical content is deliberately uninteresting.

  make_heavy_song.py [--tracks N] [--chord N] [--rows N] [--track-effects] > heavy.xml
"""
import argparse

NOTES = ["C-3", "E-3", "G-3", "A#3", "C-4", "E-4", "G-4", "A#4", "C-5", "D-5"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tracks", type=int, default=24)
    ap.add_argument("--chord", type=int, default=5, help="notes per chord")
    ap.add_argument("--rows", type=int, default=256)
    ap.add_argument("--every", type=int, default=2, help="rows between chords")
    ap.add_argument("--tempo", type=int, default=140)
    ap.add_argument("--track-effects", action="store_true", help="wrap every track in a chorus and a compressor (a track's own effects chain)")
    a = ap.parse_args()

    out = []
    out.append('<?xml version="1.0" encoding="UTF-8"?>')
    out.append(f'<song temperament="31edo" tempo="{a.tempo}" timeSignature="4/4" volume="1.0">')
    out.append('  <bus>\n    <reverb/>\n    <haze preset="slap"/>\n  </bus>')
    out.append("  <instruments>")
    out.append('    <envelope id="i1" name="Pad" attack="0.05" hold="0" decay="0" sustain="1" release="2">')
    out.append('      <resonantFilter cut="2200" res="0.5" aftertouch="0" attack="0" hold="0" decay="0" sustain="1" release="0">')
    out.append('        <oscillator type="saw" level="0.1" width="0.5" voices="6" detune="7" spread="1"/>')
    out.append("      </resonantFilter>")
    out.append("    </envelope>")
    out.append('    <envelope id="i2" name="Strings" attack="0.3" hold="0" decay="0.4" sustain="0.85" release="1.5">')
    out.append('      <padsynth preset="strings"/>')
    out.append("    </envelope>")
    out.append('    <envelope id="i3" name="Keys" attack="0.005" hold="0" decay="2.0" sustain="0" release="0.5">')
    out.append('      <additive preset="default"/>')
    out.append("    </envelope>")
    out.append("  </instruments>")
    out.append("  <tracks>")
    for t in range(a.tracks):
        inst = ["i1", "i2", "i3"][t % 3]
        az = -90 + (180 * t) // max(1, a.tracks - 1)
        track = f'<track id="t{t}" instrument="{inst}" azimuth="{az}" distance="3" elevation="0" extent="8" sendA="-20" sendB="-14"/>'
        if a.track_effects:
            out.append('    <chorus voices="3" rate="0.5" delay="15" depth="4" mix="0.5">')
            out.append('      <compressor threshold="-24" ratio="12" knee="12" postgain="-3">')
            out.append(f"        {track}")
            out.append("      </compressor>")
            out.append("    </chorus>")
        else:
            out.append(f"    {track}")
    out.append("  </tracks>")
    out.append("  <arrangement>")
    for t in range(a.tracks):
        out.append(f'    <pattern track="t{t}">')
        for r in range(0, a.rows, a.every):
            base = (t * 3 + r // a.every) % 4
            notes = [NOTES[(base + k) % len(NOTES)] for k in range(a.chord)]
            out.append(f'      <note row="{r}">{" ".join(notes)}</note>')
        out.append("    </pattern>")
    out.append("  </arrangement>")
    out.append("</song>")
    print("\n".join(out))


main()
