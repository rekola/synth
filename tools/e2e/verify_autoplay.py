#!/usr/bin/env python3
"""--autoplay in the terminal UI: the transport is running once the screen is up."""
import os
import signal
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, SCRIPT_DIR)
import harness  # noqa: E402

pid, fd = harness.ptyscreen.spawn(
    [harness.BINARY, "--null-audio", "--ui", "terminal", "--autoplay", "--view", "arrangement", harness.SONG],
    env={"SYNTH_LAUNCHPAD_NO_HARDWARE": "1"})
scr = harness.Screen(fd)
ready = harness.wait_ready(scr)
scr.pump(1.0)
playing = harness.is_playing(scr)
os.kill(pid, signal.SIGTERM)
os.waitpid(pid, 0)
print(("ok   " if ready and playing else "FAIL ") + "--autoplay in the terminal UI: the transport plays (screen up: %s, playing: %s)" % (ready, playing))
sys.exit(0 if ready and playing else 1)
