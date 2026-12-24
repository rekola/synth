#!/usr/bin/env python3
"""End-to-end check of `synth --ui line`: the line prompt for teleprinters and
pipes. Commands come from stdin, replies are plain ASCII on stdout, status
lines stay on stderr, the end of input quits.

Needs no terminal and no sound card (see verify_headless.py). ctest runs it
(synth_pipe_dumb) on the built binary, named by SYNTH_BINARY.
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
BINARY = os.environ.get("SYNTH_BINARY") or os.path.join(REPO_ROOT, "build", "synth")
SONG = os.path.join(REPO_ROOT, "songs", "demo3.xml")

failures = []


def check(cond, msg):
    print(("ok   " if cond else "FAIL ") + msg)
    if not cond:
        failures.append(msg)


with tempfile.TemporaryDirectory() as tmp:
    alsa_conf = os.path.join(tmp, "asound.conf")
    with open(alsa_conf, "w") as f:
        f.write("pcm.!default { type null }\n")
    env = dict(os.environ, ALSA_CONFIG_PATH=alsa_conf, SYNTH_LAUNCHPAD_NO_HARDWARE="1", COLUMNS="60")
    env.pop("CELLUI_PLATFORM", None)

    def run(text, *args):
        p = subprocess.run([BINARY, "--ui", "line", *args, SONG], input=text.encode(), capture_output=True, env=env, timeout=30)
        return p.returncode, p.stdout.decode(), p.stderr.decode()

    def session(steps, *args):
        """Runs commands in steps, waiting after each for the engine to report what they did (a command says
        nothing about the transport itself); then quits. Returns the exit status, stdout and stderr."""
        p = subprocess.Popen([BINARY, "--ui", "line", *args, SONG], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
        for text, pause in steps:
            p.stdin.write(text.encode())
            p.stdin.flush()
            time.sleep(pause)
        out, err = p.communicate(b"quit\n", timeout=30)
        return p.returncode, out.decode(), err.decode()

    rc, out, err = run("version\ninfo\nhelp\nhelp toggle-playing\n")
    check(rc == 0, "end of input exits 0 (got %r)" % rc)
    check(out.startswith("synth\ncellui "), "version names the program and the toolkit: %r" % out[:40])
    check("platform: line" in out and "selected by: requested by --ui" in out, "info says line and why")
    check("toggle-playing - Start or stop the transport" in out, "help lists the application's own commands")
    check("\x1b" not in out and "\r" not in out and all(ord(c) < 128 for c in out), "stdout is plain ASCII with no escapes")
    check(all(len(line) <= 60 for line in out.split("\n")), "no line is longer than the width")
    check(">" not in out, "no prompt when stdin is not a tty")

    rc, out, err = session([("toggle-playing\n", 1.5)], "--null-audio")
    check(rc == 0 and out == "ok\nok\n", "a command runs and says ok, and so does the quit after it: %r" % out)
    check("Playing" in err, "status lines stay on stderr, the engine saying where the transport went: %r" % err[-200:])

    rc, out, err = session([("play\n", 1.0), ("play\n", 0.3), ("pause\n", 1.0), ("launch-scene-2\n", 1.0)], "--null-audio")
    check(out == "ok\nok\nok\nok\nok\n", "play, pause and a scene's launch command run at the prompt: %r" % out)
    check(err.count("Playing") == 2 and err.count("Paused") == 1 and "Stopped" not in err and "Scene 2 queued" in err,
          "the transport is reported once for each change, by the engine (a second play changes nothing): %r" % err[-300:])
    # A question's answer is the command's reply, on stdout (not a status line on stderr), piped or not.
    rc, out, err = run("position?\nposition\n")
    check(out == "1.1.1\n1.1.1\n", "position? answers on stdout as bar.beat.sixteenth, a prefix runs it too: %r" % out)

    p = subprocess.Popen([BINARY, "--ui", "line", "--null-audio", SONG], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
    p.stdin.write(b"play\n")
    p.stdin.flush()
    time.sleep(2.5)
    out, err = p.communicate(b"position?\nquit\n", timeout=30)
    lines = out.decode().split("\n")
    check(len(lines) >= 3 and re.fullmatch(r"\d+\.\d+\.\d+", lines[1]) is not None and lines[1] != "1.1.1", "position? moves with the transport: %r" % out)

    # find-file: the name is the argument (the interactive UI asks at a prompt); a name with no file starts a new one, as
    # in Emacs; a file that is not a song is said so once.
    other = os.path.join(REPO_ROOT, "songs", "trance_test.xml")
    fresh = os.path.join(tmp, "fresh.xml")
    broken = os.path.join(tmp, "broken.xml")
    with open(broken, "w") as f:
        f.write("this is not xml <")
    rc, out, err = run("find-file %s\nposition?\nfind-file %s\nfind-file\nfind-file %s\nfind-file %s\nhelp find-file\nsave-buffer\n" % (other, other, fresh, broken))
    lines = out.split("\n")
    check(lines[:5] == ["Opened " + other, "1.1.1", "Opened " + other, "find-file needs a file name", "New file " + fresh],
          "find-file FILE opens, switches to a file already open, asks for a name, starts a new file for a missing one: %r" % out)
    check(lines[5].startswith("Could not load " + broken + ":") and sum(l.startswith("Could not") for l in lines) == 1 and "Could not" not in err,
          "a file that is not a song is said so once, on stdout: %r / %r" % (out, err[-200:]))
    check("Open a file in a new buffer" in out and "takes arguments: find-file" in out, "help says what it does and that it takes a name: %r" % out)
    check(os.path.exists(fresh), "the new file is written when it is saved")

    # The commands whose input is a line of text take it as their argument (the interactive UI asks at a prompt).
    saved = os.path.join(tmp, "saved.xml")
    rc, out, err = run("save-buffer-as %s\nsave-buffer-as\nselect-named-buffer\nselect-named-buffer %s\n" % (saved, SONG))
    lines = out.split("\n")
    check(lines[0] == "Saved " + saved and os.path.exists(saved), "save-buffer-as FILE saves under that name: %r" % out)
    check(lines[1] == "save-buffer-as needs a file name" and lines[2].startswith("select-named-buffer needs a buffer name") and lines[3] == "ok",
          "without an argument a command says what it needs; select-named-buffer NAME switches to the buffer: %r" % out)
    # A buffer with unsaved changes (here a changed time signature) is killed only on a yes.
    rc, out, err = run("find-file %s\nset-time-signature 3/4\nkill-buffer\nkill-buffer yes\nkill-buffer\n" % other)
    check(out.split("\n")[:5] == ["Opened " + other, "Time signature 3/4", 'kill-buffer needs "yes" to kill a modified buffer', "Killed " + other, "Can't kill the only open buffer"],
          "kill-buffer asks for a yes to kill a modified buffer, and will not kill the last: %r" % out)
    rc, out, err = run("set-time-signature 3/4\nset-time-signature x\nset-time-signature\nposition?\nset-launch-quantization 4\nset-launch-quantization 0\nset-launch-quantization zz\n")
    check(out.split("\n")[:7] == ["Time signature 3/4", "Not a time signature: x", "set-time-signature needs a time signature (n/d)", "1.1.1",
                                   "Launch quantization: 4 rows", "Launch quantization: next bar", "Not a number of rows (0-" + out.split("(0-")[1].split(")")[0] + "): zz"],
          "the time signature and launch quantization take their value, and say what is wrong with a bad one: %r" % out)
    rc, out, err = run("set-bus-effect-a reverb\nset-bus-effect-b nonsense\nset-bus-effect-b\n")
    check(out.split("\n")[:3] == ["Bus Effect A set to reverb", "Unknown bus effect: nonsense", "set-bus-effect-b needs a bus effect name"], "the bus effects take a name: %r" % out)
    rc, out, err = run("set-time-signature 3/4\nsave-buffers-kill-terminal\nposition?\nsave-buffers-kill-terminal yes\nposition?\n")
    out = out.replace("unsaved\nchanges", "unsaved changes")  # wrapped to the script's width
    check(rc == 0 and out.split("\n")[:3] == ["Time signature 3/4", 'save-buffers-kill-terminal needs "yes" to quit with unsaved changes', "1.1.1"] and out.count("1.1.1") == 1,
          "save-buffers-kill-terminal asks for a yes with unsaved changes and then ends the program: %r" % out)

    rc, out, err = run("set-song-tuning 53\nset-song-tuning\nset-song-tuning 19\nset-song-tuning 19\nset-song-tuning 1\nset-song-tuning x\n")
    lines = out.split("\n")
    check(lines[0].startswith("Tuning 53-EDO") and lines[1:8] == ["Tuning:", "  12-EDO", "  19-EDO", "  24-EDO", "  31-EDO", "  53-EDO *", "Give one of these after the command's name"]
          and lines[8].startswith("Tuning 19-EDO") and lines[9:13] == ["19-EDO is already in use", '"1" is ambiguous:', "  12-EDO", "  19-EDO"] and lines[13] == 'No choice named "x"',
          "a choice command lists its choices with the one in use marked, takes a label or a unique prefix, and says what matched nothing or too much: %r" % out)
    rc, out, err = run("set-song-tuning 53\nset-song-scale nis tu\nset-song-scale zz\nselect-theme\nselect-theme LIG\n")
    lines = out.split("\n")
    check(lines[1:3] == ["Scale Nis tuhrim", 'No choice named "zz"'] and lines[-2] == "Theme light",
          "a choice is typed without its accents and in any case: %r" % out)

    rc, out, err = run("launch-sc\n")
    check(out.startswith("ambiguous: launch-scene-1, launch-scene-2,"), "the numbered scene commands share a prefix: %r" % out[:60])

    # The terminal is any terminal: on TERM=dumb it is the line prompt.
    p = subprocess.run([BINARY, "--ui", "terminal", "--null-audio", SONG], input=b"info\nquit\n", capture_output=True, env=dict(env, TERM="dumb", COLUMNS="200"), timeout=30)
    check(p.returncode == 0 and b"platform: line" in p.stdout and b"the terminal cannot be addressed (TERM is dumb)" in p.stdout, "--ui terminal on TERM=dumb is the line prompt: %r" % p.stdout)

    # Commands run there, and the end of input exits cleanly with plain output: no escapes, no prompt.
    p = subprocess.run([BINARY, "--ui", "terminal", "--null-audio", SONG], input=b"position?\nlaunch-scene-2\nfind-file\nbogus\n", capture_output=True, env=dict(env, TERM="dumb"), timeout=30)
    check(p.returncode == 0 and p.stdout == b"1.1.1\nok\nfind-file needs a file name\nunknown command bogus; try help\n",
          "--ui terminal on TERM=dumb runs commands, replies in plain text and exits 0 at the end of input: %r" % p.stdout)
    # --ui line asks for the line-edited prompt; where the terminal cannot be addressed it is this one.
    p = subprocess.run([BINARY, "--ui", "line", "--null-audio", SONG], input=b"info\n", capture_output=True, env=dict(env, TERM="dumb", COLUMNS="200"), timeout=30)
    check(p.returncode == 0 and b"platform: line" in p.stdout and b"\x1b" not in p.stdout, "--ui line on TERM=dumb is the plain prompt: %r" % p.stdout)
    p = subprocess.run([BINARY, "--help"], capture_output=True, env=env, timeout=30)
    check(b"line or headless" in p.stdout, "--help names the line platform")

    # On a terminal the prompt is shown, and status lines come through it: the reply to a command and the
    # status it sets going come before the next prompt.
    master, slave = pty.openpty()
    p = subprocess.Popen([BINARY, "--ui", "line", "--null-audio", SONG], stdin=slave, stdout=slave, stderr=slave, env=dict(env, TERM="dumb"), close_fds=True)
    os.close(slave)
    shown = b""

    def read_for(seconds, until=None):
        global shown
        end = time.time() + seconds
        while time.time() < end:
            if select.select([master], [], [], 0.05)[0]:
                try:
                    shown += os.read(master, 4096)
                except OSError:
                    return
            if until and until in shown:
                return

    read_for(15, b"> ")
    mark = len(shown)
    # Whatever start-up says (the SOFA file used, where binaural decoding is built in) comes before the prompt.
    check(b"Using SOFA" not in shown[shown.find(b"> "):], "start-up messages come before the prompt: %r" % shown[-200:])
    os.write(master, b"play\n")
    read_for(1.5)
    after_play = shown[mark:].decode(errors="replace")
    mark = len(shown)
    os.write(master, b"pause\n")
    read_for(1.5)
    after_pause = shown[mark:].decode(errors="replace")
    os.write(master, b"quit\n")
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
    os.close(master)
    check(after_play.count("Playing") == 1 and after_play.find("ok") < after_play.find("Playing") and "[" not in after_play and after_play.rstrip().endswith(">"), "on a terminal status lines are printed with the replies and the prompt comes last: %r" % after_play)
    check(after_pause.count("Paused") == 1 and "Stopped" not in after_pause, "a change is reported once, by the engine: %r" % after_pause)
    check(after_play.find("Playing") < after_play.rfind("> "), "the status comes before the next prompt: %r" % after_play)

    # --autoplay is for every UI: here the transport is playing before the first command.
    p = subprocess.Popen([BINARY, "--ui", "line", "--null-audio", "--autoplay", SONG], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
    time.sleep(1.5)
    out, err = p.communicate(b"quit\n", timeout=30)
    check(p.returncode == 0 and b"Autoplay" in err and b"Playing" in err, "--autoplay starts the transport at the plain prompt: %r" % err[-120:])

    rc, out, err = run("no-such-command\n")
    check(out == "unknown command no-such-command; try help\n", "an unknown command is one line: %r" % out)

if failures:
    print("%d failed" % len(failures))
    sys.exit(1)
print("all ok")
