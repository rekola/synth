# Modifier keys as input events (a change to cellui)

The degree graph dims the degrees without an Alto while Shift is held. It learns of Shift from the key's own press and release, which only
some displays send:

| Backend | Shift pressed alone |
|---|---|
| Terminal with the kitty keyboard protocol, event types and all keys as escape codes | `LeftShift`/`RightShift`, press and release |
| Other terminals | nothing: the terminal does not tell |
| GTK, Win32, Vulkan windows | known to the backend and dropped (`keyFor()` has no key for it) |

A move with Shift works everywhere, since every key and pointer event carries its modifiers. Only the dimming before the first such event is missing in a window.
synth has no code for any one backend and should get none.

## What cellui should do

1. **Report modifier keys.** A press or release of Shift, Ctrl, Alt or Meta alone is a `KeyDown` or `KeyUp` with the key that
   the terminal backend already uses (`Key::LeftShift` and so on), from every backend whose platform tells it: GTK's key controller, `WM_KEYDOWN`/`WM_KEYUP`
   (left and right told apart by the scan code) and SDL's key events. `release_reported` is true. They type no
   text, match no shortcut and break no key sequence in progress.
2. **One meaning of `mods`.** Whether the event of the modifier itself counts it as held differs between platforms. It should be the state after the event:
   set in the press, clear in the release, and still set in the release of the left one while the right one is held.
3. **Never leave one held.** A release that happens while another window has the focus is not sent. When the window loses the focus, cellui sends
   the `KeyUp` of each modifier it has reported down, before `FocusOut`. On focus in it reads the platform's state where there is one and
   sends the `KeyDown` of those held. The same where a dialog takes the keys: the widget that saw the press sees the release.
4. **Say so.** A capability in `DisplayInfo` (modifier keys are reported) lets a widget offer its hint only where it works.
5. **Tests**: the driver presses and releases Shift alone; a focus change in between; both Shifts; a key sequence with a modifier press inside it.

synth then drops nothing and adds nothing but a test: `DegreeGraphDialog` already handles the two keys, and also sets the state
from the modifiers of any other event.
