#!/usr/bin/env python3
"""Runs `synth --ui line --null-audio SONG` and checks the line prompt over
pipes: commands from stdin get plain-ASCII replies on stdout, the end of input
exits 0, and `quit` ends it with stdin still open (so the line was read, not
just the end of the pipe). Works on Windows, where a thread reads the lines.
Usage: smoke_dumb.py BINARY SONG
"""
import os
import subprocess
import sys
import tempfile

TIMEOUT = 30
failures = []


def check(cond, msg):
    print(("ok   " if cond else "FAIL ") + msg)
    if not cond:
        failures.append(msg)


def text(data):
    return data.decode("utf-8", "replace").replace("\r\n", "\n")


def main():
    binary, song = sys.argv[1], sys.argv[2]
    env = dict(os.environ, SYNTH_LAUNCHPAD_NO_HARDWARE="1")
    env.pop("CELLUI_PLATFORM", None)
    command = [binary, "--ui", "line", "--null-audio", song]

    # The end of input ends the run, after the commands before it were answered.
    with tempfile.TemporaryFile() as err:
        proc = subprocess.run(command, input=b"version\ninfo\nhelp\n", stdout=subprocess.PIPE, stderr=err,
                              env=env, timeout=TIMEOUT)
        err.seek(0)
        log = text(err.read())
    out = text(proc.stdout)
    check(proc.returncode == 0, "the end of input exits 0 (got %r)" % proc.returncode)
    check(out.startswith("synth\n"), "version names the program: %r" % out[:20])
    check("platform: line" in out, "info says it is the line platform")
    check("toggle-playing" in out, "help lists the application's commands")
    check("\x1b" not in out and all(ord(c) < 128 for c in out), "stdout is plain ASCII with no escapes")
    if failures:
        print(out)
        print(log)

    # `quit` ends it while stdin is still open.
    with tempfile.TemporaryFile() as err:
        proc = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err, env=env)
        proc.stdin.write(b"quit\n")
        proc.stdin.flush()
        try:
            status = proc.wait(timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            status = None
        proc.stdin.close()
        proc.stdout.close()
        err.seek(0)
        log = text(err.read())
    check(status == 0, "quit exits 0 with stdin open (got %r)" % status)
    if status != 0:
        print(log)

    if failures:
        sys.exit("%d check(s) failed" % len(failures))


main()
