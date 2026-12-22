# Headless mode

Headless, daemon and dumb mode are cellui's no-screen platforms (`cellui/NoScreenBackend.h`);
synth's `HeadlessUI` runs on them. `--ui dumb` is described [at the end](#dumb-mode).

`synth --ui headless` runs without a terminal UI: it opens the song, plays it
through the audio device and keeps a connected Launchpad working. It is meant
for unattended setups (installations, escape rooms) and for watching debug
output from a plain shell.

```sh
./build/synth --ui headless --autoplay songs/demo3.xml
```

Status and error lines go to stderr with a timestamp (`[12:00:01.234]
Playing`). Ctrl-C, SIGTERM and SIGHUP end the run cleanly (voices released,
Launchpad LEDs cleared) with exit status 0.

## Options

| Option | Meaning |
|---|---|
| `--ui headless` | No terminal UI; status lines on stderr. |
| `--ui dumb` / `--ui line` | A command prompt on stdin and stdout; see [Dumb mode](#dumb-mode) and [Line mode](#line-mode). |
| `--autoplay` | Start the transport once running (any UI). |
| `--null-audio` | No sound device: blocks are discarded at the pace of the clock. For machines without audio hardware and for tests. |
| `--daemon` | `--ui headless`, detached from the terminal. |
| `--log-file F` | With `--daemon`: where stderr goes (appended; default `/dev/null`). |
| `--pid-file F` | With `--daemon`: write the daemon's pid here. |
| `--playback-device N` / `--capture-device N` / `--midi-input N` | Use this audio output / audio input / MIDI source for this run instead of the saved choice. |
| `--list-devices` | Print what can be chosen, with the option for each, and exit. |

Headless mode has no pickers; it uses the saved choice (made from the terminal
UI) unless one of the options above overrides it. See `docs/devices.md`.

`--daemon` forks before any thread or audio handle exists. The launching
process waits until the daemon is up and then exits 0; if startup fails (for
example the song doesn't load) it exits 1 and the reason is in the log file.
The working directory is left unchanged, so relative song paths still work.
Stop a daemon with `kill $(cat F)`.

If no song is given, `songs/welcome.xml` is used as in the terminal UI.

## Dumb mode

`synth --ui dumb` is the same program with a line prompt on stdin and stdout,
for terminals that cannot be addressed: teleprinters, `TERM=dumb`, Emacs
`M-x shell`, pipes. `--ui terminal` and `auto` pick it, with no `dumb` needed, where `TERM` is unset,
empty or `dumb`, the terminfo entry has no cursor addressing or is hardcopy, or
stdin or stdout is not a tty; `--ui dumb` asks for it on any terminal, and so does `CELLUI_PLATFORM=dumb`. Each line
is a command name (any unambiguous start of it) and nothing else yet: every
command M-x lists runs, and `help`, `version` and `info` are the
prompt's own. `quit` is `save-buffers-kill-terminal`: with unsaved changes it needs
`quit yes`. Replies are plain ASCII, wrapped to `COLUMNS` (else the terminfo
width, else 72); status lines still go to stderr. The end of input, Ctrl-C and
SIGTERM quit. The song and the Launchpad keep running while it waits for a line.
`find-file FILE` opens a song in a new buffer (or switches to it if it is open already); a name with no file starts a new one, as in Emacs, and a save writes it. `play` and `pause` start and pause the transport (saying one twice is harmless), and `launch-scene-1`, `launch-scene-2`, ... launch each scene at the next bar, in any view. Commands that need a screen or a prompt of their own do not work yet.

## Line mode

`synth --ui line` (POSIX) is dumb mode's prompt for a terminal that can be addressed: the line is edited where it stands (cursor keys, Meta keys, paste, a history on Up/Down), Tab completes a command name and a second Tab lists the choices, Ctrl-G clears the line, and Ctrl-D on an empty line quits. There is no full-screen interface and no alternate screen. The commands, their arguments and their replies are the same as in dumb mode; only `--ui line` asks for it (`auto` never picks it), and where the terminal cannot be addressed it is dumb mode.

## Windows

Windows builds have no terminal UI, so `--ui headless` is how to run the program
there (`synth.exe --ui headless --autoplay songs\demo3.xml`). Audio goes through
WASAPI and MIDI and a Launchpad through WinMM. Ctrl-C and Ctrl-Break end the
run cleanly. `--daemon` is not supported (Windows has no daemons). `--ui dumb` and headless run on the same cellui no-screen platform as elsewhere: a thread reads the lines (a console cannot be waited on) and Ctrl-C and Ctrl-Break are its signals. With no pickers, choose devices with
`--list-devices` and the `--playback-device`/`--capture-device`/`--midi-input`
options, or write the choice to `%APPDATA%\synth\devices.conf` (the format
is in `docs/devices.md`). Audio and MIDI have not been tried on real hardware (CI compiles them and plays with `--null-audio`).
The Windows CI job runs `--ui headless` for real, stopped with Ctrl-Break, so the console handler and the loop are exercised; `--ui dumb` is run there too, on pipes, so the line-reading thread is exercised (`tools/smoke_dumb.py`); a Launchpad is not recognised on Windows until its port names are known.

## Limitations

Anything that needs the terminal UI is not available: editing, M-x and the
keyboard, and other peripherals. The "cursor" headless mode uses is the
song's current track plus the transport position, both held outside the UI.

## Testing

`tools/smoke_headless.py` runs headless mode with `--null-audio` for a few
seconds, stops it as Ctrl-C would and checks that it played; the Windows CI
job uses it.

`tools/e2e/verify_headless.py` runs headless mode against `build/synth`
using ALSA's `null` PCM, so it needs no sound card.
`tools/e2e/verify_dumb.py` and `tools/e2e/verify_line.py` do the same for the dumb prompt (pipes and a pty) and the line prompt (a pty).
