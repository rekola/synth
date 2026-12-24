#!/usr/bin/env python3
"""End-to-end check of `synth --ui line`: the command prompt for a terminal that can be addressed, with the line
edited where it stands, no full-screen interface and the same commands and replies as the plain prompt (`TERM=dumb`).

Runs the real binary on a pty with TERM=xterm-256color, a bundled song and --null-audio (no sound card needed, see
verify_headless.py). Not part of ctest, like the other scripts here, because it spawns the real binary.
"""
import os
import pty
import re
import select
import subprocess
import sys
import tempfile
import time

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BINARY = os.path.join(REPO_ROOT, "build", "synth")
SONG = os.path.join(REPO_ROOT, "songs", "demo3.xml")
OTHER = os.path.join(REPO_ROOT, "songs", "trance_test.xml")

failures = []


def check(cond, msg):
    print(("ok   " if cond else "FAIL ") + msg)
    if not cond:
        failures.append(msg)


def plain(data):
    """What a terminal would show of the bytes: escape sequences and carriage returns removed."""
    text = data.decode(errors="replace")
    text = re.sub(r"\x1b\[[0-9;?]*[A-Za-z]", "", text)
    return text.replace("\r", "")


with tempfile.TemporaryDirectory() as tmp:
    alsa_conf = os.path.join(tmp, "asound.conf")
    with open(alsa_conf, "w") as f:
        f.write("pcm.!default { type null }\n")
    env = dict(os.environ, ALSA_CONFIG_PATH=alsa_conf, SYNTH_LAUNCHPAD_NO_HARDWARE="1", COLUMNS="80", TERM="xterm-256color")
    env.pop("CELLUI_PLATFORM", None)

    master, slave = pty.openpty()
    p = subprocess.Popen([BINARY, "--ui", "line", "--null-audio", SONG], stdin=slave, stdout=slave, stderr=slave, env=env, close_fds=True)
    os.close(slave)
    shown = b""

    def read_for(seconds, until=None, mark=0):
        global shown
        end = time.time() + seconds
        while time.time() < end:
            if select.select([master], [], [], 0.05)[0]:
                try:
                    shown += os.read(master, 4096)
                except OSError:
                    return
            if until and until in shown[mark:]:
                return

    def send(data, wait=1.0, until=None):
        """Types `data`, waits for the output it causes and returns it as the terminal shows it."""
        global shown
        mark = len(shown)
        os.write(master, data)
        read_for(wait, until, mark)
        return plain(shown[mark:])

    read_for(20, b"> ")
    check(b"> " in shown, "the prompt is shown")
    check(b"\x1b[?1049h" not in shown, "no alternate screen: the line is edited where it stands")

    out = send(b"help\n", 1.5)
    check("play" in out and "find-file" in out and "quit" in out, "help lists the commands: %r" % out[:120])
    out = send(b"position?\n", 1.5, b"1.1.1")
    check("1.1.1" in out, "position? answers: %r" % out)
    out = send(b"play\n", 1.5, b"Playing")
    check(out.count("ok") == 1 and out.count("Playing") == 1, "play says ok once and the engine reports Playing once: %r" % out)
    out = send(b"pause\n", 1.5, b"Paused")
    check(out.count("ok") == 1 and out.count("Paused") == 1, "pause says ok once and the engine reports Paused once: %r" % out)
    out = send(b"launch-scene-2\n", 1.5, b"Scene 2 queued")
    check("Scene 2 queued" in out, "a scene launches: %r" % out)
    out = send(("find-file %s\n" % OTHER).encode(), 1.5, b"Opened")
    check("Opened " + OTHER in out, "an argument-taking command takes its argument: %r" % out)
    out = send(b"find-file\n", 1.0, b"needs")
    check("find-file needs a file name" in out, "a missing argument says what is needed, with no dialog: %r" % out)
    out = send(b"bogus\n", 1.0, b"unknown")
    check("unknown command bogus; try help" in out, "invalid input is one line: %r" % out)

    # Editing and completion: Tab completes a name, a second Tab lists the choices, Ctrl-G clears the line.
    out = send(b"posi\t", 0.8)
    check("position?" in out, "Tab completes a command name: %r" % out)
    out = send(b"\x07", 0.5)
    send(b"launch-scene-", 0.5)
    send(b"\t", 0.5)  # nothing to add: the next Tab shows what the line could become
    out = send(b"\t", 0.8)
    check("launch-scene-1" in out and "launch-scene-2" in out, "a second Tab lists the choices: %r" % out)
    out = send(b"\x07", 0.5)
    out = send(b"pos\x7f\x7fause\n", 1.5, b"ok")  # editing: Backspace twice, then "ause" makes "pause"
    check("ok" in out, "the line is edited where it stands (Backspace): %r" % out)

    os.write(master, b"quit\n")
    try:
        rc = p.wait(timeout=15)
    except subprocess.TimeoutExpired:
        p.kill()
        rc = None
    read_for(0.5)
    os.close(master)
    check(rc == 0, "quit exits 0 (got %r)" % rc)

    # The end of input (Ctrl-D on an empty line) ends it too.
    master, slave = pty.openpty()
    p = subprocess.Popen([BINARY, "--ui", "line", "--null-audio", SONG], stdin=slave, stdout=slave, stderr=slave, env=env, close_fds=True)
    os.close(slave)
    shown = b""
    read_for(20, b"> ")
    os.write(master, b"\x04")
    try:
        rc = p.wait(timeout=15)
    except subprocess.TimeoutExpired:
        p.kill()
        rc = None
    os.close(master)
    check(rc == 0, "Ctrl-D on an empty line exits 0 (got %r)" % rc)

if failures:
    print("%d failed" % len(failures))
    sys.exit(1)
print("all ok")
