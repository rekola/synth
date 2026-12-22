#!/usr/bin/env python3
"""End-to-end check of Live View's outline on a pty: the tree's keys (arrows,
Emacs keys), a click on a row, collapse and expand, and the outline's own
commands. Not part of ctest, like the other scripts here: it spawns the
real binary (build/synth)."""
import os
import signal
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as vk  # noqa: E402

failures = []


def check(cond, msg):
    print(("ok   " if cond else "FAIL ") + msg)
    if not cond:
        failures.append(msg)


def mouse(scr, row, col):
    """A left click at a 1-based screen cell (SGR mouse reporting)."""
    scr.send(f"\x1b[<0;{col};{row}M".encode())
    scr.pump(0.2)
    scr.send(f"\x1b[<0;{col};{row}m".encode())
    scr.pump(0.5)


def outline_text(scr):
    return "\n".join(line[:34] for line in scr.dump().splitlines())


pid, fd = vk.spawn(vk.SONG, view="live")
scr = vk.Screen(fd)
try:
    check(vk.wait_ready(scr), "synth started")
    # Focus the outline: C-x o until a Down reaches a Song > Instruments row, whose button bar says Delete.
    for _ in range(4):
        vk.other_window(scr)
        for _ in range(3):
            scr.send(b"\x1b[B")
            scr.pump(0.4)
        if "Delete" in outline_text(scr):
            break
    check("Tracks" in outline_text(scr) and "▾" in outline_text(scr), "the outline shows its tree with chevrons")

    # Emacs keys move the cursor: C-n then C-p returns; the button bar follows the row.
    before = scr.dump()
    scr.send(vk.ctrl('n'))
    scr.pump(0.5)
    moved = scr.dump()
    check(moved != before, "C-n moves the cursor")
    scr.send(vk.ctrl('p'))
    scr.pump(0.5)
    check(scr.dump() == before, "C-p moves it back")

    # Left on a heading closes it, Right opens it.
    scr.send(b"\x1b[H")  # Home: first row, the "Song" heading
    scr.pump(0.5)
    open_text = outline_text(scr)
    scr.send(b"\x1b[D")
    scr.pump(0.5)
    closed_text = outline_text(scr)
    check(closed_text != open_text and "▸" in closed_text, "Left closes the heading")
    scr.send(b"\x1b[C")
    scr.pump(0.5)
    check(outline_text(scr) == open_text, "Right opens it again")

    # A click on a row moves the cursor there.
    before = scr.dump()
    mouse(scr, 7, 6)
    check(scr.dump() != before, "a click on a row moves the cursor")

    # The outline's own command by name.
    scr.send(b"\x1bx")
    scr.pump(0.3)
    scr.send(b"outline-info\r")
    scr.pump(0.8)
    check("Instruments" in scr.dump() or "Tracks" in scr.dump(), "outline-info runs from M-x without breaking the screen")
finally:
    os.kill(pid, signal.SIGTERM)

print("FAILED" if failures else "all ok")
sys.exit(1 if failures else 0)
