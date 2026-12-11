#ifndef _KEYBOARDNOTES_H_
#define _KEYBOARDNOTES_H_

#include "../model/Tuning.h"
#include "../model/Scale.h"

#include <cellui/Input.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The note-entry keyboard mapping: the MIDI note a key plays in a tuning, or -1.
inline const std::string_view keyToMidiNote(int key, Tuning tuning, Scale scale) {
  if (tuning == Tuning::PERCUSSION) {
    // The 4x4 drum rack of the Launchpad: General MIDI notes 36-51, left to
    // right and then bottom to top, on the four key rows x.., s.., w.., 2.. (not Caps Lock, the note-off key)
    switch (key) {
      case 'x':
        return "BD"; // 36 Bass Drum
      case 'c':
        return "RS"; // 37 Side Stick
      case 'v':
        return "SD"; // 38 Acoustic Snare
      case 'b':
        return "CP"; // 39 Hand Clap
      case 's':
        return "SD2"; // 40 Electric Snare
      case 'd':
        return "TFL"; // 41 Low Floor Tom
      case 'f':
        return "CH"; // 42 Closed Hi-hat
      case 'g':
        return "TFH"; // 43 High Floor Tom
      case 'w':
        return "PH"; // 44 Pedal Hi-hat
      case 'e':
        return "LT"; // 45 Low Tom
      case 'r':
        return "OH"; // 46 Open Hi-hat
      case 't':
        return "MT"; // 47 Low-Mid Tom
      case '2':
        return "MT2"; // 48 Hi-Mid Tom
      case '3':
        return "CR"; // 49 Crash Cymbal 1
      case '4':
        return "HT"; // 50 High Tom
      case '5':
        return "RD"; // 51 Ride Cymbal 1
    }
  } else if (isBabylonianMode(scale) || scale == Scale::RAST) {
    // The scale's degrees on q w e r t y u i o p in ascending order, then the
    // tonic and second an octave up on the keys left over (Phrygian tonos has
    // ten degrees and none left); the spellings are the gamut's own (Rāst: its
    // quarter-tone ones).
    static const std::map<Scale, std::vector<std::string>> table = [] {
      std::map<Scale, std::vector<std::string>> out;
      for (auto mode : {Scale::NIS_TUHRIM, Scale::ISARTUM, Scale::EMBUBUM, Scale::NID_QABLIM, Scale::QABLITUM, Scale::KITMUM, Scale::PITUM, Scale::PHRYGIAN_TONOS, Scale::RAST}) {
        auto & keys = out[mode];
        for (auto name : scaleDegreeNames(mode)) keys.emplace_back(name);
        if (keys.size() < 10) {
          keys.push_back(keys[0] + "'");
          keys.push_back(keys[1] + "'");
        }
      }
      return out;
    }();
    static constexpr std::string_view kKeys = "qwertyuiop";
    auto at = key >= 0 && key < 128 ? kKeys.find(static_cast<char>(key)) : std::string_view::npos;
    if (at != std::string_view::npos && at < table.at(scale).size()) return table.at(scale)[at];
  } else if (scale == Scale::DIAMOND) {
    // The thirteen notes of the 7-limit diamond on two rows like a piano: the otonal
    // ones on the q row, the utonal ones on the digit row, each on the digit between the
    // keys of its two neighbours in pitch. Read along the rows they rise q 2 w 3 e r t 6
    // y 7 u 8 i; o is the tonic of the next octave.
    switch (key) {
      case 'q':
        return "C";
      case '2':
        return "E𝄫";
      case 'w':
        return "D♯";
      case '3':
        return "E♭";
      case 'e':
        return "E";
      case 'r':
        return "F";
      case 't':
        return "F♯↑";
      case '6':
        return "G♭↓";
      case 'y':
        return "G";
      case '7':
        return "A♭";
      case 'u':
        return "A";
      case '8':
        return "B𝄫";
      case 'i':
        return "A♯↑";
      case 'o':
        return "C'";
    }
  } else if (scale == Scale::OTONAL || scale == Scale::UTONAL) {
    // The scale's eighteen notes, on a Finnish keyboard. The keys of the q row and the number
    // row play a note's whole chord at a wide cursor; the bottom row and the home row play
    // roots alone (rootKeyName()). The q row has only the core: the seven of it on q w e r t y u,
    // then the tonic and two more notes an octave up on i o p. The number row, staggered above,
    // has the notes that lie between neighbouring core notes: 2 D (D↓), 3 D𝄪 (utonal: B), 5 the
    // tritone, 7 B (utonal: A♭↑), 8 B♭↓ (utonal), and by the octave 9 D' and 0 D𝄪' (utonal: B♯),
    // each between the keys of its neighbours as 2 and 3 are; the notes clustered around the tonic
    // and the tritone are on 1 (D𝄫), + (D♭↓) and ´ (otonal F𝄪; utonal G𝄫). A note with no chord
    // of its own has no key here, only a root: otonal F♭, G𝄪, B♭ and B♯, utonal D𝄫, D↓, F𝄫, G♯
    // and D↓'. The layouts run in parallel: each key holds an otonal note or the utonal note
    // nearest to it in pitch, and neither is the other reversed. C, F and G are the same notes
    // in both scales; D𝄫, D♭↓, B and B♯ are names that stand for a different ratio in each.
    const bool otonal = scale == Scale::OTONAL;
    switch (key) {
      case 'q':
        return "C";
      case '1':
        return otonal ? "D𝄫" : "";
      case '2':
        return otonal ? "D" : "";
      case 'w':
        return otonal ? "D♯" : "E𝄫";
      case '3':
        return otonal ? "D𝄪" : "B";
      case 'e':
        return otonal ? "E" : "E♭";
      case 'r':
        return "F";
      case '5':
        return otonal ? "F♯↑" : "G♭↓";
      case 't':
        return "G";
      case 'y':
        return otonal ? "A" : "A♭";
      case '7':
        return otonal ? "B" : "A♭↑";
      case 'u':
        return otonal ? "A♯↑" : "B𝄫";
      case '8':
        return otonal ? "" : "B♭↓";
      case '9':
        return otonal ? "D'" : "";
      case '0':
        return otonal ? "D𝄪'" : "B♯";
      case '+':
        return "D♭↓";
      case 0xB4: // ´
        return otonal ? "F𝄪" : "G𝄫";
      case 'i':
        return "C'";
      case 'o':
        return otonal ? "D♯'" : "E𝄫'";
      case 'p':
        return otonal ? "E'" : "E♭'";
    }
  } else {
    // A scale with no layout of its own plays this one (the layout the earlier
    // otonal scale had).
    switch (key) {
      case 'z':
        return "C";
      case 'w':
        return "D♭";
      case 'e':
        return "D";
      case 'x':
        return "D♯";
      case 'c':
        return "E";
      case 'v':
        return "F";
      case 'b':
        return "G";
      case 'n':
        return "A";
      case 'm':
        return "A♯";
      case 'o':
        return "C𝄫'";
      case 'p':
        return "B";
      case ',':
        return "C'";
      case '.':
        return "D♯'";
      case '-':
        return "E'";

        // The utonal notes are also available
      case 's':
        return "E𝄫";
      case 'd':
        return "E♭";
      case 'h':
        return "A♭";
      case 'j':
        return "B𝄫";
      case 'l':
        return "E𝄫";
    }
  }
  return "";
}

inline const std::string_view keyToMidiNote(const cellui::Input & input, Tuning tuning, Scale scale) {
  return keyToMidiNote(input.getId(), tuning, scale);
}

// Whether a scale's layout gives ratios of its gamut (keyToNote()) rather than
// fixed notes. The layout is written as the notes of the key of C; each key
// stands for the ratio of the note it names there.
inline bool keyboardGivesRatios(Scale scale) {
  return scale == Scale::OTONAL || scale == Scale::UTONAL || scale == Scale::DIAMOND;
}

// The bottom row and the home row of an otonal or utonal layout play roots alone: never completed
// to a chord at a wide cursor, so a left hand can play the root and a right hand the chord. The
// bottom row z x c v b n m , . - is the roots of the q row's q w e r t y u i o p, and the home row
// a s d f g h j k l ö ä ' the roots of the number row's 1 2 3 4 5 6 7 8 9 0 + ´; a note with no
// chord of its own has its root only, and < is the root of otonal B♯. Returns the note's name,
// or empty for a key that is no root.
inline const std::string_view rootKeyName(int key, Scale scale) {
  if (scale != Scale::OTONAL && scale != Scale::UTONAL) return "";
  static constexpr std::string_view kBottom = "zxcvbnm,.-";
  static constexpr std::string_view kQ = "qwertyuiop";
  static constexpr std::string_view kHome = "asdfghjkl";
  static constexpr std::string_view kNumber = "123456789";
  const bool otonal = scale == Scale::OTONAL;
  auto at = key > 0 && key < 128 ? kBottom.find(static_cast<char>(key)) : std::string_view::npos;
  if (at != std::string_view::npos) return keyToMidiNote(kQ[at], Tuning::EDO53, scale);
  at = key > 0 && key < 128 ? kHome.find(static_cast<char>(key)) : std::string_view::npos;
  int chord_key = 0;
  if (at != std::string_view::npos) chord_key = kNumber[at];
  else if (key == 0xF6) chord_key = '0'; // ö
  else if (key == 0xE4) chord_key = '+'; // ä
  else if (key == '\'') chord_key = 0xB4;
  else if (key == '<') return otonal ? "B♯" : "";
  if (chord_key == 0) return "";
  auto name = keyToMidiNote(chord_key, Tuning::EDO53, scale);
  if (!name.empty()) return name;
  // The notes with no chord of their own.
  switch (chord_key) {
    case '1':
      return otonal ? "" : "D𝄫";
    case '2':
      return otonal ? "" : "D↓";
    case '4':
      return otonal ? "F♭" : "F𝄫";
    case '6':
      return otonal ? "G𝄪" : "G♯";
    case '8':
      return otonal ? "B♭" : "";
    case '9':
      return otonal ? "" : "D↓'";
  }
  return "";
}

inline bool isRootKey(int key, Scale scale) {
  return !rootKeyName(key, scale).empty();
}

// The note a key names in the layout: a chord key's, else a root key's.
inline const std::string_view keyNoteName(int key, Tuning tuning, Scale scale) {
  auto name = keyToMidiNote(key, tuning, scale);
  return name.empty() ? rootKeyName(key, scale) : name;
}

// What a key of such a layout plays: a gamut note and the octaves above the
// tonic's own octave (the octave marks of the layout).
struct KeyboardRatio {
  std::size_t gamut_index = 0; // into scaleGamut(scale)
  int octaves = 0;
};

inline std::optional<KeyboardRatio> keyToRatio(int key, Tuning tuning, Scale scale) {
  if (!keyboardGivesRatios(scale) || edoStepsFor(tuning) <= 0) return std::nullopt;
  KeyboardRatio out;
  auto name = keyNoteName(key, tuning, scale);
  while (!name.empty() && name.back() == '\'') {
    name.remove_suffix(1);
    out.octaves++;
  }
  if (name.empty()) return std::nullopt;
  auto found = justScale(scale);
  if (!found) return std::nullopt;
  const JustScale just = *found;
  for (std::size_t i = 0; i < just.gamut.size(); i++) {
    if (just.gamut[i].spelling == name && just.contains(just.gamut[i])) {
      out.gamut_index = i;
      return out;
    }
  }
  return std::nullopt;
}

// A key's note in a song: the tonic's key moved by the ratio's steps, and the
// correction (cents) that brings it to the ratio exactly. In an equal tuning
// the correction is the same in every song key.
struct KeyboardNote {
  int value = 0;
  std::size_t gamut_index = 0;
  double correction_cents = 0;
};

// The cents from the nearest step of the tuning to the gamut note's ratio.
inline double ratioCorrectionCents(Tuning tuning, Scale scale, std::size_t gamut_index) {
  int edo = edoStepsFor(tuning);
  const auto & ratio = scaleGamut(scale)[gamut_index].ratio;
  return ratio.cents() - ratio.steps(edo) * 1200.0 / edo;
}

// `song_key` is the song's key (only its pitch class counts; -1 reads as C); `octave` is the
// keyboard's octave, counted from the tonic: the tonic of that octave is the
// tonic's pitch class in the octave Note() numbers from C.
inline std::optional<KeyboardNote> keyToNote(int key, Tuning tuning, Scale scale, int song_key, int octave) {
  auto found = keyToRatio(key, tuning, scale);
  if (!found) return std::nullopt;
  const KeyboardRatio ratio = *found;
  int edo = edoStepsFor(tuning);
  int tonic = (octave + 1) * edo + (std::max(song_key, 0) % edo); // -1 reads as C
  KeyboardNote out;
  out.gamut_index = ratio.gamut_index;
  out.value = tonic + (ratio.octaves * edo) + scaleGamut(scale)[ratio.gamut_index].ratio.steps(edo);
  out.correction_cents = ratioCorrectionCents(tuning, scale, ratio.gamut_index);
  return out;
}

#endif
