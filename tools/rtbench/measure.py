#!/usr/bin/env python3
"""Runs the real Player loop on a song for a fixed time in several modes and
prints one summary line each: callback mean, p99, p99.9 and max as a share of
the period, underruns, late chunks, and what the render workers cost against
their lead (docs/low-latency.md, "Measuring").

On real hardware (ALSA), 40 seconds each at 128 frames:

  tools/rtbench/measure.py --seconds 40

With no sound card, the same measurement paced by the clock:

  tools/rtbench/measure.py --seconds 40 --null-audio

Modes (--modes, comma separated): `off` renders everything in the callback,
`on` renders the tracks ahead with none of them live, `on:N` keeps N tracks
rendered at the playhead (--realtime-tracks N), as live playing on N tracks
would. The default is off,on:1. The default song is a generated one with
12 tracks of 5-note chords (make_heavy_song.py --tracks 12); --song names
another. Needs a build with the interactive UI (build/synth).
"""
import argparse
import os
import re
import signal
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


def parse_final(path):
    last = None
    with open(path) as f:
        for line in f:
            if line.startswith("final "):
                last = line[len("final "):]
    if last is None:
        return None
    return {k: v for k, v in re.findall(r"([A-Za-z0-9_.%]+)=([^ ]+)", last)}


def run(args, song, mode):
    stats = tempfile.NamedTemporaryFile(prefix="synth-stats-", suffix=".txt", delete=False)
    stats.close()
    os.unlink(stats.name)
    cmd = [args.binary, "--ui", "headless", "--autoplay", "--period-frames", str(args.period_frames), "--periods", str(args.periods)]
    if args.null_audio:
        cmd.append("--null-audio")
    if args.playback_device:
        cmd += ["--playback-device", args.playback_device]
    if mode == "off":
        cmd += ["--render-threads", "0"]
    else:
        cmd += ["--render-threads", str(args.threads), "--render-lead", str(args.lead)]
        if mode != "on":
            cmd += ["--realtime-tracks", mode.split(":")[1]]
    cmd.append(song)
    env = dict(os.environ, SYNTH_AUDIO_STATS=stats.name)
    proc = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    try:
        proc.wait(timeout=args.seconds)
    except subprocess.TimeoutExpired:
        proc.send_signal(signal.SIGTERM)  # ends the run cleanly, and the final report is written
        try:
            proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
    log = proc.stderr.read()
    fields = parse_final(stats.name) if os.path.exists(stats.name) else None
    if os.path.exists(stats.name):
        os.unlink(stats.name)
    return fields, log


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seconds", type=float, default=40, help="how long each mode runs (default 40)")
    ap.add_argument("--modes", default="off,on:1")
    ap.add_argument("--song", help="a song file (default: a generated heavy one, 12 tracks)")
    ap.add_argument("--binary", default=os.path.join(ROOT, "build", "synth"))
    ap.add_argument("--period-frames", type=int, default=128)
    ap.add_argument("--periods", type=int, default=2)
    ap.add_argument("--threads", default="auto", help="render workers when buffering is on (default auto)")
    ap.add_argument("--lead", type=int, default=2048, help="--render-lead in frames")
    ap.add_argument("--null-audio", action="store_true", help="no sound device: blocks paced by the clock")
    ap.add_argument("--playback-device", help="an ALSA/pw: device name (see synth --list-devices); default the system's")
    ap.add_argument("--verbose", action="store_true", help="also print what the program logged")
    args = ap.parse_args()

    song = args.song
    generated = None
    if not song:
        generated = tempfile.NamedTemporaryFile(prefix="heavy12-", suffix=".xml", delete=False, mode="w")
        subprocess.run([sys.executable, os.path.join(HERE, "make_heavy_song.py"), "--tracks", "12"], stdout=generated, check=True)
        generated.close()
        song = generated.name

    header = f"{'mode':<8} {'mean':>14} {'p99':>7} {'p99.9':>7} {'max':>8} {'xruns':>5} {'late':>5} {'recov':>5}  worker chunk mean/max, turnaround max (lead), >1/2 lead   realtime cb mean/max"
    print(f"{args.period_frames} frames x {args.periods} periods, {args.seconds:g} s each, {'null audio' if args.null_audio else 'real audio'}; callback times as % of the period")
    print(header)
    for mode in args.modes.split(","):
        fields, log = run(args, song, mode)
        if args.verbose:
            sys.stderr.write(log)
        if not fields:
            print(f"{mode:<8} no report (the program did not start or did not end cleanly)\n{log[-600:]}")
            continue
        period = float(fields["period_ms"])
        pct = lambda ms: 100.0 * float(ms) / period
        mean = float(fields["mean_ms"])
        row = (f"{mode:<8} {mean:>7.3f} ms {pct(mean):>3.0f}% {pct(fields['p99_ms']):>6.1f}% {pct(fields['p99.9_ms']):>6.1f}% {pct(fields['max_ms']):>7.1f}% "
               f"{fields['xruns']:>5} {fields['late_chunks']:>5} {fields.get('late_recovered', '0'):>5}")
        if "worker_chunks" in fields:
            row += (f"  {float(fields['worker_render_mean_ms']):.3f}/{float(fields['worker_render_max_ms']):.2f} ms, "
                    f"{float(fields['worker_turnaround_max_ms']):.2f} ms ({float(fields['lead_ms']):.1f} ms), {fields['turnaround_over_half_lead']}")
        if "realtime_tracks_max" in fields:
            row += f"   {float(fields['realtime_mean_ms']):.3f}/{float(fields['realtime_max_ms']):.3f} ms ({fields['realtime_tracks_max']} tracks)"
        print(row)
    if generated:
        os.unlink(generated.name)


main()
