#ifndef _GLYPHS_H_
#define _GLYPHS_H_

// The symbols the interface draws, so each has one spelling. Note names and
// accidentals are musical data and are not here.
namespace glyph {
  // A clip's or a scene's launch and stop buttons.
  inline constexpr const char * kPlay = "▷";
  inline constexpr const char * kStop = "◼";
  // A clip slot's record states.
  inline constexpr const char * kRecordArmed = "○";
  inline constexpr const char * kRecording = "●";
  inline constexpr const char * kLegendMark = "●"; // before what a colour stands for
  // The transport button's two states.
  inline constexpr const char * kTransportPlaying = "▸";
  inline constexpr const char * kTransportStopped = "▪";
  // A track heading's toggle.
  inline constexpr const char * kCollapsed = "▸";
  inline constexpr const char * kExpanded = "◂";
  // Where the branches of the rack come together.
  inline constexpr const char * kJoinLeft = "└";
  inline constexpr const char * kJoin = "┴";
  inline constexpr const char * kJoinRight = "┘";
  // A unit of the rack that is open, and a name that offers others.
  inline constexpr const char * kOpen = "▾";
  inline constexpr const char * kOffers = "▾";

  // The Caps Lock key, where the display reports it.
  inline constexpr const char * kCapsLock = "⇪";
  // From a source to what it moves.
  inline constexpr const char * kRoutedTo = "→";

  inline constexpr const char * kLoop = "↻";
  inline constexpr const char * kEdited = "✎";
  inline constexpr const char * kDiamond = "◆";
  inline constexpr const char * kQuarterNote = "♩";

  // The input a track monitors: notes or audio.
  inline constexpr const char * kKeyboard = "🎹";
  inline constexpr const char * kMicrophone = "🎤";

  inline constexpr const char * kLeftHalfBlock = "▌";
  inline constexpr const char * kVerticalLine = "│";
  inline constexpr const char * kHorizontalLine = "─";
}

#endif
