#ifndef _INSTRUMENTLIBRARY_H_
#define _INSTRUMENTLIBRARY_H_

#include "../model/Tuning.h"

class InstrumentProvider;
class ChannelConfiguration;
class Track;

// Registers synth's own hand-built library instruments on top of whatever
// loadSoundFont() already registered: the GM synth-pad overrides
// (programs 89-96, each <envelope>+<padsynth>), the electric-piano FM
// override, the additive-piano fallback for piano.acoustic.grand, and the
// tape+padsynth mellotron. Every entry needs a reason to exist: it is a
// General MIDI program, or it is a real physical instrument. Called
// once at startup, after every loadSoundFont() call (Controller.cpp) - the
// GM pad overrides rely on this ordering (registerPath()'s last-write-wins
// rule) to take priority over the SF2 pads they replace, and the additive
// piano's own fallback role relies on it to see whether a SoundFont piano
// is already registered at piano.acoustic.grand.
//
// Plain permanent overwrites, not a revertible/toggleable layer - there is
// no way to get the SF2 pad back at runtime without reconstructing the
// InstrumentProvider (e.g. restarting synth without these registrations),
// a deliberate simplification.
void registerLibraryInstruments(InstrumentProvider & provider);

// Forces the PadSynth node(s) in `track`'s subtree - through a GenericInstrument to the instrument it resolved - to
// build their wavetable for note_value's octave region now, on the calling thread. A wavetable otherwise builds on
// the audio thread at the first note (10-16 ms, enough to click), so call this on the UI thread whenever an
// instrument is about to be heard: a song opened, an instrument added to a song, a preview.
void prewarmInstrumentTree(const Track & track, const ChannelConfiguration & config, Tuning tuning, int note_value);

#endif
